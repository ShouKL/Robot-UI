#pragma once
// ==========================================================================
// Link.h — 一条链路的连接状态机
// --------------------------------------------------------------------------
// 组合一个 ITransport，负责：连接重试、取消、状态迁移、错误归档。
// 不负责节点求值和组帧；Driver 只调用 Connect/Send/Recv/Close。
// ==========================================================================
#include "Transport.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

namespace drive
{
    enum class LinkState
    {
        Idle,
        Connecting,
        Connected,
        Closing,
        Failed
    };

    class Link
    {
    public:
        Link() = default;
        ~Link();

        Link(const Link&) = delete;
        Link& operator=(const Link&) = delete;

        // 按 attempts 重试；stop 可在连接/等待期间取消。
        bool Connect(const std::string& kind, const Endpoint& endpoint,
            const ConnectOptions& options, std::stop_token stop);
        // 预览模式：不建立真实连接，Send 只统计长度，Recv 永远无数据
        void SetPreview(bool preview) { m_Preview = preview; }
        bool IsPreview() const { return m_Preview; }
        void Close() noexcept;

        int Send(const uint8_t* data, size_t size);
        int Send(const std::vector<uint8_t>& bytes);
        // 发满：TCP/串口循环到整帧写完；UDP 一次一个数据报。
        int SendAll(const uint8_t* data, size_t size, std::stop_token stop, int timeoutMs = 200);
        int Recv(uint8_t* data, size_t capacity, int timeoutMs);

        LinkState State() const { return m_State.load(std::memory_order_acquire); }
        bool IsOpen() const;
        std::string LastError() const;

    private:
        std::unique_ptr<ITransport> m_Transport;
        std::atomic<LinkState>      m_State{ LinkState::Idle };
        mutable std::mutex          m_ErrorMutex;
        std::string                 m_LastError;
        bool                        m_Preview = false;
    };
} // namespace drive
