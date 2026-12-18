// ==========================================================================
// Transport.cpp — TCP / UDP / 串口的具体字节通道实现
// ==========================================================================
#include "Transport.h"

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

        std::string WsaError(int err)
        {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%s（WSA %d）", WsaErrorText(err), err);
            return buf;
        }

        // ----------------------------------------------------------------------
        // 串口：overlapped 句柄 + DCB + 零读超时（行为与旧实现一致）
        // ----------------------------------------------------------------------
        class SerialPort
        {
        public:
            HANDLE h = INVALID_HANDLE_VALUE;

            ~SerialPort() { Close(); }

            bool Open(const std::string& com, const SerialOptions& opt)
            {
                if (com.empty())
                    return false;
                const std::string path = "\\\\.\\" + com;
                h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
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

            // 常驻 OVERLAPPED：取消后必须等这次 I/O 真正完成，才能释放/复用结构。
            int Write(const uint8_t* data, int size)
            {
                if (h == INVALID_HANDLE_VALUE || !data || size <= 0 || !m_WrEvent)
                    return 0;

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
                        CancelIoEx(h, &m_WrOv);
                        WaitForSingleObject(m_WrEvent, INFINITE);
                    }
                    if (!GetOverlappedResult(h, &m_WrOv, &written, FALSE))
                    {
                        // 取消/设备错误：返回已写出的字节数（可能为 0），由上层决定是否重发
                        m_WrBuf.clear();
                        return (int)written;
                    }
                }
                m_WrBuf.clear();
                return (int)written;
            }

            // 读：只发一次异步读，未完成就保留 pending；下次调用继续等同一个 OVERLAPPED。
            int Read(uint8_t* buf, int cap, int waitMs)
            {
                if (h == INVALID_HANDLE_VALUE || !buf || cap <= 0 || !m_RdEvent)
                    return 0;

                if (!m_RdPending)
                {
                    if (m_RdBuf.size() < 4096)
                        m_RdBuf.resize(4096);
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
                        return 0;   // 仍 pending，下次再取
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
                m_RdBytes = 0;
                return n;
            }

            void Close()
            {
                if (h != INVALID_HANDLE_VALUE)
                {
                    // 取消挂起的读，并等它真正完成，避免 I/O 管理器写回已释放的 OVERLAPPED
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
            }

        private:
            OVERLAPPED m_RdOv{};
            OVERLAPPED m_WrOv{};
            HANDLE     m_RdEvent = nullptr;
            HANDLE     m_WrEvent = nullptr;
            std::vector<uint8_t> m_RdBuf;
            std::vector<uint8_t> m_WrBuf;
            DWORD      m_RdBytes = 0;
            bool       m_RdPending = false;
        };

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

        // ----------------------------------------------------------------------
        // TCP
        // ----------------------------------------------------------------------
        class TcpTransport final : public ITransport
        {
        public:
            ~TcpTransport() override { Close(); }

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

            void Close() noexcept override
            {
                if (m_Sock != INVALID_SOCKET)
                {
                    closesocket(m_Sock);
                    m_Sock = INVALID_SOCKET;
                }
                m_Open = false;
            }

            int Send(const uint8_t* data, size_t size) override
            {
                if (!m_Open || !data || size == 0)
                    return 0;
                return ::send(m_Sock, (const char*)data, (int)size, 0);
            }

            int Recv(uint8_t* data, size_t capacity, int /*timeoutMs*/) override
            {
                if (!m_Open || !data || capacity == 0)
                    return 0;
                return ::recv(m_Sock, (char*)data, (int)capacity, 0);
            }

            bool IsOpen() const override { return m_Open; }

        private:
            SOCKET m_Sock = INVALID_SOCKET;
            bool   m_Open = false;
        };

        // ----------------------------------------------------------------------
        // UDP
        // ----------------------------------------------------------------------
        class UdpTransport final : public ITransport
        {
        public:
            ~UdpTransport() override { Close(); }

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

            void Close() noexcept override
            {
                if (m_Sock != INVALID_SOCKET)
                {
                    closesocket(m_Sock);
                    m_Sock = INVALID_SOCKET;
                }
                m_Open = false;
            }

            int Send(const uint8_t* data, size_t size) override
            {
                if (!m_Open || !data || size == 0)
                    return 0;
                return ::sendto(m_Sock, (const char*)data, (int)size, 0,
                    (sockaddr*)&m_Dst, sizeof(m_Dst));
            }

            int Recv(uint8_t* data, size_t capacity, int /*timeoutMs*/) override
            {
                if (!m_Open || !data || capacity == 0)
                    return 0;
                sockaddr_in from{};
                int fromLen = sizeof(from);
                const int n = ::recvfrom(m_Sock, (char*)data, (int)capacity, 0,
                    (sockaddr*)&from, &fromLen);
                if (n == SOCKET_ERROR && WSAGetLastError() == WSAEMSGSIZE)
                    return -2;   // 数据报大于缓冲：整包已被丢弃，交给上层计数
                return n;
            }

            bool IsOpen() const override { return m_Open; }
            bool IsDatagram() const override { return true; }

        private:
            SOCKET      m_Sock = INVALID_SOCKET;
            sockaddr_in m_Dst{};
            bool        m_Open = false;
        };

        // ----------------------------------------------------------------------
        // Serial
        // ----------------------------------------------------------------------
        class SerialTransport final : public ITransport
        {
        public:
            ~SerialTransport() override { Close(); }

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
        // Simulate 专用：纯内存通道，不创建任何 socket。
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
    } // namespace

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
} // namespace drive
