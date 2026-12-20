// ============================================================================
// File   : plugins/mavlink/mavlink.cpp
// Module : Plugin / Protocol
// Brief  : 实现 MAVLink 2 协议插件，支持网络/串口收发、心跳维护及状态界面展示
// Details:
//   - 以 State 维护连接、端点、收发统计与 latestMessages 缓存，支持 Winsock UDP/TCP 及串口通信
//   - 通过 PollTransport、ConsumeReceived 与 HandleMessage 解析消息并周期发送心跳包
//   - 提供 DrawConnection 视图展示状态及 PickDialectXml 选取方言 XML，在关闭钩子中清理 Socket
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>

#include <imgui.h>
#include <rui_plugin.h>
#include <rui_util.h>

#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include <common/mavlink.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

// ----------------------------------------------------------------------------
// 全局状态与实例定义
// ----------------------------------------------------------------------------
// 维护 MAVLink 插件的链路句柄、配置参数、速率统计与报文缓存
struct State
{
    bool initialised = false;
    bool wsaStarted = false;
    bool connected = false;
    std::string currentProtocolPath;
    uint64_t currentProtocolRevision = 0;
    std::string transport = "udp";
    std::string customXmlPath;

    SOCKET socket = INVALID_SOCKET;
    HANDLE serial = INVALID_HANDLE_VALUE;
    sockaddr_in peer{};
    bool peerValid = false;
    std::string peerText;

    int  localPort = 14550;
    int  boundPort = 14550;
    char remoteHost[96] = "127.0.0.1";
    int  remotePort = 14550;
    std::string comPort;
    int  baudRate = 115200;
    int  dataBits = 3;
    int  stopBits = 0;
    int  parity = 0;
    int  sysid = 255;
    int  compid = 190;
    bool autoPeer = true;
    bool sendHeartbeat = true;

    std::string lastError;
    mavlink_status_t parseStatus{};

    double uptime = 0.0;
    double heartbeatAccum = 1.0;
    double rateWindowTime = 0.0;
    double lastPacketUptime = -1.0;
    uint64_t packetsReceived = 0;
    uint64_t bytesReceived = 0;
    uint64_t messagesReceived = 0;
    uint64_t packetsWindow = 0;
    uint64_t messagesWindow = 0;
    double   packetsPerSecond = 0.0;
    double   messagesPerSecond = 0.0;
    bool     firstPacketLogged = false;
    bool     firstMessageLogged = false;

    uint8_t  vehicleSysid = 0;
    uint8_t  vehicleCompid = 0;

    std::map<uint32_t, mavlink_message_t> latestMessages;
};

State g;

struct RuntimeInstance
{
    std::string path;
};
RuntimeInstance* g_RuntimeInstance = nullptr;

void Disconnect();

void SetError(const std::string& message)
{
    g.lastError = message;
    if (!message.empty())
        RUI_LOG_WARN("MAVLink: %s", message.c_str());
}

void ClearError()
{
    g.lastError.clear();
}

// ----------------------------------------------------------------------------
// 宿主配置与方言文件选择
// ----------------------------------------------------------------------------
// 弹出系统文件选择框选取 MAVLink 方言 XML 并返回 UTF-8 路径
bool PickDialectXml(std::string& outPath)
{
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    const RuiHostApi* api = rui::Host();
    ofn.hwndOwner = (api && api->native_window)
        ? reinterpret_cast<HWND>(api->native_window()) : nullptr;
    ofn.lpstrFilter = L"MAVLink dialect XML (*.xml)\0*.xml\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Select MAVLink Dialect XML";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn))
        return false;

    // 将 UTF-16 路径转为 UTF-8 并裁掉末尾空字符
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        return false;
    std::string path(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, file, -1, path.data(), bytes, nullptr, nullptr);
    path.resize(static_cast<size_t>(bytes - 1));
    outPath = std::move(path);
    return !outPath.empty();
}

// 将用户可编辑的自动对端、节点 ID 与心跳开关写回宿主配置
void PersistSettings()
{
    rui::ProtocolSettingSetBool("auto_peer", g.autoPeer);
    rui::ProtocolSettingSetInt("sysid", g.sysid);
    rui::ProtocolSettingSetInt("compid", g.compid);
    rui::ProtocolSettingSetBool("send_heartbeat", g.sendHeartbeat);
}

// 从宿主配置加载链路、串口与 MAVLink 参数并回填缺失默认值
void LoadSettingsFromHost()
{
    std::string transport;
    if (rui::ProtocolSettingGetString("comm.link.transport", transport) && !transport.empty())
        g.transport = rui::ToLower(transport);
    else
    {
        g.transport = "udp";
        rui::ProtocolSettingSetString("comm.link.transport", "udp");
    }
    int localPort = 0;
    if (rui::ProtocolSettingGetInt("comm.link.local_port", localPort))
        g.localPort = std::clamp(localPort, 0, 65535);
    else
    {
        g.localPort = 14550;
        rui::ProtocolSettingSetInt("comm.link.local_port", g.localPort);
    }

    std::string host;
    if (rui::ProtocolSettingGetString("comm.link.host", host) && !host.empty())
    {
        std::snprintf(g.remoteHost, sizeof(g.remoteHost), "%s", host.c_str());
    }
    else
    {
        std::snprintf(g.remoteHost, sizeof(g.remoteHost), "%s", "127.0.0.1");
        rui::ProtocolSettingSetString("comm.link.host", g.remoteHost);
    }

    int remotePort = 0;
    if (rui::ProtocolSettingGetInt("comm.link.remote_port", remotePort))
        g.remotePort = std::clamp(remotePort, 1, 65535);
    else
    {
        g.remotePort = 14550;
        rui::ProtocolSettingSetInt("comm.link.remote_port", g.remotePort);
    }

    bool autoPeer = true;
    if (rui::ProtocolSettingGetBool("auto_peer", autoPeer))
        g.autoPeer = autoPeer;
    else
    {
        g.autoPeer = true;
        rui::ProtocolSettingSetBool("auto_peer", g.autoPeer);
    }

    // 串口配置缺失时仅恢复内存默认值，不自动写回宿主配置
    g.comPort.clear();
    g.baudRate = 115200;
    g.dataBits = 3;
    g.stopBits = 0;
    g.parity = 0;
    std::string comPort;
    if (rui::ProtocolSettingGetString("comm.serial.com_port", comPort))
        g.comPort = comPort;
    int baudRate = 0;
    if (rui::ProtocolSettingGetInt("comm.serial.baud_rate", baudRate) && baudRate > 0)
        g.baudRate = baudRate;
    int dataBits = 0;
    if (rui::ProtocolSettingGetInt("comm.serial.data_bits", dataBits))
        g.dataBits = std::clamp(dataBits, 0, 3);
    int stopBits = 0;
    if (rui::ProtocolSettingGetInt("comm.serial.stop_bits", stopBits))
        g.stopBits = std::clamp(stopBits, 0, 2);
    int parity = 0;
    if (rui::ProtocolSettingGetInt("comm.serial.parity", parity))
        g.parity = std::clamp(parity, 0, 4);

    int sysid = 0;
    if (rui::ProtocolSettingGetInt("sysid", sysid))
        g.sysid = std::clamp(sysid, 1, 255);
    else
    {
        g.sysid = 255;
        rui::ProtocolSettingSetInt("sysid", g.sysid);
    }

    int compid = 0;
    if (rui::ProtocolSettingGetInt("compid", compid))
        g.compid = std::clamp(compid, 0, 255);
    else
    {
        g.compid = 190;
        rui::ProtocolSettingSetInt("compid", g.compid);
    }

    bool sendHeartbeat = true;
    if (rui::ProtocolSettingGetBool("send_heartbeat", sendHeartbeat))
        g.sendHeartbeat = sendHeartbeat;
    else
    {
        g.sendHeartbeat = true;
        rui::ProtocolSettingSetBool("send_heartbeat", g.sendHeartbeat);
    }

    std::string xmlPath;
    if (rui::ProtocolSettingGetString("custom_xml", xmlPath))
        g.customXmlPath = xmlPath;
    else
        g.customXmlPath.clear();

}

