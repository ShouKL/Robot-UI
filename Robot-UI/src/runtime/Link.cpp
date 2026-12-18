// ==========================================================================
// Link.cpp — 连接状态机 / 重试 / 取消
// ==========================================================================
#include "Link.h"

#include "Walnut/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

namespace drive
{
    namespace
    {
        const char* KindName(const std::string& kind)
        {
            if (kind == "tcp")    return "TCP";
            if (kind == "udp")    return "UDP";
            if (kind == "serial") return "SERIAL";
            return "LINK";
        }

        std::string EndpointText(const Endpoint& ep, const std::string& kind)
        {
            if (kind == "serial")
                return ep.comPort.empty() ? "(no COM port)" : ep.comPort;
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%s:%d", ep.host.c_str(), ep.port);
            return buf;
        }

        // 重试间隔也切成 50ms，Stop 时能尽快返回。
        bool WaitRetry(std::stop_token stop, int intervalMs)
        {
            for (int elapsed = 0; elapsed < intervalMs; elapsed += 50)
            {
                if (stop.stop_requested())
                    return false;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            return !stop.stop_requested();
        }
    } // namespace

    Link::~Link()
    {
        Close();
    }

    bool Link::Connect(const std::string& kind, const Endpoint& endpoint,
        const ConnectOptions& options, std::stop_token stop)
    {
        Close();
        m_State.store(LinkState::Connecting, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(m_ErrorMutex);
            m_LastError.clear();
        }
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
            std::lock_guard<std::mutex> lk(m_ErrorMutex);
            m_LastError = lastError;
        }
        m_State.store(LinkState::Failed, std::memory_order_release);
        WL_ERROR_TAG("DRIVE", "{} 连接失败 {}（已尝试 {} 次：{}）",
            KindName(kind), epText, attempts, lastError);
        return false;
    }

    void Link::Close() noexcept
    {
        if (m_Transport)
        {
            m_State.store(LinkState::Closing, std::memory_order_release);
            m_Transport->Close();
            m_Transport.reset();
        }
        m_State.store(LinkState::Idle, std::memory_order_release);
    }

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

    int Link::SendAll(const uint8_t* data, size_t size, std::stop_token stop, int timeoutMs)
    {
        if (m_State.load(std::memory_order_acquire) != LinkState::Connected)
            return 0;
        if (m_Preview)
            return (int)size;
        if (!m_Transport || !data || size == 0)
            return 0;

        // 数据报：一次 Send 就是一个完整报文，不能拆
        if (m_Transport->IsDatagram())
            return m_Transport->Send(data, size);

        size_t off = 0;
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
            if (stop.stop_requested() || std::chrono::steady_clock::now() >= deadline)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return (int)off;
    }

    int Link::Recv(uint8_t* data, size_t capacity, int timeoutMs)
    {
        if (m_State.load(std::memory_order_acquire) != LinkState::Connected)
            return 0;
        if (m_Preview || !m_Transport)
            return 0;
        return m_Transport->Recv(data, capacity, timeoutMs);
    }

    bool Link::IsOpen() const
    {
        if (m_Preview)
            return m_State.load(std::memory_order_acquire) == LinkState::Connected;
        return m_Transport && m_State.load(std::memory_order_acquire) == LinkState::Connected
            && m_Transport->IsOpen();
    }

    std::string Link::LastError() const
    {
        std::lock_guard<std::mutex> lk(m_ErrorMutex);
        return m_LastError;
    }
} // namespace drive
