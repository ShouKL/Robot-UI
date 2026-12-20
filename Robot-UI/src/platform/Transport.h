// ============================================================================
// File   : Robot-UI/src/platform/Transport.h
// Module : Platform / Transport
// Brief  : 定义通信传输抽象接口 ITransport、连接参数与工厂声明
// Details:
//   - 在 drive 命名空间下定义 Endpoint、SerialOptions 与 ConnectOptions 连接配置
//   - 声明 ITransport 虚接口，规范 Open、Close、Send、Recv、IsOpen 及 IsDatagram
//   - 声明 CreateTransport 工厂函数，按传输类型返回 std::unique_ptr<ITransport>
// ============================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>

// 驱动通信传输层命名空间，定义连接配置与统一传输接口
namespace drive
{
    // ----------------------------------------------------------------------------
    // 端点与连接选项定义
    // ----------------------------------------------------------------------------
    // 通信目标端点描述，涵盖网络主机端口与串口设备名
    struct Endpoint
    {
        std::string host;
        int         port = 0;
        std::string comPort;
    };

    // 串口通信参数配置，包含波特率及数据位校验位索引
    struct SerialOptions
    {
        int baudRate = 115200;
        int dataBits = 3;
        int stopBits = 0;
        int parity = 0;
    };

    // 传输层连接选项，控制重连次数、超时、本地端口及串口参数
    struct ConnectOptions
    {
        int           attempts = 1;
        int           retryIntervalMs = 1000;
        int           timeoutMs = 3000;
        int           localPort = 0;
        SerialOptions serial;
    };

    // ----------------------------------------------------------------------------
    // 传输抽象接口与工厂
    // ----------------------------------------------------------------------------
    // 统一字节流与数据报传输抽象接口，屏蔽底层协议差异
    class ITransport
    {
    public:
        virtual ~ITransport() = default;
        // 按端点与选项打开传输通道，支持 stop_token 取消并返回错误信息
        virtual bool Open(const Endpoint& endpoint, const ConnectOptions& options,
            std::stop_token stop, std::string& error) = 0;
        // 关闭当前传输通道并释放底层句柄或套接字资源
        virtual void Close() noexcept = 0;
        // 发送指定字节数据，返回实际写入字节数，通道异常时返回负值
        virtual int  Send(const uint8_t* data, size_t size) = 0;
        // 接收数据至缓冲区，返回读取字节数，无数据时返回零而断连返回负值
        virtual int  Recv(uint8_t* data, size_t capacity, int timeoutMs) = 0;
        virtual bool IsOpen() const = 0;
        virtual bool IsDatagram() const { return false; }
    };

    // 按类型字符串创建 tcp、udp、serial 或 loopback 传输实例
    std::unique_ptr<ITransport> CreateTransport(const std::string& kind);
}
