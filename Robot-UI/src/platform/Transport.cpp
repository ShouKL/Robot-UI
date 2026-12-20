// ============================================================================
// File   : Robot-UI/src/platform/Transport.cpp
// Module : Platform / Transport
// Brief  : 实现 TCP、UDP、串口与回环传输通道及 CreateTransport 工厂
// Details:
//   - 内部封装 SerialPort 与 WaitConnected，处理 Win32 重叠串口 I/O 及 WSA 错误格式化
//   - 实现 TcpTransport、UdpTransport、SerialTransport 与 LoopbackTransport 子类
//   - 提供 CreateTransport 工厂函数，按 tcp、udp、serial、loopback 创建传输实例
// ============================================================================
#include "platform/Transport.h"
#include "core/StringUtil.h"

#include "Walnut/Core/Log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

namespace drive
{
    namespace
    {
        // ----------------------------------------------------------------------------
        // Winsock 错误格式化辅助
        // ----------------------------------------------------------------------------
        const char* WsaErrorText(int err)
        {
            switch (err)
            {
            case WSAECONNREFUSED: return "连接被拒绝（对端端口未监听或防火墙拒绝）";
            case WSAETIMEDOUT:    return "连接超时（IP 不可达或被防火墙丢包）";
            case WSAEHOSTUNREACH: return "主机不可达（IP/网段或路由不对）";
            case WSAENETUNREACH:  return "网络不可达（本机不在该网段）";
            case WSAEADDRINUSE:   return "本地端口被占用";
            case WSAEACCES:       return "权限不足或被防火墙拦截";
            case WSAEINVAL:       return "地址/端口参数无效";
            default:              return "连接失败";
            }
        }

        // 将 Winsock 错误码格式化为中文说明与错误号字符串
        std::string WsaError(int err)
        {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%s（WSA %d）", WsaErrorText(err), err);
            return buf;
        }

        // ----------------------------------------------------------------------------
        // Windows 重叠 IO 串口封装
        // ----------------------------------------------------------------------------
        // 基于 Win32 OVERLAPPED 异步机制实现的非阻塞串口读写封装
        class SerialPort
        {
        public:
            HANDLE h = INVALID_HANDLE_VALUE;

            ~SerialPort() { Close(); }