// ----------------------------------------------------------------------------
// 网络与串口传输层
// ----------------------------------------------------------------------------
// 将主机名与端口解析为 IPv4 地址结构并区分 TCP 流与 UDP 数据报
bool ResolveHost(const char* host, int port, sockaddr_in& out, bool stream = false)
{
    if (!host || !*host || port <= 0 || port > 65535)
        return false;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = stream ? SOCK_STREAM : SOCK_DGRAM;
    hints.ai_protocol = stream ? IPPROTO_TCP : IPPROTO_UDP;
    addrinfo* result = nullptr;
    char portText[16];
    std::snprintf(portText, sizeof(portText), "%d", port);
    if (getaddrinfo(host, portText, &hints, &result) != 0 || !result)
        return false;
    out = *reinterpret_cast<sockaddr_in*>(result->ai_addr);
    freeaddrinfo(result);
    return true;
}

std::string EndpointText(const sockaddr_in& addr)
{
    char ip[INET_ADDRSTRLEN]{};
    inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
    char text[64];
    std::snprintf(text, sizeof(text), "%s:%u", ip, static_cast<unsigned>(ntohs(addr.sin_port)));
    return text;
}

// 通过 select 轮询等待非阻塞套接字连接完成并同步 WSA 错误码
bool WaitSocketConnected(SOCKET s, int timeoutMs)
{
    const ULONGLONG start = GetTickCount64();
    while (GetTickCount64() - start < static_cast<ULONGLONG>(timeoutMs))
    {
        fd_set wf, ef;
        FD_ZERO(&wf);
        FD_ZERO(&ef);
        FD_SET(s, &wf);
        FD_SET(s, &ef);
        timeval tv{ 0, 50 * 1000 };
        const int selected = select(0, nullptr, &wf, &ef, &tv);
        if (selected > 0)
        {
            int soError = 0;
            int soLength = sizeof(soError);
            // 利用 SO_ERROR 校验异步连接最终状态并将错误同步到 WSASetLastError
            if (getsockopt(s, SOL_SOCKET, SO_ERROR,
                    reinterpret_cast<char*>(&soError), &soLength) == 0 && soError == 0)
                return true;
            WSASetLastError(soError != 0 ? soError : WSAGetLastError());
            return false;
        }
        if (selected < 0)
            return false;
    }
    WSASetLastError(WSAETIMEDOUT);
    return false;
}

// 按当前传输模式发送原始字节并在链路故障时断开连接
bool SendBytes(const void* data, size_t size)
{
    if (!g.connected || !data || size == 0 || !g.peerValid)
        return false;

    if (g.transport == "udp")
    {
        if (g.socket == INVALID_SOCKET)
            return false;
        const int sent = sendto(g.socket, static_cast<const char*>(data), static_cast<int>(size),
            0, reinterpret_cast<const sockaddr*>(&g.peer), sizeof(g.peer));
        if (sent == SOCKET_ERROR)
        {
            const int err = WSAGetLastError();
            // UDP 忽略瞬时阻塞与对端重置错误，避免单次发包抖动触发报错
            if (err != WSAEWOULDBLOCK && err != WSAECONNRESET)
                SetError("Send failed, Winsock error " + std::to_string(err));
            return false;
        }
        return sent == static_cast<int>(size);
    }

    if (g.transport == "tcp")
    {
        if (g.socket == INVALID_SOCKET)
            return false;
        const char* cursor = static_cast<const char*>(data);
        size_t left = size;
        while (left > 0)
        {
            const int sent = send(g.socket, cursor, static_cast<int>(left), 0);
            if (sent == SOCKET_ERROR)
            {
                const int err = WSAGetLastError();
                // TCP 发送缓冲区满时通过 select 等待可写最多 100 毫秒
                if (err == WSAEWOULDBLOCK)
                {
                    fd_set wf;
                    FD_ZERO(&wf);
                    FD_SET(g.socket, &wf);
                    timeval tv{ 0, 100 * 1000 };
                    if (select(0, nullptr, &wf, nullptr, &tv) > 0)
                        continue;
                    return false;
                }
                if (err == WSAECONNRESET || err == WSAECONNABORTED)
                    SetError("TCP connection closed");
                else
                    SetError("Send failed, Winsock error " + std::to_string(err));
                Disconnect();
                return false;
            }
            if (sent <= 0)
            {
                Disconnect();
                return false;
            }
            cursor += sent;
            left -= static_cast<size_t>(sent);
        }
        return true;
    }

    if (g.transport == "serial")
    {
        if (g.serial == INVALID_HANDLE_VALUE)
            return false;
        const uint8_t* cursor = static_cast<const uint8_t*>(data);
        DWORD left = static_cast<DWORD>(size);
        while (left > 0)
        {
            DWORD written = 0;
            if (!WriteFile(g.serial, cursor, left, &written, nullptr) || written == 0)
            {
                SetError("Serial write failed, Win32 error " + std::to_string(GetLastError()));
                Disconnect();
                return false;
            }
            cursor += written;
            left -= written;
        }
        return true;
    }
    return false;
}

