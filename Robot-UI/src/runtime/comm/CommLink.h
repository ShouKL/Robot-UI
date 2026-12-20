// ============================================================================
// File   : Robot-UI/src/runtime/comm/CommLink.h
// Module : Runtime / Comm
// Brief  : 声明底层通信链路状态枚举与线程安全收发封装类 drive::Link
// Details:
//   - 定义 LinkState 枚举，表示空闲、连接中、已连接、关闭中与失败状态
//   - 声明不可拷贝类 drive::Link，封装 ITransport 并提供连接与超时收发接口
//   - 通过原子变量 m_State 与互斥锁 m_ErrorMutex 保护链路状态及错误信息
// ============================================================================
#pragma once

#include "platform/Transport.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

// 驱动通信模块命名空间，提供传输链路生命周期与收发封装
namespace drive
{
    // 表示通信链路在连接生命周期中的原子状态
    enum class LinkState
    {
        Idle,
        Connecting,
        Connected,
        Closing,
        Failed
    };

    // 封装 ITransport 实例，提供线程安全的连接管理与字节收发接口
    class Link
    {
    public:

        // ----------------------------------------------------------------------------
        // 构造与析构
        // ----------------------------------------------------------------------------
        Link() = default;
        ~Link();

        Link(const Link&) = delete;
        Link& operator=(const Link&) = delete;

        // ----------------------------------------------------------------------------
        // 连接与生命周期控制
        // ----------------------------------------------------------------------------
        // 按指定传输类型与端点建连，支持取消令牌与有限次重试
        bool Connect(const std::string& kind, const Endpoint& endpoint,
            const ConnectOptions& options, std::stop_token stop);
        void SetPreview(bool preview) { m_Preview = preview; }
        bool IsPreview() const { return m_Preview; }
        // 关闭当前传输通道并重置链路状态为 Idle
        void Close() noexcept;

        // ----------------------------------------------------------------------------
        // 数据收发接口
        // ----------------------------------------------------------------------------
        // 通过已连接链路发送字节缓冲区，返回实际发送字节数
        int Send(const uint8_t* data, size_t size);
        // 重载发送接口，直接发送字节向量中的全部数据
        int Send(const std::vector<uint8_t>& bytes);
        // 在超时与取消限制内循环发送完整字节流，数据报模式单次发送
        int SendAll(const uint8_t* data, size_t size, std::stop_token stop, int timeoutMs = 200);
        // 在指定超时时间内从链路读取数据至目标缓冲区
        int Recv(uint8_t* data, size_t capacity, int timeoutMs);

        LinkState State() const { return m_State.load(std::memory_order_acquire); }

        // ----------------------------------------------------------------------------
        // 状态与错误查询
        // ----------------------------------------------------------------------------
        // 判断链路及底层传输通道是否均处于已连接可用状态
        bool IsOpen() const;
        // 线程安全地读取最近一次连接失败的错误文本
        std::string LastError() const;

    private:

        // ----------------------------------------------------------------------------
        // 内部状态成员
        // ----------------------------------------------------------------------------
        std::unique_ptr<ITransport> m_Transport;
        std::atomic<LinkState>      m_State{ LinkState::Idle };
        mutable std::mutex          m_ErrorMutex;
        std::string                 m_LastError;
        bool                        m_Preview = false;
    };
}