            // 打开串口设备并配置 DCB 参数、超时策略与异步事件句柄
            bool Open(const std::string& com, const SerialOptions& opt)
            {
                if (com.empty())
                    return false;
                // 补全 Win32 设备路径前缀以兼容 COM10 及以上高编号串口
                const std::string path = (com.rfind("\\\\.\\", 0) == 0) ? com : ("\\\\.\\" + com);
                const std::wstring wpath = rui::Utf8ToWide(path);
                h = wpath.empty() ? INVALID_HANDLE_VALUE
                    : CreateFileW(wpath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                        OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
                if (h == INVALID_HANDLE_VALUE)
                    return false;

                DCB dcb = {};
                dcb.DCBlength = sizeof(dcb);
                if (!GetCommState(h, &dcb))
                {
                    Close();
                    return false;
                }
                static const int kDataBits[] = { 5, 6, 7, 8 };
                dcb.BaudRate = opt.baudRate;
                dcb.ByteSize = (BYTE)((opt.dataBits >= 0 && opt.dataBits < 4)
                    ? kDataBits[opt.dataBits] : 8);
                dcb.StopBits = (opt.stopBits == 2) ? TWOSTOPBITS
                    : (opt.stopBits == 1 ? ONE5STOPBITS : ONESTOPBIT);
                dcb.Parity = (opt.parity == 1) ? ODDPARITY
                    : (opt.parity == 2) ? EVENPARITY
                    : (opt.parity == 3) ? MARKPARITY
                    : (opt.parity == 4) ? SPACEPARITY : NOPARITY;
                dcb.fBinary = TRUE;
                dcb.fParity = (opt.parity != 0) ? TRUE : FALSE;
                dcb.fDtrControl = DTR_CONTROL_ENABLE;
                dcb.fRtsControl = RTS_CONTROL_ENABLE;
                if (!SetCommState(h, &dcb))
                {
                    Close();
                    return false;
                }
                // ReadIntervalTimeout 置为 MAXDWORD 以启用立即返回的非阻塞读
                COMMTIMEOUTS t = {};
                t.ReadIntervalTimeout = MAXDWORD;
                t.ReadTotalTimeoutMultiplier = 0;
                t.ReadTotalTimeoutConstant = 0;
                t.WriteTotalTimeoutMultiplier = 0;
                t.WriteTotalTimeoutConstant = 0;
                SetCommTimeouts(h, &t);
                PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
                m_RdEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
                m_WrEvent = CreateEventA(nullptr, TRUE, FALSE, nullptr);
                if (!m_RdEvent || !m_WrEvent)
                {
                    Close();
                    return false;
                }
                WL_INFO_TAG("DRIVE", "串口已打开 {} @{} {}N{}", com, opt.baudRate,
                    (int)dcb.ByteSize, opt.parity);
                return true;
            }

            // 异步写入串口数据并最长等待 500ms 完成，失败返回负一
            int Write(const uint8_t* data, int size)
            {
                if (h == INVALID_HANDLE_VALUE || !data || size <= 0 || !m_WrEvent)
                    return 0;

                // 拷贝至成员写缓冲区确保异步 WriteFile 期间内存地址持续有效
                m_WrBuf.assign(data, data + size);
                ResetEvent(m_WrEvent);
                ZeroMemory(&m_WrOv, sizeof(m_WrOv));
                m_WrOv.hEvent = m_WrEvent;

                DWORD written = 0;
                BOOL ok = WriteFile(h, m_WrBuf.data(), (DWORD)m_WrBuf.size(), &written, &m_WrOv);
                if (!ok)
                {
                    if (GetLastError() != ERROR_IO_PENDING)
                    {
                        m_WrBuf.clear();
                        return -1;
                    }
                    if (WaitForSingleObject(m_WrEvent, 500) != WAIT_OBJECT_0)
                    {
                        // 超时后须取消未决 IO 并等待事件就绪，避免 m_WrOv 悬空
                        CancelIoEx(h, &m_WrOv);
                        WaitForSingleObject(m_WrEvent, INFINITE);
                    }
                    if (!GetOverlappedResult(h, &m_WrOv, &written, FALSE))
                    {
                        m_WrBuf.clear();
                        return (int)written;
                    }
                }
                m_WrBuf.clear();
                return (int)written;
            }

            // 读取串口数据，优先消费内部缓存并支持按 waitMs 异步等待
            int Read(uint8_t* buf, int cap, int waitMs)
            {
                if (h == INVALID_HANDLE_VALUE || !buf || cap <= 0 || !m_RdEvent)
                    return 0;

                // 优先消耗上次异步读取遗留在 m_RdBuf 中的剩余字节
                if (m_RdBytes > m_RdOff)
                {
                    const DWORD avail = m_RdBytes - m_RdOff;
                    const int n = (int)std::min<size_t>((size_t)avail, (size_t)cap);
                    std::memcpy(buf, m_RdBuf.data() + m_RdOff, (size_t)n);
                    m_RdOff += (DWORD)n;
                    if (m_RdOff >= m_RdBytes)
                    {
                        m_RdOff = 0;
                        m_RdBytes = 0;
                    }
                    return n;
                }

                // 仅在无挂起读请求时投递新 ReadFile，避免重复重叠请求冲突
                if (!m_RdPending)
                {
                    if (m_RdBuf.size() < 4096)
                        m_RdBuf.resize(4096);
                    m_RdOff = 0;
                    m_RdBytes = 0;
                    ResetEvent(m_RdEvent);
                    ZeroMemory(&m_RdOv, sizeof(m_RdOv));
                    m_RdOv.hEvent = m_RdEvent;

                    DWORD got = 0;
                    BOOL ok = ReadFile(h, m_RdBuf.data(), (DWORD)m_RdBuf.size(), &got, &m_RdOv);
                    if (ok)
                    {
                        m_RdBytes = got;
                    }
                    else if (GetLastError() == ERROR_IO_PENDING)
                    {
                        m_RdPending = true;
                    }
                    else
                    {
                        return -1;
                    }
                }

                if (m_RdPending)
                {
                    const DWORD wait = (waitMs < 0) ? INFINITE : (DWORD)waitMs;
                    if (WaitForSingleObject(m_RdEvent, wait) != WAIT_OBJECT_0)
                        return 0;
                    DWORD got = 0;
                    if (!GetOverlappedResult(h, &m_RdOv, &got, FALSE))
                    {
                        m_RdPending = false;
                        return -1;
                    }
                    m_RdBytes = got;
                    m_RdPending = false;
                }

                const int n = (int)std::min<size_t>((size_t)m_RdBytes, (size_t)cap);
                if (n > 0)
                    std::memcpy(buf, m_RdBuf.data(), (size_t)n);
                m_RdOff = (DWORD)n;
                if (m_RdOff >= m_RdBytes)
                {
                    m_RdOff = 0;
                    m_RdBytes = 0;
                }
                return n;
            }

            // 取消未决读请求并按序释放串口、事件句柄及内部缓冲区
            void Close()
            {
                if (h != INVALID_HANDLE_VALUE)
                {
                    // 关闭句柄前须 CancelIoEx 并等待完成，防止内核访问已释放内存
                    if (m_RdPending)
                    {
                        CancelIoEx(h, &m_RdOv);
                        WaitForSingleObject(m_RdEvent, INFINITE);
                        DWORD got = 0;
                        GetOverlappedResult(h, &m_RdOv, &got, FALSE);
                        m_RdPending = false;
                    }
                    CloseHandle(h);
                    h = INVALID_HANDLE_VALUE;
                }
                if (m_RdEvent) { CloseHandle(m_RdEvent); m_RdEvent = nullptr; }
                if (m_WrEvent) { CloseHandle(m_WrEvent); m_WrEvent = nullptr; }
                m_RdBuf.clear();
                m_WrBuf.clear();
                m_RdBytes = 0;
                m_RdOff = 0;
            }

        private:
            OVERLAPPED m_RdOv{};
            OVERLAPPED m_WrOv{};
            HANDLE     m_RdEvent = nullptr;
            HANDLE     m_WrEvent = nullptr;
            std::vector<uint8_t> m_RdBuf;
            std::vector<uint8_t> m_WrBuf;
            DWORD      m_RdBytes = 0;
            DWORD      m_RdOff = 0;
            bool       m_RdPending = false;
        };