// 构造并发送地面站类型的 MAVLink HEARTBEAT 心跳包
void SendHeartbeat()
{
    if (!g.connected || !g.peerValid)
        return;
    mavlink_message_t msg{};
    mavlink_msg_heartbeat_pack(static_cast<uint8_t>(g.sysid),
        static_cast<uint8_t>(g.compid), &msg,
        MAV_TYPE_GCS, MAV_AUTOPILOT_INVALID, 0, 0, MAV_STATE_ACTIVE);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const uint16_t length = mavlink_msg_to_send_buffer(buffer, &msg);
    SendBytes(buffer, length);
}

// ----------------------------------------------------------------------------
// 会话生命周期与连接管理
// ----------------------------------------------------------------------------
// 重置 MAVLink 通道解析状态、收发速率统计与远端节点缓存
void ResetSessionData()
{
    mavlink_reset_channel_status(MAVLINK_COMM_0);
    g.parseStatus = {};
    g.vehicleSysid = 0;
    g.vehicleCompid = 0;
    g.latestMessages.clear();
    g.packetsReceived = 0;
    g.bytesReceived = 0;
    g.messagesReceived = 0;
    g.packetsWindow = 0;
    g.messagesWindow = 0;
    g.packetsPerSecond = 0.0;
    g.messagesPerSecond = 0.0;
    g.rateWindowTime = 0.0;
    g.lastPacketUptime = -1.0;
    g.firstPacketLogged = false;
    g.firstMessageLogged = false;
    g.peerValid = false;
    g.peerText.clear();
}

const char* TransportName()
{
    if (g.transport == "tcp") return "TCP";
    if (g.transport == "serial") return "SERIAL";
    return "UDP";
}

// 关闭已打开的 Winsock 套接字或串口句柄并复位连接状态
void CloseSocket(bool log)
{
    if (g.socket != INVALID_SOCKET)
    {
        closesocket(g.socket);
        g.socket = INVALID_SOCKET;
    }
    if (g.serial != INVALID_HANDLE_VALUE)
    {
        CloseHandle(g.serial);
        g.serial = INVALID_HANDLE_VALUE;
    }
    g.connected = false;
    if (log)
        RUI_LOG_INFO("MAVLink: %s link closed", TransportName());
}

// 断开当前传输链路并清空已记录的对端地址信息
void Disconnect()
{
    CloseSocket(true);
    g.peerValid = false;
    g.peerText.clear();
}

