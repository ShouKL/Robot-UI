// ============================================================================
// mavlink.cpp — MAVLink v2 GCS / telemetry plugin for Robot-UI
// ----------------------------------------------------------------------------
// Functional version:
//   - comm-configured UDP / TCP client / serial link (GCS side)
//   - MAVLink 2 parser built from the official common.xml dialect
//   - GCS heartbeat and link statistics
//   - MAVLink-specific settings inside the host's Protocol editor type page
//   - Protocol dictionary + message-level read/send callbacks (no field/action schema)
//   - Registers protocol type "mavlink"; settings live in the .protocol YAML
//
// The generated C headers live in plugins/mavlink/deps/mavlink_c and are produced from the
// official mavlink/mavlink repository (common.xml + standard.xml + minimal.xml).
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>

#include <imgui.h>
#include <rui_plugin.h>

// Allows mavlink_get_message_info()/message names from generated mavlink_get_info.h.
#ifndef MAVLINK_USE_MESSAGE_INFO
#define MAVLINK_USE_MESSAGE_INFO
#endif
#include <common/mavlink.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

constexpr size_t kRecentMessageLimit = 64;
constexpr double kPi = 3.14159265358979323846;

struct RecentMessage
{
    double      time = 0.0;
    uint32_t    msgid = 0;
    uint8_t     sysid = 0;
    uint8_t     compid = 0;
    uint16_t    len = 0;
    char        name[48]{};
};

struct Telemetry
{
    bool     hasHeartbeat = false;
    uint8_t  sysid = 0;
    uint8_t  compid = 0;
    uint8_t  hbType = 0;
    uint8_t  hbAutopilot = 0;
    uint8_t  hbBaseMode = 0;
    uint32_t hbCustomMode = 0;
    uint8_t  hbSystemStatus = 0;
    uint8_t  hbMavlinkVersion = 0;

    bool     hasAttitude = false;
    float    roll = 0.0f;
    float    pitch = 0.0f;
    float    yaw = 0.0f;
    float    rollspeed = 0.0f;
    float    pitchspeed = 0.0f;
    float    yawspeed = 0.0f;
    uint32_t attitudeTimeMs = 0;

    bool     hasGlobalPos = false;
    int32_t  lat = 0;
    int32_t  lon = 0;
    int32_t  alt = 0;
    int32_t  relativeAlt = 0;
    int16_t  vx = 0;
    int16_t  vy = 0;
    int16_t  vz = 0;
    uint16_t hdg = 0;

    bool     hasSysStatus = false;
    uint16_t sysLoad = 0;
    uint16_t sysVoltageMv = 0;
    int16_t  sysCurrentCa = 0;
    int8_t   sysBatteryRemaining = 0;
    uint32_t sysOnboardPresent = 0;
    uint32_t sysOnboardHealth = 0;
    uint32_t sysOnboardEnabled = 0;

    bool     hasBattery = false;
    uint8_t  batteryId = 0;
    uint8_t  batteryFunction = 0;
    uint8_t  batteryType = 0;
    int16_t  batteryTempCdeg = 0;
    int16_t  batteryCurrentCa = 0;
    int32_t  batteryCurrentConsumedMah = 0;
    int32_t  batteryEnergyConsumedHj = 0;
    int8_t   batteryRemaining = 0;
    uint16_t batteryVoltages[10]{};

    bool     hasGps = false;
    uint8_t  gpsFixType = 0;
    int32_t  gpsLat = 0;
    int32_t  gpsLon = 0;
    int32_t  gpsAlt = 0;
    uint16_t gpsVel = 0;
    uint16_t gpsCog = 0;
    uint8_t  gpsSats = 0;

    bool     hasVfrHud = false;
    float    vfrAirspeed = 0.0f;
    float    vfrGroundspeed = 0.0f;
    float    vfrAlt = 0.0f;
    float    vfrClimb = 0.0f;
    int16_t  vfrHeading = 0;
    uint16_t vfrThrottle = 0;

    bool     hasLocalPos = false;
    float    localX = 0.0f;
    float    localY = 0.0f;
    float    localZ = 0.0f;
    float    localVx = 0.0f;
    float    localVy = 0.0f;
    float    localVz = 0.0f;

    bool     hasStatustext = false;
    uint8_t  statustextSeverity = 0;
    char     statustext[52]{};
};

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
    int  dataBits = 3;   // 0=5 1=6 2=7 3=8
    int  stopBits = 0;   // 0=1 1=1.5 2=2
    int  parity = 0;     // 0=None 1=Odd 2=Even 3=Mark 4=Space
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
    uint64_t lastMessage = 0;

    Telemetry telemetry;
    std::map<uint32_t, mavlink_message_t> latestMessages;
    std::deque<RecentMessage> recent;
};

