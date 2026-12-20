// ============================================================================
// File   : Robot-UI/src/runtime/comm/CommLink.cpp
// Module : Runtime / Comm
// Brief  : 实现通信链路连接重试、预览回环切换、可靠发送循环及状态管理
// Details:
//   - 实现 Link::Connect()，预览模式使用 loopback 传输，常规模式按次数上限重试并支持取消
//   - 实现 Send()、SendAll() 与 Recv()，支持数据报直发、流式分片循环与超时停止控制
//   - 通过原子 m_State 与互斥保护的 m_LastError 实现 Close()、IsOpen() 与错误查询
// ============================================================================
#include "runtime/comm/CommLink.h"

#include "Walnut/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

namespace drive
{
    // ----------------------------------------------------------------------------
    // 内部辅助函数
    // ----------------------------------------------------------------------------
    namespace
    {
        // 将传输类型标识映射为用于日志输出的大写协议名称
        const char* KindName(const std::string& kind)
        {
            if (kind == "tcp")    return "TCP";
            if (kind == "udp")    return "UDP";
            if (kind == "serial") return "SERIAL";
            return "LINK";
        }

        // 根据传输类型格式化端点地址文本用于日志诊断
        std::string EndpointText(const Endpoint& ep, const std::string& kind)
        {
            if (kind == "serial")
                return ep.comPort.empty() ? "(no COM port)" : ep.comPort;
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%s:%d", ep.host.c_str(), ep.port);
            return buf;
        }

        // 带停止令牌的可中断重试延时函数，取消时返回 false
        bool WaitRetry(std::stop_token stop, int intervalMs)
        {
            // 按 50ms 步进分段休眠以兼顾等待间隔与快速取消响应
            for (int elapsed = 0; elapsed < intervalMs; elapsed += 50)
            {
                if (stop.stop_requested())
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return !stop.stop_requested();
        }
    }

    // ----------------------------------------------------------------------------
    // 链路生命周期管理
    // ----------------------------------------------------------------------------
    // 析构时主动关闭链路以确保底层传输资源释放
    Link::~Link()
    {
        Close();
    }

    // 关闭旧连接并按配置尝试建连，支持预览模式与自动重试
    bool Link::Connect(const std::string& kind, const Endpoint& endpoint,
        const ConnectOptions& options, std::stop_token stop)
    {
        // 建连前先释放可能残留的旧传输对象与状态
        Close();
        m_State.store(LinkState::Connecting, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(m_ErrorMutex);
            m_LastError.clear();
        }
        // 预览模式使用 LoopbackTransport 并直接置为 Connected
        if (m_Preview)
        {
            std::string error;
            m_Transport = CreateTransport("loopback");
            if (m_Transport)
                m_Transport->Open(endpoint, options, stop, error);
            m_State.store(LinkState::Connected, std::memory_order_release);
            WL_INFO_TAG("DRIVE", "预览模式：LoopbackTransport，不建立真实连接 ({})", KindName(kind));
            return true;
        }

        const std::string epText = EndpointText(endpoint, kind);
        // 将重连尝试次数钳位到 1 至 20 次之间防止异常配置
        const int attempts = std::max(1, std::min(20, options.attempts));
        std::string lastError;

        for (int attempt = 1; attempt <= attempts; ++attempt)
        {
            if (stop.stop_requested())
            {
                m_State.store(LinkState::Idle, std::memory_order_release);
                WL_INFO_TAG("DRIVE", "{} 连接已取消 {}", KindName(kind), epText);
                return false;
            }

            std::unique_ptr<ITransport> transport = CreateTransport(kind);
            if (!transport)
            {
                lastError = "未知传输类型: " + kind;
                break;
            }

            std::string error;
            if (transport->Open(endpoint, options, stop, error))
            {
                // 仅在 Open 成功后接管传输对象所有权并发布已连接状态
                m_Transport = std::move(transport);
                m_State.store(LinkState::Connected, std::memory_order_release);
                WL_INFO_TAG("DRIVE", "{} 已连接 {}", KindName(kind), epText);
                return true;
            }

            lastError = error;
            if (stop.stop_requested())
            {
                m_State.store(LinkState::Idle, std::memory_order_release);
                WL_INFO_TAG("DRIVE", "{} 连接已取消 {}", KindName(kind), epText);
                return false;
            }

            if (attempt < attempts)
            {
                WL_WARN_TAG("DRIVE", "{} 连接失败 {}（第 {}/{} 次：{}），{}ms 后重试",
                    KindName(kind), epText, attempt, attempts, error, options.retryIntervalMs);
                if (!WaitRetry(stop, options.retryIntervalMs))
                {
                    m_State.store(LinkState::Idle, std::memory_order_release);
                    WL_INFO_TAG("DRIVE", "{} 连接已取消 {}", KindName(kind), epText);
                    return false;
                }
            }
        }

        {
            // 所有重试失败后加锁写入错误描述并转换至 Failed 状态
            std::lock_guard<std::mutex> lk(m_ErrorMutex);
            m_LastError = lastError;
        }
        m_State.store(LinkState::Failed, std::memory_order_release);
        WL_ERROR_TAG("DRIVE", "{} 连接失败 {}（已尝试 {} 次：{}）",
            KindName(kind), epText, attempts, lastError);
        return false;
    }