        // ----------------------------------------------------------------------------
        // 非阻塞 TCP 传输实现
        // ----------------------------------------------------------------------------
        // 分片轮询非阻塞套接字连接结果，兼顾超时控制与 stop_token 取消
        bool WaitConnected(std::stop_token stop, SOCKET s, int timeoutMs, int& err)
        {
            constexpr int kSliceMs = 50;
            int elapsed = 0;
            while (elapsed < timeoutMs)
            {
                if (stop.stop_requested())
                    return false;
                fd_set wf, ef;
                FD_ZERO(&wf);
                FD_ZERO(&ef);
                FD_SET(s, &wf);
                FD_SET(s, &ef);
                timeval tv{ 0, kSliceMs * 1000 };
                const int sel = select(0, nullptr, &wf, &ef, &tv);
                if (sel > 0)
                {
                    // select 就绪后需读取 SO_ERROR 确认异步连接是否真正成功
                    int soErr = 0;
                    int soLen = (int)sizeof(soErr);
                    if (getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &soLen) == 0 && soErr == 0)
                        return true;
                    err = (soErr != 0) ? soErr : WSAGetLastError();
                    return false;
                }
                if (sel < 0)
                {
                    err = WSAGetLastError();
                    return false;
                }
                elapsed += kSliceMs;
            }
            err = WSAETIMEDOUT;
            return false;
        }

        // 基于 Winsock 非阻塞流式套接字实现的 TCP 传输通道
        class TcpTransport final : public ITransport
        {
        public:
            ~TcpTransport() override { Close(); }

            // 解析目标 IP 并以非阻塞模式发起 TCP 连接，支持本地端口绑定与取消
            bool Open(const Endpoint& endpoint, const ConnectOptions& options,
                std::stop_token stop, std::string& error) override
            {
                if (endpoint.host.empty() || endpoint.port <= 0)
                {
                    error = "目标 IP/端口为空";
                    return false;
                }
                sockaddr_in dst{};
                dst.sin_family = AF_INET;
                dst.sin_port = htons((u_short)endpoint.port);
                if (inet_pton(AF_INET, endpoint.host.c_str(), &dst.sin_addr) != 1)
                {
                    error = "目标 IP 无效: " + endpoint.host;
                    return false;
                }

                m_Sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                if (m_Sock == INVALID_SOCKET)
                {
                    error = WsaError(WSAGetLastError());
                    return false;
                }
                u_long nb = 1;
                ioctlsocket(m_Sock, FIONBIO, &nb);

                if (options.localPort > 0)
                {
                    sockaddr_in local{};
                    local.sin_family = AF_INET;
                    local.sin_port = htons((u_short)options.localPort);
                    local.sin_addr.s_addr = INADDR_ANY;
                    // 绑定指定本地端口失败时仅告警并降级为系统自动分配端口
                    if (bind(m_Sock, (sockaddr*)&local, sizeof(local)) == SOCKET_ERROR)
                        WL_WARN_TAG("DRIVE", "TCP 绑定本地端口 {} 失败（继续）", options.localPort);
                    else
                        WL_INFO_TAG("DRIVE", "TCP 本地端口 {}", options.localPort);
                }

                bool ok = false;
                int  err = 0;
                if (connect(m_Sock, (sockaddr*)&dst, sizeof(dst)) == 0)
                {
                    ok = true;
                }
                else
                {
                    err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK || err == WSAEINPROGRESS)
                        ok = WaitConnected(stop, m_Sock, options.timeoutMs, err);
                    else
                        error = WsaError(err);
                }