State g;

struct RuntimeInstance
{
    std::string path;
};
RuntimeInstance* g_RuntimeInstance = nullptr;

double NowSeconds()
{
    using Clock = std::chrono::steady_clock;
    static const auto start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - start).count();
}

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
    ofn.lpstrTitle = L"选择 MAVLink 方言 XML";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR |
        OFN_EXPLORER;
    if (!GetOpenFileNameW(&ofn))
        return false;

    const int bytes = WideCharToMultiByte(CP_UTF8, 0, file, -1, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0)
        return false;
    std::string path(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, file, -1, path.data(), bytes, nullptr, nullptr);
    path.resize(static_cast<size_t>(bytes - 1));
    outPath = std::move(path);
    return !outPath.empty();
}

void PersistSettings()
{
    rui::ProtocolSettingSetBool("auto_peer", g.autoPeer);
    rui::ProtocolSettingSetInt("sysid", g.sysid);
    rui::ProtocolSettingSetInt("compid", g.compid);
    rui::ProtocolSettingSetBool("send_heartbeat", g.sendHeartbeat);
}

void LoadSettingsFromHost()
{
    std::string transport;
    if (rui::ProtocolSettingGetString("comm.link.transport", transport) && !transport.empty())
    {
        std::transform(transport.begin(), transport.end(), transport.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        g.transport = transport;
    }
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
            if (err != WSAEWOULDBLOCK && err != WSAECONNRESET)
                SetError("发送失败，Winsock 错误 " + std::to_string(err));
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
                    SetError("TCP 连接已断开");
                else
                    SetError("发送失败，Winsock 错误 " + std::to_string(err));
                return false;
            }
            if (sent <= 0)
                return false;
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
                SetError("串口发送失败，Win32 错误 " + std::to_string(GetLastError()));
                return false;
            }
            cursor += written;
            left -= written;
        }
        return true;
    }
    return false;
}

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