// 校验传输与节点参数、初始化 Winsock 环境并重置会话状态
bool Connect()
{
    ClearError();
    if (g.connected)
        return true;
    if (g.transport != "udp" && g.transport != "tcp" && g.transport != "serial")
    {
        SetError("Unsupported comm.link.transport: " + g.transport);
        return false;
    }
    if (g.sysid < 1 || g.sysid > 255 || g.compid < 0 || g.compid > 255)
    {
        SetError("System ID must be 1..255 and Component ID must be 0..255");
        return false;
    }
    // 按需初始化 Winsock 2.2 并缓存状态供后续重连复用
    if (!g.wsaStarted)
    {
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {
            SetError("WSAStartup failed");
            return false;
        }
        g.wsaStarted = true;
    }

    g.peer = {};
    g.boundPort = 0;
    ResetSessionData();
    g.heartbeatAccum = 0.0;

    if (g.transport == "udp")
    {
        if (g.localPort < 0 || g.localPort > 65535 || g.remotePort <= 0 || g.remotePort > 65535)
        {
            SetError("UDP local/remote port out of range (0..65535)");
            return false;
        }
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
        {
            SetError("Failed to create UDP socket: " + std::to_string(WSAGetLastError()));
            return false;
        }
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons(static_cast<u_short>(g.localPort));
        if (bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
        {
            const int err = WSAGetLastError();
            closesocket(s);
            SetError("Failed to bind local UDP port " + std::to_string(g.localPort) +
                ", Winsock error " + std::to_string(err));
            return false;
        }
        u_long nonBlocking = 1;
        if (ioctlsocket(s, FIONBIO, &nonBlocking) == SOCKET_ERROR)
        {
            closesocket(s);
            SetError("Failed to set UDP socket non-blocking");
            return false;
        }
        // 本地端口为 0 时通过 getsockname 获取系统实际分配端口
        sockaddr_in actual{};
        int actualSize = sizeof(actual);
        g.boundPort = getsockname(s, reinterpret_cast<sockaddr*>(&actual), &actualSize) == 0
            ? ntohs(actual.sin_port) : g.localPort;
        g.socket = s;
        g.connected = true;
        if (!g.autoPeer)
        {
            if (!ResolveHost(g.remoteHost, g.remotePort, g.peer))
            {
                Disconnect();
                SetError("Failed to resolve remote host or port");
                return false;
            }
            g.peerValid = true;
            g.peerText = EndpointText(g.peer);
            // 将心跳累加器预置为 1 秒以便连接建立后首帧立即发送心跳
            g.heartbeatAccum = 1.0;
        }
        RUI_LOG_INFO("MAVLink: UDP bound on port %d, mode=%s, sysid=%d, compid=%d",
            g.boundPort, g.autoPeer ? "auto-peer" : "manual-peer", g.sysid, g.compid);
        return true;
    }

    if (g.transport == "tcp")
    {
        if (g.localPort < 0 || g.localPort > 65535 || g.remotePort <= 0 || g.remotePort > 65535)
        {
            SetError("TCP local/remote port out of range (0..65535)");
            return false;
        }
        sockaddr_in destination{};
        if (!ResolveHost(g.remoteHost, g.remotePort, destination, true))
        {
            SetError("Failed to resolve TCP remote host or port: " + std::string(g.remoteHost));
            return false;
        }
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
        {
            SetError("Failed to create TCP socket: " + std::to_string(WSAGetLastError()));
            return false;
        }
        u_long nonBlocking = 1;
        ioctlsocket(s, FIONBIO, &nonBlocking);
        if (g.localPort > 0)
        {
            sockaddr_in local{};
            local.sin_family = AF_INET;
            local.sin_addr.s_addr = htonl(INADDR_ANY);
            local.sin_port = htons(static_cast<u_short>(g.localPort));
            if (bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == SOCKET_ERROR)
            {
                const int err = WSAGetLastError();
                closesocket(s);
                SetError("Failed to bind local TCP port " + std::to_string(g.localPort) +
                    ", Winsock error " + std::to_string(err));
                return false;
            }
        }
        // 非阻塞套接字 connect 返回 WSAEWOULDBLOCK 时等待 3 秒完成握手
        if (connect(s, reinterpret_cast<sockaddr*>(&destination), sizeof(destination)) == SOCKET_ERROR)
        {
            const int err = WSAGetLastError();
            if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS)
            {
                closesocket(s);
                SetError("TCP connect failed: " + std::string(g.remoteHost) + ":" +
                    std::to_string(g.remotePort) + " (WSA " + std::to_string(err) + ")");
                return false;
            }
            if (!WaitSocketConnected(s, 3000))
            {
                const int timeoutError = WSAGetLastError();
                closesocket(s);
                SetError("TCP connect failed: " + std::string(g.remoteHost) + ":" +
                    std::to_string(g.remotePort) + " (WSA " + std::to_string(timeoutError) + ")");
                return false;
            }
        }
        // 启用 TCP_NODELAY 禁用 Nagle 算法以降低 MAVLink 控制指令延迟
        BOOL noDelay = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY,
            reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        g.socket = s;
        g.connected = true;
        g.peerValid = true;
        g.boundPort = g.localPort;
        g.peerText = std::string(g.remoteHost) + ":" + std::to_string(g.remotePort);
        g.heartbeatAccum = 1.0;
        RUI_LOG_INFO("MAVLink: TCP connected to %s, sysid=%d, compid=%d",
            g.peerText.c_str(), g.sysid, g.compid);
        return true;
    }

    if (g.comPort.empty())
    {
        SetError("Serial port not configured: comm.serial.com_port is empty");
        return false;
    }
    std::string path = g.comPort;
    // 为串口名补齐 Win32 设备前缀并转 UTF-16 以支持 COM10 及以上端口
    if (path.rfind("\\\\.\\", 0) != 0)
        path = "\\\\.\\" + path;
    const std::wstring widePath = rui::Utf8ToWide(path);
    HANDLE serial = widePath.empty() ? INVALID_HANDLE_VALUE
        : CreateFileW(widePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING, 0, nullptr);
    if (serial == INVALID_HANDLE_VALUE)
    {
        SetError("Failed to open serial port: " + g.comPort + " (Win32 " +
            std::to_string(GetLastError()) + ")");
        return false;
    }
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(serial, &dcb))
    {
        const DWORD err = GetLastError();
        CloseHandle(serial);
        SetError("Failed to read serial settings: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
        return false;
    }
    static const int kDataBits[] = { 5, 6, 7, 8 };
    dcb.BaudRate = static_cast<DWORD>(g.baudRate);
    dcb.ByteSize = static_cast<BYTE>((g.dataBits >= 0 && g.dataBits < 4)
        ? kDataBits[g.dataBits] : 8);
    dcb.StopBits = (g.stopBits == 2) ? TWOSTOPBITS
        : (g.stopBits == 1 ? ONE5STOPBITS : ONESTOPBIT);
    dcb.Parity = (g.parity == 1) ? ODDPARITY
        : (g.parity == 2) ? EVENPARITY
        : (g.parity == 3) ? MARKPARITY
        : (g.parity == 4) ? SPACEPARITY : NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = (g.parity != 0) ? TRUE : FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    if (!SetCommState(serial, &dcb))
    {
        const DWORD err = GetLastError();
        CloseHandle(serial);
        SetError("Failed to apply serial settings: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
        return false;
    }
    // 设置 ReadIntervalTimeout 为 MAXDWORD 使串口读取立即返回不阻塞
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 0;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 1000;
    SetCommTimeouts(serial, &timeouts);
    PurgeComm(serial, PURGE_RXCLEAR | PURGE_TXCLEAR);
    g.serial = serial;
    g.connected = true;
    g.peerValid = true;
    g.peerText = g.comPort + " @ " + std::to_string(g.baudRate);
    g.heartbeatAccum = 1.0;
    RUI_LOG_INFO("MAVLink: serial %s opened @%d, sysid=%d, compid=%d",
        g.comPort.c_str(), g.baudRate, g.sysid, g.compid);
    return true;
}

// ----------------------------------------------------------------------------
// MAVLink 消息处理与链路轮询
// ----------------------------------------------------------------------------
// 解析心跳包并记录非地面站载具的 sysid 与 compid
void HandleHeartbeat(const mavlink_message_t& msg)
{
    mavlink_heartbeat_t hb{};
    mavlink_msg_heartbeat_decode(&msg, &hb);
    if (hb.type != MAV_TYPE_GCS)
    {
        g.vehicleSysid = msg.sysid;
        g.vehicleCompid = msg.compid;
    }
}

// 过滤本端回环消息、更新接收统计并分发心跳处理
void HandleMessage(const mavlink_message_t& msg)
{
    if (msg.sysid == static_cast<uint8_t>(g.sysid) &&
        msg.compid == static_cast<uint8_t>(g.compid))
        return;

    ++g.messagesReceived;
    ++g.messagesWindow;
    g.latestMessages[msg.msgid] = msg;
    if (!g.firstMessageLogged)
    {
        g.firstMessageLogged = true;
        const mavlink_message_info_t* info = mavlink_get_message_info(&msg);
        RUI_LOG_INFO("MAVLink: first message %s sys=%u comp=%u",
            info ? info->name : "UNKNOWN",
            static_cast<unsigned>(msg.sysid), static_cast<unsigned>(msg.compid));
    }

    if (msg.msgid == MAVLINK_MSG_ID_HEARTBEAT)
        HandleHeartbeat(msg);
}

// 统计接收字节与包数并逐字节送入 MAVLink 解析状态机
void ConsumeReceived(const uint8_t* data, size_t size)
{
    if (!data || size == 0)
        return;
    ++g.packetsReceived;
    ++g.packetsWindow;
    g.bytesReceived += static_cast<uint64_t>(size);
    g.lastPacketUptime = g.uptime;
    if (!g.firstPacketLogged)
    {
        g.firstPacketLogged = true;
        RUI_LOG_INFO("MAVLink: first packet from %s (%d bytes)",
            g.peerText.c_str(), static_cast<int>(size));
    }
    for (size_t j = 0; j < size; ++j)
    {
        mavlink_message_t message{};
        if (mavlink_parse_char(MAVLINK_COMM_0, data[j], &message, &g.parseStatus))
            HandleMessage(message);
    }
}

// 从当前激活的 UDP、TCP 或串口链路非阻塞排空接收缓冲区
void PollTransport()
{
    if (!g.connected)
        return;

    if (g.transport == "udp" && g.socket != INVALID_SOCKET)
    {
        // 单次轮询最多连续读取 64 次，防止突发流量阻塞主循环
        for (int i = 0; i < 64; ++i)
        {
            sockaddr_in from{};
            int fromSize = sizeof(from);
            char buffer[2048];
            const int n = recvfrom(g.socket, buffer, sizeof(buffer), 0,
                reinterpret_cast<sockaddr*>(&from), &fromSize);
            if (n == SOCKET_ERROR)
            {
                const int err = WSAGetLastError();
                // UDP 下忽略 WSAECONNRESET 与超长截断等非致命套接字错误
                if (err != WSAEWOULDBLOCK && err != WSAECONNRESET && err != WSAEMSGSIZE)
                    SetError("Receive failed, Winsock error " + std::to_string(err));
                break;
            }
            if (n <= 0)
                continue;
            if (g.autoPeer)
            {
                g.peer = from;
                g.peerValid = true;
                g.peerText = EndpointText(from);
            }
            ConsumeReceived(reinterpret_cast<const uint8_t*>(buffer), static_cast<size_t>(n));
        }
        return;
    }

    if (g.transport == "tcp" && g.socket != INVALID_SOCKET)
    {
        for (int i = 0; i < 64; ++i)
        {
            char buffer[4096];
            const int n = recv(g.socket, buffer, sizeof(buffer), 0);
            if (n == SOCKET_ERROR)
            {
                const int err = WSAGetLastError();
                if (err == WSAEWOULDBLOCK)
                    break;
                // TCP 对端断开或出现读写错误时立即断开连接并记录原因
                if (err == WSAECONNRESET || err == WSAECONNABORTED)
                    SetError("TCP peer closed connection");
                else
                    SetError("Receive failed, Winsock error " + std::to_string(err));
                Disconnect();
                break;
            }
            if (n == 0)
            {
                SetError("TCP peer closed connection");
                Disconnect();
                break;
            }
            ConsumeReceived(reinterpret_cast<const uint8_t*>(buffer), static_cast<size_t>(n));
        }
        return;
    }

    if (g.transport == "serial" && g.serial != INVALID_HANDLE_VALUE)
    {
        for (int i = 0; i < 64; ++i)
        {
            uint8_t buffer[2048];
            DWORD got = 0;
            if (!ReadFile(g.serial, buffer, sizeof(buffer), &got, nullptr))
            {
                const DWORD err = GetLastError();
                SetError("Serial read failed: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
                Disconnect();
                break;
            }
            if (got == 0)
                break;
            ConsumeReceived(buffer, static_cast<size_t>(got));
        }
    }
}

// ----------------------------------------------------------------------------
// 主循环定时轮询与心跳调度
// ----------------------------------------------------------------------------
// 更新运行时长、轮询链路收包并按 1 Hz 周期发送心跳
void Tick(void*, float dt)
{
    if (!g.initialised)
        return;
    // 将帧间隔 dt 钳制在 0 至 1 秒内以防长卡顿引发时间步长跳变
    if (dt < 0.0f)
        dt = 0.0f;
    if (dt > 1.0f)
        dt = 1.0f;
    g.uptime += dt;

    PollTransport();

    g.rateWindowTime += dt;
    // 每满 0.5 秒结算一次包速率与消息速率并清零窗口计数
    if (g.rateWindowTime >= 0.5)
    {
        g.packetsPerSecond = static_cast<double>(g.packetsWindow) / g.rateWindowTime;
        g.messagesPerSecond = static_cast<double>(g.messagesWindow) / g.rateWindowTime;
        g.packetsWindow = 0;
        g.messagesWindow = 0;
        g.rateWindowTime = 0.0;
    }

    if (!g.connected)
        return;

    g.heartbeatAccum += dt;
    // 使用 fmod 保留小数余量以维持稳定的 1 Hz 心跳发送节拍
    if (g.heartbeatAccum >= 1.0)
    {
        g.heartbeatAccum = std::fmod(g.heartbeatAccum, 1.0);
        if (g.sendHeartbeat && g.peerValid)
            SendHeartbeat();
    }
}

// ----------------------------------------------------------------------------
// ImGui 状态与配置界面绘制
// ----------------------------------------------------------------------------
// 绘制 MAVLink 方言选择、连接状态、节点参数及流量统计面板
void DrawConnection()
{
    ImGui::Text("MAVLink 2 · Dialect %s · Transport %s (configured via comm.link.transport)",
        g.customXmlPath.empty() ? "common (built-in)" : "Custom XML", TransportName());
    ImGui::Separator();

    if (g.customXmlPath.empty())
        ImGui::TextDisabled("Current dialect: built-in common");
    else
        ImGui::TextWrapped("Dialect XML: %s", g.customXmlPath.c_str());
    if (ImGui::Button("Load Dialect XML..."))
    {
        std::string path;
        if (PickDialectXml(path))
        {
            g.customXmlPath = path;
            rui::ProtocolSettingSetString("custom_xml", g.customXmlPath);
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(g.customXmlPath.empty());
    if (ImGui::Button("Clear Dialect XML"))
    {
        g.customXmlPath.clear();
        rui::ProtocolSettingSetString("custom_xml", "");
    }
    ImGui::EndDisabled();
    if (!g.customXmlPath.empty())
        ImGui::TextDisabled("Runtime currently encodes/decodes using built-in common; custom XML runtime parsing is pending.");

    if (g.connected)
    {
        if (g.transport == "udp")
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f),
                "Connected  UDP local port %d", g.boundPort);
        else
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f),
                "Connected  %s  %s", TransportName(), g.peerText.c_str());
    }
    else
        ImGui::TextColored(ImVec4(0.75f, 0.55f, 0.35f, 1.0f), "Disconnected");

    if (g.peerValid)
        ImGui::Text("Peer: %s", g.peerText.c_str());
    else if (g.connected)
        ImGui::TextDisabled("Peer: waiting for packets%s", g.autoPeer ? " (auto-learn)" : "");
    if (!g.lastError.empty())
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", g.lastError.c_str());

    bool settingsChanged = false;
    // 链路已连接时禁用传输模式与本端 ID 编辑以保证会话一致性
    ImGui::BeginDisabled(g.connected);
    if (g.transport == "udp")
    {
        if (ImGui::Checkbox("Auto-learn sender", &g.autoPeer))
            settingsChanged = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Bind the local port and wait for incoming packets, then reply automatically.\nUncheck to initiate heartbeat to the configured remote host.");
    }
    else
    {
        ImGui::TextDisabled("Auto-learn sender applies to UDP only; %s uses the comm endpoint/serial settings.",
            TransportName());
    }
    if (ImGui::InputInt("System ID", &g.sysid))
    {
        g.sysid = std::clamp(g.sysid, 1, 255);
        settingsChanged = true;
    }
    if (ImGui::InputInt("Component ID", &g.compid))
    {
        g.compid = std::clamp(g.compid, 0, 255);
        settingsChanged = true;
    }
    ImGui::EndDisabled();
    if (settingsChanged)
        PersistSettings();
    if (ImGui::Checkbox("Send GCS heartbeat periodically (1 Hz)", &g.sendHeartbeat))
        PersistSettings();

    ImGui::TextDisabled("Connect/disconnect is controlled from Robot Status / toolbar; this view shows status and protocol settings.");
    ImGui::Separator();

    ImGui::Text("Packets %llu · Bytes %llu · Messages %llu",
        static_cast<unsigned long long>(g.packetsReceived),
        static_cast<unsigned long long>(g.bytesReceived),
        static_cast<unsigned long long>(g.messagesReceived));
    ImGui::Text("Rate %.1f pkt/s · %.1f msg/s", g.packetsPerSecond, g.messagesPerSecond);
    if (g.lastPacketUptime >= 0.0)
        ImGui::Text("Last packet: %.1f s ago", g.uptime - g.lastPacketUptime);
    else
        ImGui::TextDisabled("Last packet: none");
    if (g.vehicleSysid != 0)
        ImGui::Text("Vehicle System/Component: %u/%u", g.vehicleSysid, g.vehicleCompid);
}