    // 依次切换至 Closing 状态、关闭并销毁传输层，最终回归 Idle
    void Link::Close() noexcept
    {
        if (m_Transport)
        {
            // 先置 Closing 状态再关闭并释放传输实例，避免并发访问悬空
            m_State.store(LinkState::Closing, std::memory_order_release);
            m_Transport->Close();
            m_Transport.reset();
        }
        m_State.store(LinkState::Idle, std::memory_order_release);
    }

    // ----------------------------------------------------------------------------
    // 数据收发实现
    // ----------------------------------------------------------------------------
    // 发送指定长度字节流，未连接返回 0，预览模式直接返回期望长度
    int Link::Send(const uint8_t* data, size_t size)
    {
        if (m_State.load(std::memory_order_acquire) != LinkState::Connected)
            return 0;
        if (m_Preview)
            return (int)size;
        if (!m_Transport)
            return 0;
        return m_Transport->Send(data, size);
    }

    int Link::Send(const std::vector<uint8_t>& bytes)
    {
        return Send(bytes.data(), bytes.size());
    }

    // 流式传输下带超时与停止检查的循环全量发送实现
    int Link::SendAll(const uint8_t* data, size_t size, std::stop_token stop, int timeoutMs)
    {
        if (m_State.load(std::memory_order_acquire) != LinkState::Connected)
            return 0;
        if (m_Preview)
            return (int)size;
        if (!m_Transport || !data || size == 0)
            return 0;

        // 数据报模式保持消息边界，不进行分片循环而直接单次发送
        if (m_Transport->IsDatagram())
            return m_Transport->Send(data, size);

        size_t off = 0;
        // 非正超时参数默认兜底为 200ms，使用单调时钟防止时间回拨
        const auto deadline = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 200);
        while (off < size)
        {
            const int n = m_Transport->Send(data + off, size - off);
            if (n > 0)
            {
                off += (size_t)n;
                continue;
            }
            if (n < 0)
                return -1;
            if (stop.stop_requested() || std::chrono::steady_clock::now() >= deadline)
                break;
            // 发送返回 0 表示通道暂不可写，短暂休眠 1ms 避免忙等
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return (int)off;
    }

    // 从底层传输接收数据到缓冲区，未连接或预览模式直接返回 0
    int Link::Recv(uint8_t* data, size_t capacity, int timeoutMs)
    {
        if (m_State.load(std::memory_order_acquire) != LinkState::Connected)
            return 0;
        if (m_Preview || !m_Transport)
            return 0;
        return m_Transport->Recv(data, capacity, timeoutMs);
    }

    // ----------------------------------------------------------------------------
    // 状态与错误查询
    // ----------------------------------------------------------------------------
    // 结合原子状态与底层传输状态判断链路是否处于开启状态
    bool Link::IsOpen() const
    {
        // 预览模式不依赖真实传输句柄，仅依据原子状态判定连通性
        if (m_Preview)
            return m_State.load(std::memory_order_acquire) == LinkState::Connected;
        return m_Transport && m_State.load(std::memory_order_acquire) == LinkState::Connected
            && m_Transport->IsOpen();
    }

    // 加锁拷贝并返回最近一次连接失败的错误信息
    std::string Link::LastError() const
    {
        std::lock_guard<std::mutex> lk(m_ErrorMutex);
        return m_LastError;
    }
}