void ResetSessionData()
{
    g.parseStatus = {};
    g.vehicleSysid = 0;
    g.vehicleCompid = 0;
    g.lastMessage = 0;
    g.telemetry = {};
    g.latestMessages.clear();
    g.recent.clear();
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

void Disconnect()
{
    CloseSocket(true);
    g.peerValid = false;
    g.peerText.clear();
}

bool Connect()
{
    ClearError();
    if (g.connected)
        return true;
    if (g.transport != "udp" && g.transport != "tcp" && g.transport != "serial")
    {
        SetError("comm.link.transport 不受支持: " + g.transport);
        return false;
    }
    if (g.sysid < 1 || g.sysid > 255 || g.compid < 0 || g.compid > 255)
    {
        SetError("System ID 必须在 1..255，Component ID 必须在 0..255");
        return false;
    }
    if (!g.wsaStarted)
    {
        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {
            SetError("WSAStartup 失败");
            return false;
        }
        g.wsaStarted = true;
    }

    g.peer = {};
    g.boundPort = 0;
    ResetSessionData();
    g.heartbeatAccum = 0.0;

    // ---- UDP：comm.link.local_port 绑定，auto_peer / comm.link.host:remote_port 决定对端 ----
    if (g.transport == "udp")
    {
        if (g.localPort < 0 || g.localPort > 65535 || g.remotePort <= 0 || g.remotePort > 65535)
        {
            SetError("UDP 本地/远端端口超出范围（0..65535）");
            return false;
        }
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET)
        {
            SetError("无法创建 UDP socket: " + std::to_string(WSAGetLastError()));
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
            SetError("绑定本地 UDP 端口 " + std::to_string(g.localPort) +
                " 失败，Winsock 错误 " + std::to_string(err));
            return false;
        }
        u_long nonBlocking = 1;
        if (ioctlsocket(s, FIONBIO, &nonBlocking) == SOCKET_ERROR)
        {
            closesocket(s);
            SetError("设置 UDP 非阻塞模式失败");
            return false;
        }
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
                SetError("无法解析远端主机或端口");
                return false;
            }
            g.peerValid = true;
            g.peerText = EndpointText(g.peer);
            g.heartbeatAccum = 1.0;
        }
        RUI_LOG_INFO("MAVLink: UDP bound on port %d, mode=%s, sysid=%d, compid=%d",
            g.boundPort, g.autoPeer ? "auto-peer" : "manual-peer", g.sysid, g.compid);
        return true;
    }

    // ---- TCP：按 comm.link.host:remote_port 主动连接（客户端）；local_port 可选 ----
    if (g.transport == "tcp")
    {
        if (g.localPort < 0 || g.localPort > 65535 || g.remotePort <= 0 || g.remotePort > 65535)
        {
            SetError("TCP 本地/远端端口超出范围（0..65535）");
            return false;
        }
        sockaddr_in destination{};
        if (!ResolveHost(g.remoteHost, g.remotePort, destination, true))
        {
            SetError("无法解析 TCP 远端主机或端口: " + std::string(g.remoteHost));
            return false;
        }
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
        {
            SetError("无法创建 TCP socket: " + std::to_string(WSAGetLastError()));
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
                SetError("TCP 绑定本地端口 " + std::to_string(g.localPort) +
                    " 失败，Winsock 错误 " + std::to_string(err));
                return false;
            }
        }
        if (connect(s, reinterpret_cast<sockaddr*>(&destination), sizeof(destination)) == SOCKET_ERROR)
        {
            const int err = WSAGetLastError();
            if (err != WSAEWOULDBLOCK && err != WSAEINPROGRESS)
            {
                closesocket(s);
                SetError("TCP 连接失败: " + std::string(g.remoteHost) + ":" +
                    std::to_string(g.remotePort) + " (WSA " + std::to_string(err) + ")");
                return false;
            }
            if (!WaitSocketConnected(s, 3000))
            {
                const int timeoutError = WSAGetLastError();
                closesocket(s);
                SetError("TCP 连接失败: " + std::string(g.remoteHost) + ":" +
                    std::to_string(g.remotePort) + " (WSA " + std::to_string(timeoutError) + ")");
                return false;
            }
        }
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

    // ---- Serial：comm.serial.com_port / baud_rate / data_bits / stop_bits / parity ----
    if (g.comPort.empty())
    {
        SetError("串口未配置: comm.serial.com_port 为空");
        return false;
    }
    std::string path = g.comPort;
    if (path.rfind("\\\\.\\", 0) != 0)
        path = "\\\\.\\" + path;
    HANDLE serial = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (serial == INVALID_HANDLE_VALUE)
    {
        SetError("串口打开失败: " + g.comPort + " (Win32 " +
            std::to_string(GetLastError()) + ")");
        return false;
    }
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(serial, &dcb))
    {
        const DWORD err = GetLastError();
        CloseHandle(serial);
        SetError("读取串口参数失败: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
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
        SetError("设置串口参数失败: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
        return false;
    }
    COMMTIMEOUTS timeouts{};
    // MAXDWORD + 0/0: ReadFile 立即返回当前已收到的字节，不阻塞 UI tick。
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

void PushRecent(const mavlink_message_t& msg)
{
    RecentMessage entry;
    entry.time = g.uptime;
    entry.msgid = msg.msgid;
    entry.sysid = msg.sysid;
    entry.compid = msg.compid;
    entry.len = msg.len;
    const mavlink_message_info_t* info = mavlink_get_message_info(&msg);
    std::snprintf(entry.name, sizeof(entry.name), "%s", info ? info->name : "UNKNOWN");
    g.recent.push_front(entry);
    while (g.recent.size() > kRecentMessageLimit)
        g.recent.pop_back();
}

void HandleHeartbeat(const mavlink_message_t& msg)
{
    mavlink_heartbeat_t hb{};
    mavlink_msg_heartbeat_decode(&msg, &hb);
    Telemetry& t = g.telemetry;
    t.hasHeartbeat = true;
    t.hbType = hb.type;
    t.hbAutopilot = hb.autopilot;
    t.hbBaseMode = hb.base_mode;
    t.hbCustomMode = hb.custom_mode;
    t.hbSystemStatus = hb.system_status;
    t.hbMavlinkVersion = hb.mavlink_version;
    t.sysid = msg.sysid;
    t.compid = msg.compid;
    if (hb.type != MAV_TYPE_GCS)
    {
        g.vehicleSysid = msg.sysid;
        g.vehicleCompid = msg.compid;
    }
}

void HandleAttitude(const mavlink_message_t& msg)
{
    mavlink_attitude_t a{};
    mavlink_msg_attitude_decode(&msg, &a);
    Telemetry& t = g.telemetry;
    t.hasAttitude = true;
    t.attitudeTimeMs = a.time_boot_ms;
    t.roll = a.roll;
    t.pitch = a.pitch;
    t.yaw = a.yaw;
    t.rollspeed = a.rollspeed;
    t.pitchspeed = a.pitchspeed;
    t.yawspeed = a.yawspeed;
    const double radToDeg = 180.0 / kPi;
}

void HandleGlobalPosition(const mavlink_message_t& msg)
{
    mavlink_global_position_int_t p{};
    mavlink_msg_global_position_int_decode(&msg, &p);
    Telemetry& t = g.telemetry;
    t.hasGlobalPos = true;
    t.lat = p.lat;
    t.lon = p.lon;
    t.alt = p.alt;
    t.relativeAlt = p.relative_alt;
    t.vx = p.vx;
    t.vy = p.vy;
    t.vz = p.vz;
    t.hdg = p.hdg;
}

void HandleSysStatus(const mavlink_message_t& msg)
{
    mavlink_sys_status_t s{};
    mavlink_msg_sys_status_decode(&msg, &s);
    Telemetry& t = g.telemetry;
    t.hasSysStatus = true;
    t.sysLoad = s.load;
    t.sysVoltageMv = s.voltage_battery;
    t.sysCurrentCa = s.current_battery;
    t.sysBatteryRemaining = s.battery_remaining;
    t.sysOnboardPresent = s.onboard_control_sensors_present;
    t.sysOnboardHealth = s.onboard_control_sensors_health;
    t.sysOnboardEnabled = s.onboard_control_sensors_enabled;
}

void HandleBatteryStatus(const mavlink_message_t& msg)
{
    mavlink_battery_status_t b{};
    mavlink_msg_battery_status_decode(&msg, &b);
    Telemetry& t = g.telemetry;
    t.hasBattery = true;
    t.batteryId = b.id;
    t.batteryFunction = b.battery_function;
    t.batteryType = b.type;
    t.batteryTempCdeg = b.temperature;
    t.batteryCurrentCa = b.current_battery;
    t.batteryCurrentConsumedMah = b.current_consumed;
    t.batteryEnergyConsumedHj = b.energy_consumed;
    t.batteryRemaining = b.battery_remaining;
    std::memcpy(t.batteryVoltages, b.voltages, sizeof(t.batteryVoltages));
}

void HandleGpsRawInt(const mavlink_message_t& msg)
{
    mavlink_gps_raw_int_t gps{};
    mavlink_msg_gps_raw_int_decode(&msg, &gps);
    Telemetry& t = g.telemetry;
    t.hasGps = true;
    t.gpsFixType = gps.fix_type;
    t.gpsLat = gps.lat;
    t.gpsLon = gps.lon;
    t.gpsAlt = gps.alt;
    t.gpsVel = gps.vel;
    t.gpsCog = gps.cog;
    t.gpsSats = gps.satellites_visible;
}

void HandleVfrHud(const mavlink_message_t& msg)
{
    mavlink_vfr_hud_t v{};
    mavlink_msg_vfr_hud_decode(&msg, &v);
    Telemetry& t = g.telemetry;
    t.hasVfrHud = true;
    t.vfrAirspeed = v.airspeed;
    t.vfrGroundspeed = v.groundspeed;
    t.vfrAlt = v.alt;
    t.vfrClimb = v.climb;
    t.vfrHeading = v.heading;
    t.vfrThrottle = v.throttle;
}

void HandleLocalPosition(const mavlink_message_t& msg)
{
    mavlink_local_position_ned_t p{};
    mavlink_msg_local_position_ned_decode(&msg, &p);
    Telemetry& t = g.telemetry;
    t.hasLocalPos = true;
    t.localX = p.x;
    t.localY = p.y;
    t.localZ = p.z;
    t.localVx = p.vx;
    t.localVy = p.vy;
    t.localVz = p.vz;
}

void HandleStatustext(const mavlink_message_t& msg)
{
    mavlink_statustext_t s{};
    mavlink_msg_statustext_decode(&msg, &s);
    Telemetry& t = g.telemetry;
    t.hasStatustext = true;
    t.statustextSeverity = s.severity;
    size_t n = 0;
    while (n < sizeof(s.text) && s.text[n] != '\0')
        ++n;
    std::memcpy(t.statustext, s.text, n);
    t.statustext[n] = '\0';
}

void HandleMessage(const mavlink_message_t& msg)
{
    // Ignore our own GCS heartbeat if the link is looped back.
    if (msg.sysid == static_cast<uint8_t>(g.sysid) &&
        msg.compid == static_cast<uint8_t>(g.compid))
        return;

    ++g.messagesReceived;
    ++g.messagesWindow;
    g.lastMessage = msg.msgid;
    g.latestMessages[msg.msgid] = msg;
    PushRecent(msg);
    if (!g.firstMessageLogged)
    {
        g.firstMessageLogged = true;
        const mavlink_message_info_t* info = mavlink_get_message_info(&msg);
        RUI_LOG_INFO("MAVLink: first message %s sys=%u comp=%u",
            info ? info->name : "UNKNOWN",
            static_cast<unsigned>(msg.sysid), static_cast<unsigned>(msg.compid));
    }

    switch (msg.msgid)
    {
        case MAVLINK_MSG_ID_HEARTBEAT:         HandleHeartbeat(msg); break;
        case MAVLINK_MSG_ID_ATTITUDE:          HandleAttitude(msg); break;
        case MAVLINK_MSG_ID_GLOBAL_POSITION_INT: HandleGlobalPosition(msg); break;
        case MAVLINK_MSG_ID_SYS_STATUS:        HandleSysStatus(msg); break;
        case MAVLINK_MSG_ID_BATTERY_STATUS:    HandleBatteryStatus(msg); break;
        case MAVLINK_MSG_ID_GPS_RAW_INT:       HandleGpsRawInt(msg); break;
        case MAVLINK_MSG_ID_VFR_HUD:           HandleVfrHud(msg); break;
        case MAVLINK_MSG_ID_LOCAL_POSITION_NED: HandleLocalPosition(msg); break;
        case MAVLINK_MSG_ID_STATUSTEXT:        HandleStatustext(msg); break;
        default: break;
    }
}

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

void PollTransport()
{
    if (!g.connected)
        return;

    if (g.transport == "udp" && g.socket != INVALID_SOCKET)
    {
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
                // WSAECONNRESET is normal for UDP on Windows after a previous
                // destination sent an ICMP port-unreachable (for example, after
                // a simulator exits). It is not a link failure.
                if (err != WSAEWOULDBLOCK && err != WSAECONNRESET && err != WSAEMSGSIZE)
                    SetError("接收失败，Winsock 错误 " + std::to_string(err));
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
                if (err == WSAECONNRESET || err == WSAECONNABORTED)
                {
                    SetError("TCP 对端已关闭连接");
                    Disconnect();
                }
                else
                    SetError("接收失败，Winsock 错误 " + std::to_string(err));
                break;
            }
            if (n == 0)
            {
                SetError("TCP 对端已关闭连接");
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
                SetError("串口接收失败: " + g.comPort + " (Win32 " + std::to_string(err) + ")");
                Disconnect();
                break;
            }
            if (got == 0)
                break;
            ConsumeReceived(buffer, static_cast<size_t>(got));
        }
    }
}