// 校验插件初始化状态后绘制 MAVLink 主监控与配置页
void DrawMavlinkPage()
{
    if (!g.initialised)
    {
        ImGui::TextDisabled("MAVLink plugin not initialized");
        return;
    }
    DrawConnection();
}

// 同步当前协议路径与修订号并在未连接时重载宿主配置后绘制界面
void DrawProviderEditor(void*, const char* path, uint64_t revision)
{
    if (!g.initialised)
    {
        ImGui::TextDisabled("MAVLink plugin not initialized");
        return;
    }
    const std::string pathText = path ? path : "";
    if (g.currentProtocolPath != pathText || g.currentProtocolRevision != revision)
    {
        g.currentProtocolPath = pathText;
        g.currentProtocolRevision = revision;
        if (!g.connected)
            LoadSettingsFromHost();
    }
    DrawMavlinkPage();
}

// ----------------------------------------------------------------------------
// 运行时实例生命周期
// ----------------------------------------------------------------------------
// 创建单例 RuntimeInstance 并在必要时断开旧连接后加载宿主配置
void* RuntimeCreate(void*, const char* path)
{
    if (!g.initialised || g_RuntimeInstance)
        return nullptr;
    if (g.connected)
        Disconnect();
    g_RuntimeInstance = new RuntimeInstance{ path ? path : "" };
    LoadSettingsFromHost();
    return g_RuntimeInstance;
}