                if (!ok)
                {
                    if (stop.stop_requested())
                        error = "已取消";
                    else if (error.empty())
                        error = WsaError(err);
                    Close();
                    return false;
                }
                m_Open = true;
                return true;
            }

            // 关闭 TCP 套接字并将通道状态重置为未打开
            void Close() noexcept override
            {
                if (m_Sock != INVALID_SOCKET)
                {
                    closesocket(m_Sock);
                    m_Sock = INVALID_SOCKET;
                }
                m_Open = false;
            }

            // 非阻塞发送 TCP 字节流，WSAEWOULDBLOCK 返回零而致命错误关闭通道
            int Send(const uint8_t* data, size_t size) override
            {
                if (!m_Open)
                    return -1;
                if (!data || size == 0)
                    return 0;
                const int n = ::send(m_Sock, (const char*)data, (int)size, 0);
                if (n == SOCKET_ERROR)
                {
                    const int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK)
                        return 0;
                    Close();
                    return -1;
                }
                return n;
            }

            // 非阻塞接收 TCP 数据，对端关闭或发生套接字错误时关闭通道并返回负一
            int Recv(uint8_t* data, size_t capacity, int  ) override
            {
                if (!m_Open || !data || capacity == 0)
                    return 0;
                const int n = ::recv(m_Sock, (char*)data, (int)capacity, 0);
                if (n == 0)
                {
                    Close();
                    return -1;
                }
                if (n == SOCKET_ERROR)
                {
                    const int err = WSAGetLastError();
                    if (err == WSAEWOULDBLOCK)
                        return 0;
                    Close();
                    return -1;
                }
                return n;
            }

            bool IsOpen() const override { return m_Open; }