void Tick(void*, float dt)
{
    if (!g.initialised)
        return;
    if (dt < 0.0f)
        dt = 0.0f;
    if (dt > 1.0f)
        dt = 1.0f;
    g.uptime += dt;

    PollTransport();

    g.rateWindowTime += dt;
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
    if (g.heartbeatAccum >= 1.0)
    {
        g.heartbeatAccum = std::fmod(g.heartbeatAccum, 1.0);
        if (g.sendHeartbeat && g.peerValid)
            SendHeartbeat();
    }
}

void Row(const char* label, const char* value)
{
    ImGui::TextUnformatted(label);
    ImGui::SameLine(180.0f);
    ImGui::TextUnformatted(value);
}

void RowF(const char* label, const char* format, ...)
{
    char buffer[160];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    Row(label, buffer);
}

void DrawTelemetry()
{
    Telemetry& t = g.telemetry;

    if (ImGui::CollapsingHeader("心跳 HEARTBEAT"))
    {
        if (!t.hasHeartbeat)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("类型 / 自驾仪", "type=%u autopilot=%u", t.hbType, t.hbAutopilot);
            RowF("状态", "base_mode=0x%02X system_status=%u", t.hbBaseMode, t.hbSystemStatus);
            RowF("自定义模式", "custom_mode=%u", t.hbCustomMode);
            RowF("MAVLink 版本", "%u", t.hbMavlinkVersion);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("姿态 ATTITUDE"))
    {
        if (!t.hasAttitude)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("横滚 Roll", "%.2f deg   (%.3f rad/s)", t.roll * 180.0 / kPi, t.rollspeed);
            RowF("俯仰 Pitch", "%.2f deg   (%.3f rad/s)", t.pitch * 180.0 / kPi, t.pitchspeed);
            RowF("偏航 Yaw", "%.2f deg   (%.3f rad/s)", t.yaw * 180.0 / kPi, t.yawspeed);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("全局位置 GLOBAL_POSITION_INT"))
    {
        if (!t.hasGlobalPos)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("纬度 / 经度", "%.7f, %.7f deg", t.lat / 1.0e7, t.lon / 1.0e7);
            RowF("高度", "%.1f m  (相对 %.1f m)", t.alt / 1000.0, t.relativeAlt / 1000.0);
            RowF("速度 NED", "%.2f, %.2f, %.2f m/s",
                t.vx / 100.0, t.vy / 100.0, t.vz / 100.0);
            RowF("航向", "%.1f deg", t.hdg / 100.0);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("系统状态 SYS_STATUS"))
    {
        if (!t.hasSysStatus)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("负载 / 电池", "%.1f %%  /  %d %%", t.sysLoad / 10.0, t.sysBatteryRemaining);
            RowF("电压 / 电流", "%.2f V  /  %.2f A",
                t.sysVoltageMv / 1000.0, t.sysCurrentCa / 100.0);
            RowF("传感器状态", "present=0x%08X health=0x%08X enabled=0x%08X",
                t.sysOnboardPresent, t.sysOnboardHealth, t.sysOnboardEnabled);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("电池 BATTERY_STATUS"))
    {
        if (!t.hasBattery)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("ID / 剩余", "id=%u  %d %%", t.batteryId, t.batteryRemaining);
            RowF("温度 / 电流", "%.2f C  /  %.2f A",
                t.batteryTempCdeg / 100.0, t.batteryCurrentCa / 100.0);
            RowF("消耗", "%d mAh  /  %d (0.01 kJ)",
                t.batteryCurrentConsumedMah, t.batteryEnergyConsumedHj);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("GPS GPS_RAW_INT"))
    {
        if (!t.hasGps)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("定位 / 卫星", "fix=%u  sats=%u", t.gpsFixType, t.gpsSats);
            RowF("纬度 / 经度", "%.7f, %.7f deg", t.gpsLat / 1.0e7, t.gpsLon / 1.0e7);
            RowF("高度 / 速度 / 航向", "%.1f m  /  %.2f m/s  /  %.1f deg",
                t.gpsAlt / 1000.0, t.gpsVel / 100.0, t.gpsCog / 100.0);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("飞控 VFR_HUD"))
    {
        if (!t.hasVfrHud)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("空速 / 地速", "%.2f m/s  /  %.2f m/s", t.vfrAirspeed, t.vfrGroundspeed);
            RowF("高度 / 爬升", "%.1f m  /  %.2f m/s", t.vfrAlt, t.vfrClimb);
            RowF("航向 / 油门", "%.1f deg  /  %.1f %%", t.vfrHeading, t.vfrThrottle);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("本地位置 LOCAL_POSITION_NED"))
    {
        if (!t.hasLocalPos)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("位置 NED", "%.2f, %.2f, %.2f m", t.localX, t.localY, t.localZ);
            RowF("速度 NED", "%.2f, %.2f, %.2f m/s", t.localVx, t.localVy, t.localVz);
            ImGui::Unindent(8.0f);
        }
    }

    if (ImGui::CollapsingHeader("状态文本 STATUSTEXT"))
    {
        if (!t.hasStatustext)
            ImGui::TextDisabled("尚未收到");
        else
        {
            ImGui::Indent(8.0f);
            RowF("严重级别", "%u", t.statustextSeverity);
            ImGui::TextWrapped("%s", t.statustext);
            ImGui::Unindent(8.0f);
        }
    }
}