// 校验实例指针并在断开连接后销毁运行时对象
void RuntimeDestroy(void*, void* instance)
{
    if (!instance || instance != g_RuntimeInstance)
        return;
    if (g.connected)
        Disconnect();
    delete g_RuntimeInstance;
    g_RuntimeInstance = nullptr;
}

// 校验实例并启动 MAVLink 连接
int RuntimeStart(void*, void* instance)
{
    if (!instance || instance != g_RuntimeInstance)
        return 0;
    return Connect() ? 1 : 0;
}

// 在实例有效且已连接时断开 MAVLink 会话
void RuntimeStop(void*, void* instance)
{
    if (instance && instance == g_RuntimeInstance && g.connected)
        Disconnect();
}

#include "generated/mavlink_dictionary.inc"

// ----------------------------------------------------------------------------
// 协议字典与消息读取接口
// ----------------------------------------------------------------------------
uint32_t RuntimeMessageCount(void*)
{
    return kMavlinkDictionaryMessageCount;
}

const RuiProtocolMessageDesc* RuntimeMessageAt(void*, uint32_t index)
{
    if (index >= kMavlinkDictionaryMessageCount)
        return nullptr;
    return &kMavlinkDictionaryMessages[index];
}

uint32_t RuntimeCommandCount(void*)
{
    return kMavlinkDictionaryCommandCount;
}

const RuiProtocolCommandDesc* RuntimeCommandAt(void*, uint32_t index)
{
    if (index >= kMavlinkDictionaryCommandCount)
        return nullptr;
    return &kMavlinkDictionaryCommands[index];
}

// 按字段名在 MAVLink 消息描述中线性查找字段信息
const mavlink_field_info_t* FindFieldInfo(const mavlink_message_info_t* info, const char* name)
{
    if (!info || !name)
        return nullptr;
    for (unsigned i = 0; i < info->num_fields; ++i)
        if (info->fields[i].name && std::strcmp(info->fields[i].name, name) == 0)
            return &info->fields[i];
    return nullptr;
}

// 按消息名查询元信息并返回最新缓存的 MAVLink 消息
const mavlink_message_t* FindLatestMessage(const char* messageName,
    const mavlink_message_info_t** outInfo = nullptr)
{
    if (!messageName)
        return nullptr;
    const mavlink_message_info_t* info = mavlink_get_message_info_by_name(messageName);
    if (outInfo)
        *outInfo = info;
    if (!info)
        return nullptr;
    const auto it = g.latestMessages.find(info->msgid);
    return it == g.latestMessages.end() ? nullptr : &it->second;
}