        private:
            SOCKET m_Sock = INVALID_SOCKET;
            bool   m_Open = false;
        };

        // ----------------------------------------------------------------------------
        // 非阻塞 UDP 传输实现
        // ----------------------------------------------------------------------------
        // 基于 Winsock 非阻塞数据报套接字实现的 UDP 传输通道
        class UdpTransport final : public ITransport
        {
        public:
            ~UdpTransport() override { Close(); }

            // 初始化非阻塞 UDP 套接字并设置目标端点，支持可选本地端口绑定
            bool Open(const Endpoint& endpoint, const ConnectOptions& options,
                std::stop_token stop, std::string& error) override
            {
                if (stop.stop_requested())
                {
                    error = "已取消";
                    return false;
                }
                sockaddr_in dst{};
                dst.sin_family = AF_INET;
                dst.sin_port = htons((u_short)endpoint.port);
                std::string host = endpoint.host;
                // 发送目标为空或通配地址时回退为本地回环地址 127.0.0.1
                if (host.empty() || host == "0.0.0.0")
                    host = "127.0.0.1";
                if (inet_pton(AF_INET, host.c_str(), &dst.sin_addr) != 1)
                {
                    error = "目标 IP 无效: " + endpoint.host;
                    return false;
                }

                m_Sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                if (m_Sock == INVALID_SOCKET)
                {
                    error = WsaError(WSAGetLastError());
                    return false;
                }
                u_long nb = 1;
                ioctlsocket(m_Sock, FIONBIO, &nb);
                if (options.localPort > 0)
                {
                    sockaddr_in local{};
                    local.sin_family = AF_INET;
                    local.sin_port = htons((u_short)options.localPort);
                    local.sin_addr.s_addr = INADDR_ANY;
                    if (bind(m_Sock, (sockaddr*)&local, sizeof(local)) == SOCKET_ERROR)
                        WL_WARN_TAG("DRIVE", "UDP 绑定本地端口 {} 失败（继续）", options.localPort);
                    else
                        WL_INFO_TAG("DRIVE", "UDP 本地端口 {}", options.localPort);
                }
                m_Dst = dst;
                m_Open = true;
                return true;
            }

            // 关闭 UDP 套接字并重置打开状态
            void Close() noexcept override
            {
                if (m_Sock != INVALID_SOCKET)
                {
                    closesocket(m_Sock);
                    m_Sock = INVALID_SOCKET;
                }
                m_Open = false;
            }

            // 向预设目标地址发送单个 UDP 数据报
            int Send(const uint8_t* data, size_t size) override
            {
                if (!m_Open || !data || size == 0)
                    return 0;
                return ::sendto(m_Sock, (const char*)data, (int)size, 0,
                    (sockaddr*)&m_Dst, sizeof(m_Dst));
            }

            // 非阻塞接收 UDP 数据报，缓冲区不足触发 WSAEMSGSIZE 时返回负二
            int Recv(uint8_t* data, size_t capacity, int  ) override
            {
                if (!m_Open || !data || capacity == 0)
                    return 0;
                sockaddr_in from{};
                int fromLen = sizeof(from);
                const int n = ::recvfrom(m_Sock, (char*)data, (int)capacity, 0,
                    (sockaddr*)&from, &fromLen);
                if (n == SOCKET_ERROR && WSAGetLastError() == WSAEMSGSIZE)
                    return -2;
                return n;
            }

            bool IsOpen() const override { return m_Open; }
            bool IsDatagram() const override { return true; }

        private:
            SOCKET      m_Sock = INVALID_SOCKET;
            sockaddr_in m_Dst{};
            bool        m_Open = false;
        };

        // ----------------------------------------------------------------------------
        // 串口与回环传输适配实现
        // ----------------------------------------------------------------------------
        // 将内部 SerialPort 异步串口封装适配为统一 ITransport 接口
        class SerialTransport final : public ITransport
        {
        public:
            ~SerialTransport() override { Close(); }

            // 检查取消令牌并委托底层 SerialPort 打开串口设备
            bool Open(const Endpoint& endpoint, const ConnectOptions& options,
                std::stop_token stop, std::string& error) override
            {
                if (stop.stop_requested())
                {
                    error = "已取消";
                    return false;
                }
                if (!m_Port.Open(endpoint.comPort, options.serial))
                {
                    error = "串口打开失败: " + endpoint.comPort;
                    return false;
                }
                return true;
            }

            void Close() noexcept override { m_Port.Close(); }

            int Send(const uint8_t* data, size_t size) override
            {
                return m_Port.Write(data, (int)size);
            }

            int Recv(uint8_t* data, size_t capacity, int timeoutMs) override
            {
                return m_Port.Read(data, (int)capacity, timeoutMs);
            }

            bool IsOpen() const override { return m_Port.h != INVALID_HANDLE_VALUE; }

        private:
            SerialPort m_Port;
        };
        // 用于离线或自测场景的空操作回环传输实现，发送直接成功且接收无数据
        class LoopbackTransport final : public ITransport
        {
        public:
            bool Open(const Endpoint&, const ConnectOptions&, std::stop_token, std::string&) override
            {
                m_Open = true;
                return true;
            }
            void Close() noexcept override { m_Open = false; }
            int Send(const uint8_t*, size_t size) override { return m_Open ? (int)size : -1; }
            int Recv(uint8_t*, size_t, int) override { return 0; }
            bool IsOpen() const override { return m_Open; }
        private:
            std::atomic<bool> m_Open{ false };
        };
    }

    // ----------------------------------------------------------------------------
    // 传输实例工厂函数
    // ----------------------------------------------------------------------------
    // 按协议名称实例化对应的 ITransport 实现，未知类型返回空指针
    std::unique_ptr<ITransport> CreateTransport(const std::string& kind)
    {
        if (kind == "tcp")
            return std::make_unique<TcpTransport>();
        if (kind == "udp")
            return std::make_unique<UdpTransport>();
        if (kind == "serial")
            return std::make_unique<SerialTransport>();
        if (kind == "loopback")
            return std::make_unique<LoopbackTransport>();
        return nullptr;
    }
}