void DrawConnection()
{
    ImGui::Text("MAVLink 2 · 方言 %s · 传输 %s（由 comm.link.transport 决定）",
        g.customXmlPath.empty() ? "common（内置）" : "自定义 XML", TransportName());
    ImGui::Separator();

    if (g.customXmlPath.empty())
        ImGui::TextDisabled("当前方言: 内置 common");
    else
        ImGui::TextWrapped("方言 XML: %s", g.customXmlPath.c_str());
    if (ImGui::Button("加载方言 XML..."))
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
    if (ImGui::Button("清除方言 XML"))
    {
        g.customXmlPath.clear();
        rui::ProtocolSettingSetString("custom_xml", "");
    }
    ImGui::EndDisabled();
    if (!g.customXmlPath.empty())
        ImGui::TextDisabled("当前运行时仍以 common 方言编解码；自定义方言的运行时解析待接入。");

    if (g.connected)
    {
        if (g.transport == "udp")
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f),
                "已连接  UDP 本地端口 %d", g.boundPort);
        else
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f),
                "已连接  %s  %s", TransportName(), g.peerText.c_str());
    }
    else
        ImGui::TextColored(ImVec4(0.75f, 0.55f, 0.35f, 1.0f), "未连接");

    if (g.peerValid)
        ImGui::Text("对端: %s", g.peerText.c_str());
    else if (g.connected)
        ImGui::TextDisabled("对端: 等待数据包%s", g.autoPeer ? "（自动学习）" : "");
    if (!g.lastError.empty())
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f), "%s", g.lastError.c_str());

    bool settingsChanged = false;
    ImGui::BeginDisabled(g.connected);
    if (g.transport == "udp")
    {
        if (ImGui::Checkbox("自动学习发送方", &g.autoPeer))
            settingsChanged = true;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("勾选后绑定本地端口并等待设备发包，收到后自动回复发送方。\n需要主动发起心跳时可取消勾选并填写远端地址。");
    }
    else
    {
        ImGui::TextDisabled("自动学习发送方仅适用于 UDP；%s 使用 comm 配置的端点/串口参数。",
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
    if (ImGui::Checkbox("周期性发送 GCS 心跳 (1 Hz)", &g.sendHeartbeat))
        PersistSettings();

    ImGui::TextDisabled("连接与断开由运行状态面板 / 工具栏控制；此处只显示状态和协议设置。");
    ImGui::Separator();

    ImGui::Text("收包 %llu · 字节 %llu · 消息 %llu",
        static_cast<unsigned long long>(g.packetsReceived),
        static_cast<unsigned long long>(g.bytesReceived),
        static_cast<unsigned long long>(g.messagesReceived));
    ImGui::Text("速率 %.1f 包/s · %.1f 消息/s", g.packetsPerSecond, g.messagesPerSecond);
    if (g.lastPacketUptime >= 0.0)
        ImGui::Text("最后收包: %.1f 秒前", g.uptime - g.lastPacketUptime);
    else
        ImGui::TextDisabled("最后收包: 无");
    if (g.vehicleSysid != 0)
        ImGui::Text("车辆 System/Component: %u/%u", g.vehicleSysid, g.vehicleCompid);
}

void DrawRecentMessages()
{
    if (ImGui::CollapsingHeader("最近消息"))
    {
        if (g.recent.empty())
        {
            ImGui::TextDisabled("暂无");
            return;
        }
        const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerV |
            ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
        if (ImGui::BeginTable("##recent_messages", 5, flags))
        {
            ImGui::TableSetupColumn("时间", ImGuiTableColumnFlags_WidthFixed, 70.0f);
            ImGui::TableSetupColumn("消息", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Sys", ImGuiTableColumnFlags_WidthFixed, 40.0f);
            ImGui::TableSetupColumn("Comp", ImGuiTableColumnFlags_WidthFixed, 45.0f);
            ImGui::TableSetupColumn("长度", ImGuiTableColumnFlags_WidthFixed, 45.0f);
            ImGui::TableHeadersRow();
            for (const auto& m : g.recent)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%.2f", m.time);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(m.name);
                ImGui::TableNextColumn();
                ImGui::Text("%u", m.sysid);
                ImGui::TableNextColumn();
                ImGui::Text("%u", m.compid);
                ImGui::TableNextColumn();
                ImGui::Text("%u", m.len);
            }
            ImGui::EndTable();
        }
    }
}

void DrawMavlinkPage()
{
    if (!g.initialised)
    {
        ImGui::TextDisabled("MAVLink 插件未初始化");
        return;
    }
    DrawConnection();
}

void DrawProviderEditor(void*, const char* path, uint64_t revision)
{
    if (!g.initialised)
    {
        ImGui::TextDisabled("MAVLink 插件未初始化");
        return;
    }
    const std::string pathText = path ? path : "";
    if (g.currentProtocolPath != pathText || g.currentProtocolRevision != revision)
    {
        g.currentProtocolPath = pathText;
        g.currentProtocolRevision = revision;
        // 编辑器只负责显示和插件设置；连接生命周期由 ProtocolRuntime 的
        // runtime_start / runtime_stop 以及运行状态面板控制。未连接时刷新
        // 配置显示；已连接时不能覆盖当前生效的 transport/端点状态。
        if (!g.connected)
            LoadSettingsFromHost();
    }
    DrawMavlinkPage();
}

void* RuntimeCreate(void*, const char* path)
{
    if (!g.initialised || g_RuntimeInstance)
        return nullptr;
    if (g.connected)
        Disconnect();
    g_RuntimeInstance = new RuntimeInstance{ path ? path : "" };
    // 宿主在 create 期间把对应 .protocol 设为活动文档，这里可以继续使用
    // comm.link / mavlink 配置；默认值只写入宿主的临时 YAML 副本。
    LoadSettingsFromHost();
    return g_RuntimeInstance;
}

void RuntimeDestroy(void*, void* instance)
{
    if (!instance || instance != g_RuntimeInstance)
        return;
    if (g.connected)
        Disconnect();
    delete g_RuntimeInstance;
    g_RuntimeInstance = nullptr;
}

int RuntimeStart(void*, void* instance)
{
    if (!instance || instance != g_RuntimeInstance)
        return 0;
    return Connect() ? 1 : 0;
}

void RuntimeStop(void*, void* instance)
{
    if (instance && instance == g_RuntimeInstance && g.connected)
        Disconnect();
}

// ---------------------------------------------------------------------------
// v26：协议字典与消息/命令接口。
// 字典完全由官方 MAVLink XML 生成（generated/mavlink_dictionary.inc）；
// 插件不手写任何业务字段或动作，只按消息/命令的通用接口读写。
// ---------------------------------------------------------------------------
#include "generated/mavlink_dictionary.inc"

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

const mavlink_field_info_t* FindFieldInfo(const mavlink_message_info_t* info, const char* name)
{
    if (!info || !name)
        return nullptr;
    for (unsigned i = 0; i < info->num_fields; ++i)
        if (info->fields[i].name && std::strcmp(info->fields[i].name, name) == 0)
            return &info->fields[i];
    return nullptr;
}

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
    const size_t n = std::min<size_t>(field->array_length, static_cast<size_t>(cap - 1));
    std::memcpy(out, _MAV_PAYLOAD(msg) + field->wire_offset, n);
    out[n] = '\0';
    size_t length = std::strlen(out);
    if (length >= n)
        out[n] = '\0';
    return 1;
}