// 读取最新消息中的标量数值字段并统一转换为 double
int RuntimeReadMessageField(void*, void* instance, const char* messageName,
    const char* fieldName, double* out)
{
    if (!instance || instance != g_RuntimeInstance || !messageName || !fieldName || !out)
        return 0;
    const mavlink_message_info_t* info = nullptr;
    const mavlink_message_t* msg = FindLatestMessage(messageName, &info);
    if (!msg || !info)
        return 0;
    const mavlink_field_info_t* field = FindFieldInfo(info, fieldName);
    if (!field || field->array_length != 0)
        return 0;
    switch (field->type)
    {
    case MAVLINK_TYPE_CHAR:     *out = (double)_MAV_RETURN_char(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_UINT8_T:  *out = (double)_MAV_RETURN_uint8_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_INT8_T:   *out = (double)_MAV_RETURN_int8_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_UINT16_T: *out = (double)_MAV_RETURN_uint16_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_INT16_T:  *out = (double)_MAV_RETURN_int16_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_UINT32_T: *out = (double)_MAV_RETURN_uint32_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_INT32_T:  *out = (double)_MAV_RETURN_int32_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_UINT64_T: *out = (double)_MAV_RETURN_uint64_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_INT64_T:  *out = (double)_MAV_RETURN_int64_t(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_FLOAT:    *out = (double)_MAV_RETURN_float(msg, field->wire_offset); return 1;
    case MAVLINK_TYPE_DOUBLE:   *out = (double)_MAV_RETURN_double(msg, field->wire_offset); return 1;
    default: return 0;
    }
}

// 从最新消息的字符数组字段提取以 NUL 结尾的文本
int RuntimeReadMessageText(void*, void* instance, const char* messageName,
    const char* fieldName, char* out, int cap)
{
    if (!instance || instance != g_RuntimeInstance || !messageName || !fieldName ||
        !out || cap <= 0)
        return 0;
    const mavlink_message_info_t* info = nullptr;
    const mavlink_message_t* msg = FindLatestMessage(messageName, &info);
    if (!msg || !info)
        return 0;
    const mavlink_field_info_t* field = FindFieldInfo(info, fieldName);
    if (!field || field->type != MAVLINK_TYPE_CHAR || field->array_length == 0)
        return 0;
    // MAVLink 字符数组可能无 NUL 结束符，拷贝后按容量截断
    const size_t n = std::min<size_t>(field->array_length, static_cast<size_t>(cap - 1));
    std::memcpy(out, _MAV_PAYLOAD(msg) + field->wire_offset, n);
    out[n] = '\0';
    size_t length = std::strlen(out);
    if (length >= n)
        out[n] = '\0';
    return 1;
}

// ----------------------------------------------------------------------------
// 消息编码与指令发送
// ----------------------------------------------------------------------------
// 将浮点数值截断到指定整数区间，非有限值回退为零
template <typename T>
T ClampToInt(double value, double lo, double hi)
{
    if (!std::isfinite(value))
        return T(0);
    return static_cast<T>(std::clamp(value, lo, hi));
}

// 按字段线协议类型将数值钳位或转换后写入消息载荷
void PutFieldNumber(mavlink_message_t& msg, const mavlink_field_info_t& field, double value)
{
    char* payload = reinterpret_cast<char*>(&msg.payload64[0]);
    // 使用可被 double 精确表示的 64 位整数边界，避免强转溢出
    constexpr double kMinI64 = -9223372036854775808.0;
    constexpr double kMaxI64 =  9223372036854774784.0;
    constexpr double kMaxU64 = 18446744073709549568.0;
    switch (field.type)
    {
    case MAVLINK_TYPE_CHAR:     _mav_put_char(payload, field.wire_offset, ClampToInt<char>(value, (double)(std::numeric_limits<char>::min)(), (double)(std::numeric_limits<char>::max)())); break;
    case MAVLINK_TYPE_UINT8_T:  _mav_put_uint8_t(payload, field.wire_offset, ClampToInt<uint8_t>(value, 0.0, (double)(std::numeric_limits<uint8_t>::max)())); break;
    case MAVLINK_TYPE_INT8_T:   _mav_put_int8_t(payload, field.wire_offset, ClampToInt<int8_t>(value, (double)(std::numeric_limits<int8_t>::min)(), (double)(std::numeric_limits<int8_t>::max)())); break;
    case MAVLINK_TYPE_UINT16_T: _mav_put_uint16_t(payload, field.wire_offset, ClampToInt<uint16_t>(value, 0.0, (double)(std::numeric_limits<uint16_t>::max)())); break;
    case MAVLINK_TYPE_INT16_T:  _mav_put_int16_t(payload, field.wire_offset, ClampToInt<int16_t>(value, (double)(std::numeric_limits<int16_t>::min)(), (double)(std::numeric_limits<int16_t>::max)())); break;
    case MAVLINK_TYPE_UINT32_T: _mav_put_uint32_t(payload, field.wire_offset, ClampToInt<uint32_t>(value, 0.0, (double)(std::numeric_limits<uint32_t>::max)())); break;
    case MAVLINK_TYPE_INT32_T:  _mav_put_int32_t(payload, field.wire_offset, ClampToInt<int32_t>(value, (double)(std::numeric_limits<int32_t>::min)(), (double)(std::numeric_limits<int32_t>::max)())); break;
    case MAVLINK_TYPE_UINT64_T: _mav_put_uint64_t(payload, field.wire_offset, ClampToInt<uint64_t>(value, 0.0, kMaxU64)); break;
    case MAVLINK_TYPE_INT64_T:  _mav_put_int64_t(payload, field.wire_offset, ClampToInt<int64_t>(value, kMinI64, kMaxI64)); break;
    case MAVLINK_TYPE_FLOAT:    _mav_put_float(payload, field.wire_offset, static_cast<float>(value)); break;
    case MAVLINK_TYPE_DOUBLE:   _mav_put_double(payload, field.wire_offset, value); break;
    default: break;
    }
}

// 将通用协议字段值按标量或定长字符数组写入 MAVLink 载荷
bool PutFieldValue(mavlink_message_t& msg, const mavlink_field_info_t& field,
    const RuiProtocolFieldValue& value)
{
    if (field.array_length == 0)
    {
        if (value.kind == RUI_PROTOCOL_VALUE_NUMBER)
        {
            PutFieldNumber(msg, field, value.number);
            return true;
        }
        if (field.type == MAVLINK_TYPE_CHAR && value.data && value.size > 0)
        {
            PutFieldNumber(msg, field, static_cast<unsigned char>(
                static_cast<const unsigned char*>(value.data)[0]));
            return true;
        }
        return false;
    }
    if (field.type == MAVLINK_TYPE_CHAR)
    {
        if ((value.kind != RUI_PROTOCOL_VALUE_TEXT &&
             value.kind != RUI_PROTOCOL_VALUE_BYTES) || !value.data)
            return false;
        char* dest = reinterpret_cast<char*>(&msg.payload64[0]) + field.wire_offset;
        // 先清零整段定长字符缓冲区，满足 MAVLink 零填充编码约定
        std::memset(dest, 0, field.array_length);
        const size_t n = std::min<size_t>(value.size, field.array_length);
        std::memcpy(dest, value.data, n);
        return true;
    }
    return false;
}

// 组装指定 MAVLink 消息并补齐目标节点信息后序列化发送
int RuntimeSendMessage(void*, void* instance, const char* messageName,
    const RuiProtocolFieldValue* values, uint32_t count)
{
    if (!instance || instance != g_RuntimeInstance || !messageName ||
        (count > 0 && !values) || !g.connected || !g.peerValid)
        return 0;
    const mavlink_message_info_t* info = mavlink_get_message_info_by_name(messageName);
    if (!info)
        return 0;
    const mavlink_msg_entry_t* entry = mavlink_get_msg_entry(info->msgid);
    if (!entry)
        return 0;
    mavlink_message_t msg{};
    msg.msgid = info->msgid;
    std::set<std::string> provided;
    for (uint32_t i = 0; i < count; ++i)
    {
        const RuiProtocolFieldValue& value = values[i];
        if (!value.field || !*value.field)
            continue;
        const mavlink_field_info_t* field = FindFieldInfo(info, value.field);
        if (!field)
            continue;
        if (!PutFieldValue(msg, *field, value))
            return 0;
        provided.insert(value.field);
    }
    // 调用方未显式提供目标系统或组件时自动填充默认目标 ID
    auto setTarget = [&](const char* name, double target) {
        if (provided.count(name) != 0)
            return;
        const mavlink_field_info_t* field = FindFieldInfo(info, name);
        if (field && field->array_length == 0)
            PutFieldNumber(msg, *field, target);
    };
    setTarget("target_system", (double)(g.vehicleSysid ? g.vehicleSysid : 1));
    setTarget("target_component", (double)(g.vehicleCompid ? g.vehicleCompid :
        MAV_COMP_ID_AUTOPILOT1));
    // 依据消息元数据写入长度与 CRC_EXTRA 后生成线协议报文
    mavlink_finalize_message(&msg, static_cast<uint8_t>(g.sysid),
        static_cast<uint8_t>(g.compid), entry->min_msg_len, entry->max_msg_len,
        entry->crc_extra);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const uint16_t length = mavlink_msg_to_send_buffer(buffer, &msg);
    return SendBytes(buffer, length) ? 1 : 0;
}

// 按指令名在生成的指令字典中查找对应描述项
const RuiProtocolCommandDesc* FindCommandDesc(const char* name)
{
    if (!name || !*name)
        return nullptr;
    for (uint32_t i = 0; i < kMavlinkDictionaryCommandCount; ++i)
        if (std::strcmp(kMavlinkDictionaryCommands[i].name, name) == 0)
            return &kMavlinkDictionaryCommands[i];
    return nullptr;
}

// 校验指令与 param1 至 param7 参数并封装为 COMMAND_LONG 发送
int RuntimeSendCommand(void*, void* instance, const char* commandName,
    const RuiProtocolFieldValue* values, uint32_t count)
{
    if (!instance || instance != g_RuntimeInstance || !commandName ||
        (count > 0 && !values) || !g.connected || !g.peerValid)
        return 0;
    const RuiProtocolCommandDesc* command = FindCommandDesc(commandName);
    if (!command || command->id > 0xFFFFu)
        return 0;

    std::vector<RuiProtocolFieldValue> wire;
    wire.reserve(count + 1);
    RuiProtocolFieldValue commandValue{};
    commandValue.field = "command";
    commandValue.kind = RUI_PROTOCOL_VALUE_NUMBER;
    commandValue.number = static_cast<double>(command->id);
    wire.push_back(commandValue);

    for (uint32_t i = 0; i < count; ++i)
    {
        const RuiProtocolFieldValue& value = values[i];
        // 仅允许传递 param1 至 param7 数值参数，其余字段直接拒绝
        if (!value.field || std::strncmp(value.field, "param", 5) != 0)
            return 0;
        char* end = nullptr;
        const long index = std::strtol(value.field + 5, &end, 10);
        if (!end || *end != '\0' || index < 1 || index > 7 ||
            value.kind != RUI_PROTOCOL_VALUE_NUMBER)
            return 0;
        wire.push_back(value);
    }
    return RuntimeSendMessage(nullptr, instance, "COMMAND_LONG",
        wire.data(), static_cast<uint32_t>(wire.size()));
}

RuiProtocolProvider g_ProtocolProvider = {};

}

// ----------------------------------------------------------------------------
// 插件注册与生命周期入口
// ----------------------------------------------------------------------------
// 初始化插件状态、注册 MAVLink 协议提供者并挂载周期轮询
RUI_PLUGIN_SETUP("MAVLink",
    "Robot-UI",
    "MAVLink 2 GCS/telemetry over UDP/TCP/Serial",
    ROBOTUI_PLUGIN_HOST_VERSION)
{
    if (const RuiHostApi* api = rui::Host())
    {
        g = State{};
        g.initialised = true;
        g_ProtocolProvider.struct_size = sizeof(g_ProtocolProvider);
        g_ProtocolProvider.type = "mavlink";
        g_ProtocolProvider.display_name = "MAVLink";
        g_ProtocolProvider.draw_editor = &DrawProviderEditor;
        g_ProtocolProvider.user = nullptr;
        g_ProtocolProvider.schema = nullptr;
        g_ProtocolProvider.runtime_create = &RuntimeCreate;
        g_ProtocolProvider.runtime_destroy = &RuntimeDestroy;
        g_ProtocolProvider.runtime_start = &RuntimeStart;
        g_ProtocolProvider.runtime_stop = &RuntimeStop;
        g_ProtocolProvider.runtime_read_field = nullptr;
        g_ProtocolProvider.runtime_invoke_action = nullptr;
        g_ProtocolProvider.runtime_field_type = nullptr;
        g_ProtocolProvider.runtime_read_text = nullptr;
        g_ProtocolProvider.message_count = &RuntimeMessageCount;
        g_ProtocolProvider.message_at = &RuntimeMessageAt;
        g_ProtocolProvider.runtime_read_message_field = &RuntimeReadMessageField;
        g_ProtocolProvider.runtime_read_message_text = &RuntimeReadMessageText;
        g_ProtocolProvider.runtime_send_message = &RuntimeSendMessage;
        g_ProtocolProvider.command_count = &RuntimeCommandCount;
        g_ProtocolProvider.command_at = &RuntimeCommandAt;
        g_ProtocolProvider.runtime_send_command = &RuntimeSendCommand;
        if (rui::RegisterProtocolProvider(&g_ProtocolProvider) != 0)
            RUI_LOG_WARN("MAVLink: protocol provider registration failed");
        RUI_LOG_INFO("MAVLink protocol dictionary: %u messages, %u commands",
            static_cast<unsigned>(kMavlinkDictionaryMessageCount),
            static_cast<unsigned>(kMavlinkDictionaryCommandCount));
        if (api->tick_add)
            api->tick_add(&Tick, nullptr, 0.0f);
        RUI_LOG_INFO("MAVLink plugin initialized (common dialect)");
    }
    else
    {
        RUI_LOG_ERROR("MAVLink: HostApi not provided");
    }
}

// 关闭套接字、释放运行时实例并清理 Winsock 网络环境
RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    // 须先关闭套接字并销毁运行时对象，再调用 WSACleanup 释放网络库
    CloseSocket(false);
    delete g_RuntimeInstance;
    g_RuntimeInstance = nullptr;
    if (g.wsaStarted)
    {
        WSACleanup();
        g.wsaStarted = false;
    }
    g.initialised = false;
}

RUI_PLUGIN_ID_SYMBOL("com.robotui.mavlink")
RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
