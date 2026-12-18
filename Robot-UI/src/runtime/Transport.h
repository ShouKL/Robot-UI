#pragma once
// ==========================================================================
// Transport.h — 字节通道抽象：TCP / UDP / 串口
// --------------------------------------------------------------------------
// 只负责“打开通道、发字节、收字节、关闭”，不负责重试/状态机/求值。
// 所有等待都可以被 std::stop_token 取消。
// ==========================================================================
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>

namespace drive
{
    struct Endpoint
    {
        std::string host;
        int         port = 0;
        std::string comPort;
    };

    struct SerialOptions
    {
        int baudRate = 115200;
        int dataBits = 3;   // 0=5,1=6,2=7,3=8
        int stopBits = 0;   // 0=1,1=1.5,2=2
        int parity = 0;     // 0=None,1=Odd,2=Even,3=Mark,4=Space
    };

    struct ConnectOptions
    {
        int           attempts = 1;        // 总尝试次数（含第一次）
        int           retryIntervalMs = 1000;
        int           timeoutMs = 3000;    // 单次 connect 超时
        int           localPort = 0;       // 0=系统分配
        SerialOptions serial;
    };

    class ITransport
    {
    public:
        virtual ~ITransport() = default;
        // 单次打开（不重试）；失败时 error 填可读原因。
        virtual bool Open(const Endpoint& endpoint, const ConnectOptions& options,
            std::stop_token stop, std::string& error) = 0;
        virtual void Close() noexcept = 0;
        virtual int  Send(const uint8_t* data, size_t size) = 0;
        // timeoutMs < 0 表示阻塞到有数据；0 表示非阻塞。
        virtual int  Recv(uint8_t* data, size_t capacity, int timeoutMs) = 0;
        virtual bool IsOpen() const = 0;
        // 数据报传输（UDP）：一次 Send/Recv 就是一个报文，且不可分片发送。
        virtual bool IsDatagram() const { return false; }
    };

    // kind: "tcp" / "udp" / "serial"；未知类型返回 nullptr。
    std::unique_ptr<ITransport> CreateTransport(const std::string& kind);
} // namespace drive