void PutFieldNumber(mavlink_message_t& msg, const mavlink_field_info_t& field, double value)
{
    char* payload = reinterpret_cast<char*>(&msg.payload64[0]);
    switch (field.type)
    {
    case MAVLINK_TYPE_CHAR:     _mav_put_char(payload, field.wire_offset, static_cast<char>(value)); break;
    case MAVLINK_TYPE_UINT8_T:  _mav_put_uint8_t(payload, field.wire_offset, static_cast<uint8_t>(value)); break;
    case MAVLINK_TYPE_INT8_T:   _mav_put_int8_t(payload, field.wire_offset, static_cast<int8_t>(value)); break;
    case MAVLINK_TYPE_UINT16_T: _mav_put_uint16_t(payload, field.wire_offset, static_cast<uint16_t>(value)); break;
    case MAVLINK_TYPE_INT16_T:  _mav_put_int16_t(payload, field.wire_offset, static_cast<int16_t>(value)); break;
    case MAVLINK_TYPE_UINT32_T: _mav_put_uint32_t(payload, field.wire_offset, static_cast<uint32_t>(value)); break;
    case MAVLINK_TYPE_INT32_T:  _mav_put_int32_t(payload, field.wire_offset, static_cast<int32_t>(value)); break;
    case MAVLINK_TYPE_UINT64_T: _mav_put_uint64_t(payload, field.wire_offset, static_cast<uint64_t>(value)); break;
    case MAVLINK_TYPE_INT64_T:  _mav_put_int64_t(payload, field.wire_offset, static_cast<int64_t>(value)); break;
    case MAVLINK_TYPE_FLOAT:    _mav_put_float(payload, field.wire_offset, static_cast<float>(value)); break;
    case MAVLINK_TYPE_DOUBLE:   _mav_put_double(payload, field.wire_offset, value); break;
    default: break;
    }
}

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
        std::memset(dest, 0, field.array_length);
        const size_t n = std::min<size_t>(value.size, field.array_length);
        std::memcpy(dest, value.data, n);
        return true;
    }
    return false;
}

int RuntimeSendMessage(void*, void* instance, const char* messageName,
    const RuiProtocolFieldValue* values, uint32_t count)
{
    if (!instance || instance != g_RuntimeInstance || !messageName ||
        !g.connected || !g.peerValid)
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
    mavlink_finalize_message(&msg, static_cast<uint8_t>(g.sysid),
        static_cast<uint8_t>(g.compid), entry->min_msg_len, entry->max_msg_len,
        entry->crc_extra);
    uint8_t buffer[MAVLINK_MAX_PACKET_LEN]{};
    const uint16_t length = mavlink_msg_to_send_buffer(buffer, &msg);
    return SendBytes(buffer, length) ? 1 : 0;
}

const RuiProtocolCommandDesc* FindCommandDesc(const char* name)
{
    if (!name || !*name)
        return nullptr;
    for (uint32_t i = 0; i < kMavlinkDictionaryCommandCount; ++i)
        if (std::strcmp(kMavlinkDictionaryCommands[i].name, name) == 0)
            return &kMavlinkDictionaryCommands[i];
    return nullptr;
}

int RuntimeSendCommand(void*, void* instance, const char* commandName,
    const RuiProtocolFieldValue* values, uint32_t count)
{
    if (!instance || instance != g_RuntimeInstance || !commandName ||
        !g.connected || !g.peerValid)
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

} // namespace

RUI_PLUGIN_SETUP("MAVLink",
    "Robot-UI",
    "MAVLink 2 GCS/telemetry over UDP",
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
        api->tick_add(&Tick, nullptr, 0.0f);
        RUI_LOG_INFO("MAVLink plugin initialized (common dialect)");
    }
    else
    {
        RUI_LOG_ERROR("MAVLink: HostApi not provided");
    }
}

RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    CloseSocket(false);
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
