// ============================================================================
// File   : tools/rov_simulator/main.cpp
// Module : Tools / Simulator
// Brief  : 集成 MuJoCo 物理仿真、协议收发与 RTSP/JPEG 视频推流的 ROV 模拟器
// Details:
//   - 定义 Config、CommandBinding、SensorBinding 与 ClPidState 管理绑定与闭环 PID
//   - 基于 mujoco、GLFW 与 ImGui 实现离屏 FBO 三维视口渲染及 PublishViewportFrame
//   - 通过 g_netThread 收发 proto::Frame，并由 GstRTSPServer 与 PushRtspJpeg 推流画面
// ============================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <commdlg.h>
#include <dwmapi.h>

#include <mujoco/mujoco.h>
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <GL/gl.h>

#define IMGUI_DEFINE_MATH_OPERATORS
#include "imgui.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/rtsp-server/rtsp-server.h>
#include "imgui_internal.h"
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"

#include "model/ProtocolModel.h"
#include "model/ProtocolStream.h"

#include <yaml-cpp/yaml.h>

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "dwmapi.lib")

#define IDI_APPICON 101

namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 配置映射与仿真参数结构
// ----------------------------------------------------------------------------
// 描述协议指令到物理执行目标的映射、缩放限幅及运行状态
struct CommandBinding
{
    std::string from;
    std::string kind;
    std::string body, actuator, joint;
    int         component = 0;
    double      scale = 1.0, offset = 0.0;
    double      clampMin = -1e9, clampMax = 1e9;
    double      tau = 0.0;
    double      applied = 0.0;
    int         id = -1;
};

// 描述物理量、传感器或常量到协议输出字段的映射与坐标变换参数
struct SensorBinding
{
    std::string to;
    std::string kind;
    std::string body, joint, sensor;
    std::string source;
    std::string transform;
    int         component = 0;
    double      scale = 1.0, offset = 0.0;
    double      constant = 0.0;
    int         id = -1;
};

// 保存仿真器网络、物理引擎、流体浮力、控制调参及双向绑定配置
struct Config
{
    std::string model;
    std::string bindHost = "127.0.0.1";
    int         port = 2200;
    int         streamPort = 8080;
    int         rtspPort = 8554;
    std::string transport = "udp";
    bool        tcpSplit = false;
    double      physicsHz = 500.0;
    double      rxHz = 100.0;
    bool        headless = false;
    int         width = 1280, height = 800;
    std::string title = "ROV Simulator";
    double      density = -1.0;
    double      viscosity = -1.0;
    double      buoyFactor = 1.0;
    double      buoyCenter[3] = { 0.0, 0.0, 0.17 };
    double      tuneLinScale = 1.0;
    double      tuneRotScale = 1.0;
    double      tuneLevelKp = 500.0;
    double      tuneLevelKd = 120.0;
    double      tuneYawDamp = 60.0;
    double      tuneTrimFx = 0.0;
    double      tuneTrimFy = 0.0;
    double      tunePropSpeed = 90.0;
    double      tuneClPosKp[3] = { 1.0, 1.0, 1.0 };
    double      tuneClPosKi[3] = { 0.0, 0.0, 0.0 };
    double      tuneClPosKd[3] = { 0.0, 0.0, 0.0 };
    double      tuneClVelKp[3] = { 800.0, 800.0, 800.0 };
    double      tuneClVelKi[3] = { 100.0, 100.0, 100.0 };
    double      tuneClVelKd[3] = { 30.0, 30.0, 30.0 };
    double      tuneClAttKp[3] = { 2.0, 2.0, 2.0 };
    double      tuneClAttKi[3] = { 0.0, 0.0, 0.0 };
    double      tuneClAttKd[3] = { 0.0, 0.0, 0.0 };
    double      tuneClRateKp[3] = { 80.0, 80.0, 80.0 };
    double      tuneClRateKi[3] = { 80.0, 80.0, 80.0 };
    double      tuneClRateKd[3] = { 2.0, 2.0, 2.0 };
    bool        velocityControl = false;
    double      maxLinearSpeed = 0.6;
    double      maxAngularSpeed = 0.8;
    double      velocityGain = 600.0;
    double      angularGain = 60.0;
    std::vector<CommandBinding> commands;
    std::vector<SensorBinding>  sensors;
};

// ----------------------------------------------------------------------------
// 全局仿真状态与并发同步变量
// ----------------------------------------------------------------------------
static Config g_cfg;
static proto::Model g_pm;
static std::vector<proto::Frame> g_txFrames, g_rxFrames;

static mjModel* g_m = nullptr;
static mjData*  g_d = nullptr;

static std::atomic<bool> g_run{ true };
static std::atomic<bool> g_paused{ false };
static std::atomic<bool> g_verbose{ false };
static std::atomic<bool> g_linkEnabled{ true };
static std::atomic<bool> g_closedLoop{ false };
static double g_clTargetWorld[3] = { 0.0, 0.0, 0.0 };
static double g_clQuatTarget[4] = { 1.0, 0.0, 0.0, 0.0 };
static double g_clTargetRpy[3] = { 0.0, 0.0, 0.0 };
static bool g_clTargetSet = false;
// 记录闭环控制单轴 PID 积分累积量与上一拍误差状态
struct ClPidState { double i = 0.0, prev = 0.0; bool hasPrev = false; };
static ClPidState g_clVelPid[3];
static ClPidState g_clRatePid[3];
static ClPidState g_clPosPid[3];
static ClPidState g_clAttPid[3];
static std::atomic<long long> g_txCount{ 0 };
static std::atomic<long long> g_rxCount{ 0 };
static std::atomic<bool> g_peerConnected{ false };
static float g_fps = 0.0f;

static bool g_simRunning = false;
static bool g_autoStart = false;
static std::thread g_netThread;

static std::mutex g_logMx;
static std::deque<std::string> g_logLines;

static SOCKET g_sock = INVALID_SOCKET;
static sockaddr_in g_peer{};
static std::mutex g_peerMx;
static bool g_hasPeer = false;

static std::mutex g_valMx;
static std::map<std::string, double> g_cmdValues;
static std::map<std::string, double> g_sensorValues;

// ----------------------------------------------------------------------------
// Win32 窗口与标题栏状态
// ----------------------------------------------------------------------------
static GLFWwindow* g_mainWin = nullptr;
static HWND g_mainHwnd = nullptr;
static WNDPROC g_oldWndProc = nullptr;
static GLuint g_iconTex = 0;
static GLuint g_gearTex = 0;
static int g_iconW = 0, g_iconH = 0;
static constexpr float kTitleBarHeight = 40.0f;
static bool g_fullscreen = false;
static RECT g_savedWindowRect{};

// ----------------------------------------------------------------------------
// HTTP MJPEG 与 RTSP 推流状态
// ----------------------------------------------------------------------------
static std::atomic<bool> g_streamRun{ false };
static std::atomic<int> g_streamClients{ 0 };
static std::mutex g_jpegMx;
static std::vector<unsigned char> g_jpegFrame;
static std::atomic<unsigned long long> g_jpegSeq{ 0 };
static SOCKET g_streamListen = INVALID_SOCKET;
static std::thread g_streamThread;

static GstRTSPServer* g_rtspServer = nullptr;
static GMainLoop* g_rtspLoop = nullptr;
static GMainContext* g_rtspContext = nullptr;
static std::thread g_rtspThread;
static std::mutex g_rtspMx;
static std::vector<GstElement*> g_rtspSources;
static std::atomic<bool> g_rtspActive{ false };
static std::atomic<int> g_rtspFrameW{ 0 };
static std::atomic<int> g_rtspFrameH{ 0 };
static std::atomic<bool> g_rtspStopping{ false };
static GstElement* g_rtspAppSrc = nullptr;
static bool g_rtspRunning = false;

static mjvCamera g_cam;
static void PublishViewportFrame(const unsigned char* rgb, int w, int h);
static void PushRtspJpeg(const std::vector<unsigned char>& jpg);
static void ToggleFullscreen();
static mjvOption g_opt;
static mjvScene  g_scn;
static mjrContext g_con;
static int g_button = -1;
static double g_lastX = 0.0, g_lastY = 0.0;

// ----------------------------------------------------------------------------
// OpenGL FBO 扩展与离屏渲染缓冲
// ----------------------------------------------------------------------------
#ifndef GL_FRAMEBUFFER
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_RENDERBUFFER 0x8D41
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_DEPTH_COMPONENT24 0x81A6
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
typedef void (APIENTRY* PFN_glGenFramebuffers)(GLsizei, GLuint*);
typedef void (APIENTRY* PFN_glDeleteFramebuffers)(GLsizei, const GLuint*);
typedef void (APIENTRY* PFN_glBindFramebuffer)(GLenum, GLuint);
typedef void (APIENTRY* PFN_glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef GLenum (APIENTRY* PFN_glCheckFramebufferStatus)(GLenum);
typedef void (APIENTRY* PFN_glGenRenderbuffers)(GLsizei, GLuint*);
typedef void (APIENTRY* PFN_glDeleteRenderbuffers)(GLsizei, const GLuint*);
typedef void (APIENTRY* PFN_glBindRenderbuffer)(GLenum, GLuint);
typedef void (APIENTRY* PFN_glRenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (APIENTRY* PFN_glFramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint);

static PFN_glGenFramebuffers p_glGenFramebuffers = nullptr;
static PFN_glDeleteFramebuffers p_glDeleteFramebuffers = nullptr;
static PFN_glBindFramebuffer p_glBindFramebuffer = nullptr;
static PFN_glFramebufferTexture2D p_glFramebufferTexture2D = nullptr;
static PFN_glCheckFramebufferStatus p_glCheckFramebufferStatus = nullptr;
static PFN_glGenRenderbuffers p_glGenRenderbuffers = nullptr;
static PFN_glDeleteRenderbuffers p_glDeleteRenderbuffers = nullptr;
static PFN_glBindRenderbuffer p_glBindRenderbuffer = nullptr;
static PFN_glRenderbufferStorage p_glRenderbufferStorage = nullptr;
static PFN_glFramebufferRenderbuffer p_glFramebufferRenderbuffer = nullptr;

static GLuint g_fbo = 0, g_fboTex = 0, g_fboDepth = 0;
static int g_fboW = 0, g_fboH = 0;
static bool g_fboReady = false;

static GLuint g_viewTex = 0;
static int g_viewW = 0, g_viewH = 0;
static std::vector<unsigned char> g_viewPix;

// ----------------------------------------------------------------------------
// ImGui 界面输入与状态缓存
// ----------------------------------------------------------------------------
static char g_uiModel[512] = {};
static char g_uiHost[64] = "127.0.0.1";
static int  g_uiPort = 2200;
static int  g_uiTransport = 0;
static float g_uiPhysHz = 500.0f;
static float g_uiRxHz = 100.0f;
static std::string g_uiConfigPath;
static std::string g_screenshotPath;
static int g_frameNo = 0;
static std::string g_uiMessage;

// ----------------------------------------------------------------------------
// 日志与基础工具函数
// ----------------------------------------------------------------------------
static std::string NowText()
{
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto t = system_clock::to_time_t(now);
    tm local{};
    localtime_s(&local, &t);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", local.tm_hour, local.tm_min, local.tm_sec);
    return buf;
}

// 格式化带时间戳的日志并同步输出至日志文件、控制台与界面队列
static void Log(const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    const std::string text = "[" + NowText() + "] " + buf;
    // 使用 g_logMx 保护静态文件流与环形日志队列的跨线程并发写入
    std::lock_guard<std::mutex> lk(g_logMx);
    static std::ofstream file("rov_simulator.log", std::ios::app);
    if (file)
    {
        file << text << "\n";
        file.flush();
    }
    if (GetConsoleWindow() != nullptr)
    {
        std::printf("%s\n", text.c_str());
        std::fflush(stdout);
    }
    g_logLines.push_back(text);
    // 限制内存日志队列最多保留 200 条以防界面缓存无限增长
    while (g_logLines.size() > 200)
        g_logLines.pop_front();
}

static double Num(const YAML::Node& n, double def)
{
    return n ? n.as<double>() : def;
}

static int Int(const YAML::Node& n, int def)
{
    return n ? n.as<int>() : def;
}

static bool Str(const YAML::Node& n, std::string& out)
{
    if (!n) return false;
    out = n.as<std::string>();
    return true;
}

// 将配置中的轴向或六维力分量名称解析为对应的整型索引
static int ComponentIndex(const YAML::Node& n, int def)
{
    if (!n) return def;
    if (n.IsScalar())
    {
        const std::string s = n.as<std::string>();
        if (s == "x" || s == "fx" || s == "w") return 0;
        if (s == "y" || s == "fy" || s == "wx") return 1;
        if (s == "z" || s == "fz" || s == "wy") return 2;
        if (s == "tx" || s == "wz") return 3;
        if (s == "ty") return 4;
        if (s == "tz") return 5;
        try { return std::stoi(s); } catch (...) { return def; }
    }
    return n.as<int>();
}

// ----------------------------------------------------------------------------
// UTF-8 编码转换与文件对话框
// ----------------------------------------------------------------------------
// 使用 Win32 API 将 UTF-16 宽字符串转换为 UTF-8 编码字符串
static std::string SimWideToUtf8(const std::wstring& ws)
{
    if (ws.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(), out.data(), n, nullptr, nullptr);
    return out;
}

// 使用 Win32 API 将 UTF-8 字符串转换为 UTF-16 宽字符串
static std::wstring SimUtf8ToWide(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

static fs::path SimPath(const std::string& utf8)
{
    return fs::path(SimUtf8ToWide(utf8));
}

static std::string SimPathUtf8(const fs::path& p)
{
    return SimWideToUtf8(p.wstring());
}

// 弹出 Windows 原生打开文件对话框并返回选中文件的 UTF-8 路径
static std::string BrowseFile(const char* filter)
{
    std::vector<wchar_t> wideFilter;
    const char* src = filter ? filter : "All Files (*.*)\0*.*\0";
    // OPENFILENAMEW 过滤器要求双空字符结尾，按段转宽字符后逐一补零
    while (*src)
    {
        const std::wstring seg = SimUtf8ToWide(src);
        wideFilter.insert(wideFilter.end(), seg.begin(), seg.end());
        wideFilter.push_back(L'\0');
        src += std::strlen(src) + 1;
    }
    wideFilter.push_back(L'\0');

    wchar_t file[4096] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = wideFilter.data();
    ofn.lpstrFile = file;
    ofn.nMaxFile = (DWORD)(sizeof(file) / sizeof(file[0]));
    // 设置 OFN_NOCHANGEDIR 防止系统对话框改变进程当前工作目录
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn)) return SimWideToUtf8(file);
    return {};
}

// ----------------------------------------------------------------------------
// YAML 配置文件加载与校验
// ----------------------------------------------------------------------------
// 从 YAML 文件解析仿真参数、流体调参及指令映射，失败时写入错误信息
static bool LoadConfig(const std::string& path, std::string& err)
{
    YAML::Node root;
    try
    {
        // 先转为宽字符路径构造 ifstream，确保包含中文的目录也能正常打开
        std::ifstream fin(fs::path(SimUtf8ToWide(path)), std::ios::binary);
        if (!fin) { err = "无法打开配置文件: " + path; return false; }
        root = YAML::Load(fin);
    }
    catch (const std::exception& e) { err = std::string("配置读取失败: ") + e.what(); return false; }

    const fs::path base = fs::path(SimUtf8ToWide(path)).parent_path();
    // 相对 model 路径基于配置文件所在目录解析并做词法路径归一化
    auto resolve = [&](const std::string& p) {
        fs::path q = fs::path(SimUtf8ToWide(p));
        if (q.is_relative()) q = base / q;
        return SimWideToUtf8(q.lexically_normal().wstring());
    };

    Str(root["model"], g_cfg.model);
    Str(root["bind_host"], g_cfg.bindHost);
    g_cfg.port = Int(root["port"], g_cfg.port);
    g_cfg.streamPort = Int(root["stream_port"], g_cfg.streamPort);
    g_cfg.rtspPort = Int(root["rtsp_port"], g_cfg.rtspPort);
    Str(root["transport"], g_cfg.transport);
    g_cfg.tcpSplit = root["tcp_split"] ? root["tcp_split"].as<bool>() : false;
    g_cfg.physicsHz = Num(root["physics_hz"], g_cfg.physicsHz);
    g_cfg.rxHz = Num(root["rx_hz"], g_cfg.rxHz);
    g_cfg.headless = root["headless"] ? root["headless"].as<bool>() : false;
    g_cfg.width = Int(root["width"], g_cfg.width);
    g_cfg.height = Int(root["height"], g_cfg.height);
    Str(root["title"], g_cfg.title);
    g_cfg.density = Num(root["density"], -1.0);
    g_cfg.viscosity = Num(root["viscosity"], -1.0);
    if (const YAML::Node b = root["buoyancy"]; b && b.IsMap())
    {
        g_cfg.buoyFactor = Num(b["factor"], g_cfg.buoyFactor);
        if (const YAML::Node c = b["center"]; c && c.IsSequence() && c.size() == 3)
            for (int i = 0; i < 3; ++i)
                g_cfg.buoyCenter[i] = c[i].as<double>();
    }
    if (const YAML::Node tn = root["tuning"]; tn && tn.IsMap())
    {
        g_cfg.tuneLinScale = Num(tn["lin_scale"], g_cfg.tuneLinScale);
        g_cfg.tuneRotScale = Num(tn["rot_scale"], g_cfg.tuneRotScale);
        g_cfg.tuneLevelKp = Num(tn["level_kp"], g_cfg.tuneLevelKp);
        g_cfg.tuneLevelKd = Num(tn["level_kd"], g_cfg.tuneLevelKd);
        g_cfg.tuneYawDamp = Num(tn["yaw_damp"], g_cfg.tuneYawDamp);
        g_cfg.tuneTrimFx = Num(tn["trim_fx"], g_cfg.tuneTrimFx);
        g_cfg.tuneTrimFy = Num(tn["trim_fy"], g_cfg.tuneTrimFy);
        g_cfg.tunePropSpeed = Num(tn["prop_speed"], g_cfg.tunePropSpeed);
        // 支持三元素数组或单标量广播两种方式配置闭环三轴 PID 增益
        const auto load3 = [&](const char* key, double (&dst)[3]) {
            const YAML::Node n = tn[key];
            if (!n) return;
            if (n.IsSequence() && n.size() == 3)
                for (int i = 0; i < 3; ++i) dst[i] = n[i].as<double>();
            else if (n.IsScalar())
            {
                const double v = n.as<double>();
                for (int i = 0; i < 3; ++i) dst[i] = v;
            }
        };
        load3("cl_pos_kp", g_cfg.tuneClPosKp);
        load3("cl_pos_ki", g_cfg.tuneClPosKi);
        load3("cl_pos_kd", g_cfg.tuneClPosKd);
        load3("cl_vel_kp", g_cfg.tuneClVelKp);
        load3("cl_vel_ki", g_cfg.tuneClVelKi);
        load3("cl_vel_kd", g_cfg.tuneClVelKd);
        load3("cl_att_kp", g_cfg.tuneClAttKp);
        load3("cl_att_ki", g_cfg.tuneClAttKi);
        load3("cl_att_kd", g_cfg.tuneClAttKd);
        load3("cl_rate_kp", g_cfg.tuneClRateKp);
        load3("cl_rate_ki", g_cfg.tuneClRateKi);
        load3("cl_rate_kd", g_cfg.tuneClRateKd);
    }
    if (root["velocity_control"])
        g_cfg.velocityControl = root["velocity_control"].as<bool>();
    g_cfg.maxLinearSpeed = Num(root["max_linear_speed"], g_cfg.maxLinearSpeed);
    g_cfg.maxAngularSpeed = Num(root["max_angular_speed"], g_cfg.maxAngularSpeed);
    g_cfg.velocityGain = Num(root["velocity_gain"], g_cfg.velocityGain);
    g_cfg.angularGain = Num(root["angular_gain"], g_cfg.angularGain);
    g_cfg.model = resolve(g_cfg.model);

    if (root["commands"])
    {
        for (const auto& c : root["commands"])
        {
            CommandBinding b;
            if (!Str(c["from"], b.from)) { err = "commands.from 缺失"; return false; }
            const YAML::Node to = c["to"];
            if (!to) { err = "commands.to 缺失"; return false; }
            Str(to["kind"], b.kind);
            Str(to["body"], b.body);
            Str(to["actuator"], b.actuator);
            Str(to["joint"], b.joint);
            b.component = ComponentIndex(to["component"], 0);
            b.scale = Num(c["scale"], 1.0);
            b.offset = Num(c["offset"], 0.0);
            b.clampMin = Num(c["clamp_min"], -1e9);
            b.clampMax = Num(c["clamp_max"], 1e9);
            b.tau = Num(c["tau"], 0.0);
            // 校验指令目标类型必须为 body_wrench、actuator 或 joint_torque
            if (b.kind != "body_wrench" && b.kind != "actuator" && b.kind != "joint_torque")
            {
                err = "未知 command kind: " + b.kind;
                return false;
            }
            g_cfg.commands.push_back(std::move(b));
        }
    }

    if (root["sensors"])
    {
        for (const auto& s : root["sensors"])
        {
            SensorBinding b;
            if (!Str(s["to"], b.to)) { err = "sensors.to 缺失"; return false; }
            const YAML::Node from = s["from"];
            if (!from) { err = "sensors.from 缺失"; return false; }
            Str(from["kind"], b.kind);
            Str(from["body"], b.body);
            Str(from["joint"], b.joint);
            Str(from["sensor"], b.sensor);
            Str(from["source"], b.source);
            Str(s["transform"], b.transform);
            b.component = ComponentIndex(from["component"], 0);
            b.scale = Num(s["scale"], 1.0);
            b.offset = Num(s["offset"], 0.0);
            b.constant = Num(from["value"], 0.0);
            if (b.kind != "body" && b.kind != "joint" && b.kind != "sensor" && b.kind != "constant")
            {
                err = "未知 sensor kind: " + b.kind;
                return false;
            }
            g_cfg.sensors.push_back(std::move(b));
        }
    }

    return true;
}

// ----------------------------------------------------------------------------
// 配置绑定解析与协议构造
// ----------------------------------------------------------------------------
// 将命令与传感器配置名称解析为 MuJoCo 对象索引并校验分量范围
static bool ResolveBindings(std::string& err)
{
    for (auto& b : g_cfg.commands)
    {
        if (b.kind == "body_wrench")
        {
            b.id = mj_name2id(g_m, mjOBJ_BODY, b.body.c_str());
            if (b.id < 0) { err = "找不到 body: " + b.body; return false; }
            if (b.component < 0 || b.component > 5) { err = "body_wrench component 越界"; return false; }
        }
        else if (b.kind == "actuator")
        {
            b.id = mj_name2id(g_m, mjOBJ_ACTUATOR, b.actuator.c_str());
            if (b.id < 0) { err = "找不到 actuator: " + b.actuator; return false; }
        }
        else if (b.kind == "joint_torque")
        {
            b.id = mj_name2id(g_m, mjOBJ_JOINT, b.joint.c_str());
            if (b.id < 0) { err = "找不到 joint: " + b.joint; return false; }
        }
    }
    for (auto& s : g_cfg.sensors)
    {
        if (s.kind == "body")
        {
            s.id = mj_name2id(g_m, mjOBJ_BODY, s.body.c_str());
            if (s.id < 0) { err = "找不到 body: " + s.body; return false; }
        }
        else if (s.kind == "joint")
        {
            s.id = mj_name2id(g_m, mjOBJ_JOINT, s.joint.c_str());
            if (s.id < 0) { err = "找不到 joint: " + s.joint; return false; }
        }
        else if (s.kind == "sensor")
        {
            s.id = mj_name2id(g_m, mjOBJ_SENSOR, s.sensor.c_str());
            if (s.id < 0) { err = "找不到 sensor: " + s.sensor; return false; }
        }
    }
    return true;
}

// 构建内置硬编码通信协议收发帧结构并校验各帧固定字节总长度
static bool BuildHardcodedProtocol(std::string& err)
{
    g_pm = proto::Model{};
    g_txFrames.clear();
    g_rxFrames.clear();

    auto fixed = [](const char* name, std::vector<int> bytes)
    {
        proto::FieldRow r;
        r.name = name;
        r.scalar = proto::ScalarType::Bytes;
        r.source = proto::FieldSource::Fixed;
        r.rawData = std::move(bytes);
        r.visible = false;
        return r;
    };
    auto runtime = [](const char* name, const char* group)
    {
        proto::FieldRow r;
        r.name = name;
        r.scalar = proto::ScalarType::F32;
        r.source = proto::FieldSource::Writable;
        r.group = group;
        return r;
    };

    auto addChecksum = [](proto::Frame& f)
    {
        proto::FieldRow r;
        r.name = "crc";
        r.scalar = proto::ScalarType::U8;
        r.source = proto::FieldSource::Computed;
        r.compute = proto::FieldCompute::Xor8;
        r.cover = proto::FieldCover::Payload;
        r.visible = false;
        f.fields.push_back(r);
    };

    proto::Frame motion;
    motion.name = "Motion";
    motion.dir = "TX";
    motion.fields.push_back(fixed("header", { 250, 175 }));
    motion.fields.push_back(fixed("cmd", {}));
    for (const char* n : { "X", "Y", "Z", "RX", "RY", "RZ" })
        motion.fields.push_back(runtime(n, "Motion"));
    motion.fields.push_back(runtime("Angle", "Servo"));
    addChecksum(motion);
    motion.fields.push_back(fixed("tail", { 251, 191 }));

    proto::Frame param;
    param.name = "Param";
    param.dir = "TX";
    param.fields.push_back(fixed("header", { 250, 175 }));
    param.fields.push_back(fixed("cmd", { 90, 165 }));
    {
        static const char* const gainBase[12] = {
            "PosKp", "PosKi", "PosKd", "VelKp", "VelKi", "VelKd",
            "AttKp", "AttKi", "AttKd", "RateKp", "RateKi", "RateKd" };
        static const char* const axes[3] = { "X", "Y", "Z" };
        for (const char* base : gainBase)
            for (const char* ax : axes)
            {
                char fname[32];
                std::snprintf(fname, sizeof(fname), "%s%s", base, ax);
                param.fields.push_back(runtime(fname, "Loop"));
            }
    }
    addChecksum(param);
    param.fields.push_back(fixed("tail", { 251, 191 }));

    proto::Frame sensor;
    sensor.name = "Sensor";
    sensor.dir = "RX";
    sensor.fields.push_back(fixed("header", { 250, 175 }));
    sensor.fields.push_back(fixed("cmd", { 3 }));
    sensor.fields.push_back(runtime("Depth", "Sensor"));
    sensor.fields.push_back(runtime("Temperature", "Sensor"));
    addChecksum(sensor);
    sensor.fields.push_back(fixed("tail", { 251, 191 }));

    proto::Frame ins;
    ins.name = "INS";
    ins.dir = "RX";
    ins.fields.push_back(fixed("header", { 250, 175 }));
    ins.fields.push_back(fixed("cmd", { 4 }));
    {
        proto::FieldRow r;
        r.name = "timestamp";
        r.scalar = proto::ScalarType::U32;
        r.source = proto::FieldSource::Writable;
        r.group = "INS";
        ins.fields.push_back(r);
    }
    for (const char* n : { "qw", "qx", "qy", "qz", "x", "y", "z",
                           "vx", "vy", "vz", "wx", "wy", "wz" })
        ins.fields.push_back(runtime(n, "INS"));
    addChecksum(ins);
    ins.fields.push_back(fixed("tail", { 251, 191 }));

    g_pm.Frames().push_back(motion);
    g_pm.Frames().push_back(param);
    g_pm.Frames().push_back(sensor);
    g_pm.Frames().push_back(ins);
    g_txFrames.push_back(param);
    g_txFrames.push_back(motion);
    g_rxFrames.push_back(sensor);
    g_rxFrames.push_back(ins);

    // 严格校验四类硬编码协议帧总长度防止收发字节布局错位
    if (proto::Model::FrameSize(motion) != 33 || proto::Model::FrameSize(param) != 151 ||
        proto::Model::FrameSize(sensor) != 14 ||
        proto::Model::FrameSize(ins) != 62)
    {
        err = "硬编码协议帧长度不符（Motion 33B / Param 151B / Sensor 14B / INS 62B）";
        return false;
    }
    return true;
}

// ----------------------------------------------------------------------------
// 模型加载与姿态数学转换
// ----------------------------------------------------------------------------
// 加载 MuJoCo XML 模型并初始化仿真状态、流体参数及 fpv 固定视角
static bool LoadModel(std::string& err)
{
    char mjErr[2000] = { 0 };
    g_m = mj_loadXML(g_cfg.model.c_str(), nullptr, mjErr, sizeof(mjErr));
    if (!g_m)
    {
        err = std::string("模型加载失败: ") + mjErr;
        return false;
    }
    if (g_cfg.density > 0.0) g_m->opt.density = g_cfg.density;
    if (g_cfg.viscosity > 0.0) g_m->opt.viscosity = g_cfg.viscosity;
    g_d = mj_makeData(g_m);
    mj_resetDataKeyframe(g_m, g_d, 0);
    g_closedLoop = false;
    g_clTargetSet = false;
    {
        const int cid = mj_name2id(g_m, mjOBJ_CAMERA, "fpv");
        if (cid >= 0)
        {
            g_cam.type = mjCAMERA_FIXED;
            g_cam.fixedcamid = cid;
        }
    }
    return true;
}

static double Clamp(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

// 将 wxyz 四元数转换为角度制 RPY 欧拉角并对俯仰项做反正弦限幅
static void QuatToRpyDeg(const double q[4], double rpy[3])
{
    rpy[0] = std::atan2(2.0 * (q[0] * q[1] + q[2] * q[3]), 1.0 - 2.0 * (q[1] * q[1] + q[2] * q[2])) * 57.295779513;
    rpy[1] = std::asin(std::max(-1.0, std::min(1.0, 2.0 * (q[0] * q[2] - q[3] * q[1])))) * 57.295779513;
    rpy[2] = std::atan2(2.0 * (q[0] * q[3] + q[1] * q[2]), 1.0 - 2.0 * (q[2] * q[2] + q[3] * q[3])) * 57.295779513;
}

// 由角度制 RPY 欧拉角按半角三角函数合成为 wxyz 四元数
static void QuatFromRpyDeg(double q[4], const double rpy[3])
{
    const double r = rpy[0] * 0.017453292519943295 * 0.5;
    const double p = rpy[1] * 0.017453292519943295 * 0.5;
    const double y = rpy[2] * 0.017453292519943295 * 0.5;
    const double cr = std::cos(r), sr = std::sin(r);
    const double cp = std::cos(p), sp = std::sin(p);
    const double cy = std::cos(y), sy = std::sin(y);
    q[0] = cr * cp * cy + sr * sp * sy;
    q[1] = sr * cp * cy - cr * sp * sy;
    q[2] = cr * sp * cy + sr * cp * sy;
    q[3] = cr * cp * sy - sr * sp * cy;
}

// ----------------------------------------------------------------------------
// 闭环目标重置与指令施加
// ----------------------------------------------------------------------------
// 采样 robot 刚体当前位姿为闭环目标并清零四组串级 PID 状态
static void ResetClosedLoopTarget()
{
    if (!g_m || !g_d) return;
    const int root = mj_name2id(g_m, mjOBJ_BODY, "robot");
    if (root < 0) return;
    for (int k = 0; k < 3; ++k)
    {
        g_clTargetWorld[k] = g_d->xpos[3 * root + k];
        g_clVelPid[k] = ClPidState();
        g_clRatePid[k] = ClPidState();
        g_clPosPid[k] = ClPidState();
        g_clAttPid[k] = ClPidState();
    }
    for (int k = 0; k < 4; ++k) g_clQuatTarget[k] = g_d->xquat[4 * root + k];
    QuatToRpyDeg(g_clQuatTarget, g_clTargetRpy);
    g_clTargetSet = true;
}

// 同步控制指令与 PID 参数并按当前控制模式向仿真施加广义力
static void ApplyCommands(double dt)
{
    std::map<std::string, double> values;
    // 在锁作用域内拷贝指令映射表快照以便后续无锁读取各通道值
    {
        std::lock_guard<std::mutex> lk(g_valMx);
        values = g_cmdValues;
    }
    // 从 Param 指令同步闭环 PID 增益并按正值与上限数组过滤无效配置
    {
        static const char* const gainBase[12] = {
            "PosKp", "PosKi", "PosKd", "VelKp", "VelKi", "VelKd",
            "AttKp", "AttKi", "AttKd", "RateKp", "RateKi", "RateKd" };
        static const char* const axes[3] = { "X", "Y", "Z" };
        double* const dst[12] = {
            g_cfg.tuneClPosKp, g_cfg.tuneClPosKi, g_cfg.tuneClPosKd,
            g_cfg.tuneClVelKp, g_cfg.tuneClVelKi, g_cfg.tuneClVelKd,
            g_cfg.tuneClAttKp, g_cfg.tuneClAttKi, g_cfg.tuneClAttKd,
            g_cfg.tuneClRateKp, g_cfg.tuneClRateKi, g_cfg.tuneClRateKd };
        const double hi[12] = { 10, 100, 100, 5000, 1000, 1000, 20, 100, 100, 1000, 500, 200 };
        char key[48];
        for (int g = 0; g < 12; ++g)
            for (int a = 0; a < 3; ++a)
            {
                std::snprintf(key, sizeof(key), "Param.%s%s", gainBase[g], axes[a]);
                const auto it = values.find(key);
                if (it != values.end() && it->second > 0.0 && it->second <= hi[g])
                    dst[g][a] = it->second;
            }
    }
    mju_zero(g_d->qfrc_applied, (int)g_m->nv);

    struct Wrench { double f[3] = { 0, 0, 0 }; double t[3] = { 0, 0, 0 }; };
    std::map<int, Wrench> wrenches;

    double vb[3] = { 0, 0, 0 }, wb[3] = { 0, 0, 0 };
    // 开启速度控制时将 robot 世界速度经旋转矩阵转置投影到体坐标系
    if (g_cfg.velocityControl)
    {
        const int root = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (root >= 0)
        {
            double vel[6] = { 0, 0, 0, 0, 0, 0 };
            mj_objectVelocity(g_m, g_d, mjOBJ_BODY, root, vel, 0);
            const double* R = g_d->xmat + 9 * root;
            for (int i = 0; i < 3; ++i)
            {
                vb[i] = R[0 * 3 + i] * vel[3] + R[1 * 3 + i] * vel[4] + R[2 * 3 + i] * vel[5];
                wb[i] = R[0 * 3 + i] * vel[0] + R[1 * 3 + i] * vel[1] + R[2 * 3 + i] * vel[2];
            }
        }
    }

    for (auto& b : g_cfg.commands)
    {
        const auto it = values.find(b.from);
        const double raw = (it == values.end()) ? 0.0 : it->second;
        // 闭环控制激活时跳过 Motion 帧下发的开环刚体六维力矩指令
        if (g_closedLoop.load() && b.kind == "body_wrench" && b.from.rfind("Motion.", 0) == 0 &&
            b.component >= 0 && b.component < 6)
            continue;
        double cmdScale = b.scale;
        if (b.kind == "body_wrench" && b.from.rfind("Motion.", 0) == 0)
            cmdScale *= (b.component >= 0 && b.component < 3) ? g_cfg.tuneLinScale : g_cfg.tuneRotScale;
        double target = Clamp(raw * cmdScale + b.offset, b.clampMin, b.clampMax);
        if (g_cfg.velocityControl && b.kind == "body_wrench" &&
            b.from.rfind("Motion.", 0) == 0 && b.component >= 0 && b.component < 6)
        {
            const double cmd = Clamp(raw, -1.0, 1.0);
            if (b.component < 3)
                target = g_cfg.velocityGain * (cmd * g_cfg.maxLinearSpeed - vb[b.component]);
            else
                target = g_cfg.angularGain * (cmd * g_cfg.maxAngularSpeed - wb[b.component - 3]);
            target = Clamp(target, b.clampMin, b.clampMax);
        }
        // 配置了时间常数 tau 时对目标控制量执行一阶指数平滑滤波
        if (b.tau > 0.0 && dt > 0.0)
            b.applied += (target - b.applied) * std::min(1.0, dt / b.tau);
        else
            b.applied = target;

        if (b.kind == "body_wrench")
        {
            if (b.id >= 0 && b.id < g_m->nbody && b.component >= 0 && b.component < 6)
            {
                Wrench& w = wrenches[b.id];
                if (b.component < 3)
                    w.f[b.component] += b.applied;
                else
                    w.t[b.component - 3] += b.applied;
            }
        }
        else if (b.kind == "actuator")
        {
            if (b.id >= 0 && b.id < g_m->nu)
                g_d->ctrl[b.id] = b.applied;
        }
        else if (b.kind == "joint_torque")
        {
            if (b.id >= 0 && b.id < g_m->njnt)
                g_d->qfrc_applied[g_m->jnt_dofadr[b.id]] += b.applied;
        }
    }

    // 叠加纵横向推力对偏航的配平补偿后绕子树质心向世界系施加力矩
    for (auto& kv : wrenches)
    {
        const int id = kv.first;
        Wrench& w = kv.second;
        w.t[2] += g_cfg.tuneTrimFx * w.f[0] + g_cfg.tuneTrimFy * w.f[1];
        (void)dt;
        const double* q = g_d->xquat + 4 * id;
        double fw[3] = { 0, 0, 0 }, tw[3] = { 0, 0, 0 };
        mju_rotVecQuat(fw, w.f, q);
        mju_rotVecQuat(tw, w.t, q);
        double comW[3] = { 0, 0, 0 };
        double mtot = 0;
        for (int b = 1; b < g_m->nbody; ++b)
        {
            bool inSubtree = false;
            for (int p = b; p > 0; p = g_m->body_parentid[p])
                if (p == id) { inSubtree = true; break; }
            if (!inSubtree) continue;
            const double bm = g_m->body_mass[b];
            if (bm <= 0) continue;
            mtot += bm;
            for (int k = 0; k < 3; ++k) comW[k] += bm * g_d->xipos[3 * b + k];
        }
        if (mtot > 0)
            for (int k = 0; k < 3; ++k) comW[k] /= mtot;
        else
            for (int k = 0; k < 3; ++k) comW[k] = g_d->xipos[3 * id + k];
        mj_applyFT(g_m, g_d, fw, tw, comW, id, g_d->qfrc_applied);
    }

    // 闭环模式下按摇杆期望速度积分更新世界位置与四元数姿态目标
    if (g_closedLoop.load())
    {
        const int root = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (root >= 0)
        {
            constexpr double JOG = 5.0;
            {
                const auto cmd = [&](const char* key) {
                    const auto it = values.find(key);
                    return it == values.end() ? 0.0 : Clamp(it->second, -1.0, 1.0);
                };
                const double* R0 = g_d->xmat + 9 * root;
                const double vmax = std::max(0.05, g_cfg.maxLinearSpeed * JOG);
                // 按体轴系约定映射 Motion 摇杆轴向并以 JOG 倍率放大目标速度
                const double vb[3] = {
                    cmd("Motion.Y") * vmax,
                    -cmd("Motion.X") * vmax,
                    -cmd("Motion.Z") * vmax };
                for (int k = 0; k < 3; ++k)
                {
                    const double vw = R0[k * 3 + 0] * vb[0] + R0[k * 3 + 1] * vb[1] + R0[k * 3 + 2] * vb[2];
                    g_clTargetWorld[k] += vw * dt;
                }
                const double wmax = std::max(0.05, g_cfg.maxAngularSpeed * JOG);
                const double wb[3] = {
                    cmd("Motion.RY") * wmax,
                    cmd("Motion.RX") * wmax,
                    -cmd("Motion.RZ") * wmax };
                const double wn = std::sqrt(wb[0] * wb[0] + wb[1] * wb[1] + wb[2] * wb[2]);
                if (wn > 1e-9)
                {
                    const double axis[3] = { wb[0] / wn, wb[1] / wn, wb[2] / wn };
                    double dq[4] = { 1, 0, 0, 0 };
                    mju_axisAngle2Quat(dq, axis, wn * dt);
                    double qn[4];
                    mju_mulQuat(qn, g_clQuatTarget, dq);
                    for (int k = 0; k < 4; ++k) g_clQuatTarget[k] = qn[k];
                    QuatToRpyDeg(g_clQuatTarget, g_clTargetRpy);
                }
            }
            const double p[3] = {
                g_d->xpos[3 * root], g_d->xpos[3 * root + 1], g_d->xpos[3 * root + 2] };
            double vel[6] = { 0 };
            mj_objectVelocity(g_m, g_d, mjOBJ_BODY, root, vel, 0);
            const double vmax = std::max(0.05, g_cfg.maxLinearSpeed * JOG);
            double fw[3] = { 0, 0, 0 };
            // 三轴串级位置与速度 PID 计算世界系期望推力并限制积分与输出幅值
            for (int k = 0; k < 3; ++k)
            {
                const double ep = g_clTargetWorld[k] - p[k];
                ClPidState& sp = g_clPosPid[k];
                sp.i = Clamp(sp.i + ep * dt, -2.0, 2.0);
                double dp = 0.0;
                if (dt > 1e-9)
                {
                    if (sp.hasPrev) dp = (ep - sp.prev) / dt;
                    sp.prev = ep;
                    sp.hasPrev = true;
                }
                const double vdes = Clamp(g_cfg.tuneClPosKp[k] * ep + g_cfg.tuneClPosKi[k] * sp.i +
                                          g_cfg.tuneClPosKd[k] * dp, -vmax, vmax);
                const double ev = vdes - vel[3 + k];
                ClPidState& s = g_clVelPid[k];
                s.i = Clamp(s.i + ev * dt, -2.0, 2.0);
                double d = 0.0;
                if (dt > 1e-9)
                {
                    if (s.hasPrev) d = (ev - s.prev) / dt;
                    s.prev = ev;
                    s.hasPrev = true;
                }
                fw[k] = Clamp(g_cfg.tuneClVelKp[k] * ev + g_cfg.tuneClVelKi[k] * s.i +
                              g_cfg.tuneClVelKd[k] * d, -1200.0, 1200.0);
            }
            double comW[3] = { 0, 0, 0 };
            double mtot = 0;
            // 累加 robot 子树内有效质量刚体的质心以确定闭环推力等效作用点
            for (int b = 1; b < g_m->nbody; ++b)
            {
                bool inSubtree = false;
                for (int p2 = b; p2 > 0; p2 = g_m->body_parentid[p2])
                    if (p2 == root) { inSubtree = true; break; }
                if (!inSubtree) continue;
                const double bm = g_m->body_mass[b];
                if (bm <= 0) continue;
                mtot += bm;
                for (int k = 0; k < 3; ++k) comW[k] += bm * g_d->xipos[3 * b + k];
            }
            if (mtot > 0)
                for (int k = 0; k < 3; ++k) comW[k] /= mtot;
            else
                for (int k = 0; k < 3; ++k) comW[k] = p[k];

            // 姿态双环 PID 控制：外环由四元数误差求目标角速度，内环输出本体系力矩
            double tw[3] = { 0, 0, 0 };
            {
                const double* qc = g_d->xquat + 4 * root;
                const double qinv[4] = { qc[0], -qc[1], -qc[2], -qc[3] };
                double qerr[4];
                mju_mulQuat(qerr, qinv, g_clQuatTarget);
                // 强制四元数误差实部非负，取最短旋转路径避免大角度翻转
                if (qerr[0] < 0)
                    for (int k = 0; k < 4; ++k) qerr[k] = -qerr[k];
                const double w = Clamp(qerr[0], -1.0, 1.0);
                const double ang = 2.0 * std::acos(w);
                const double sn = std::sqrt(std::max(0.0, 1.0 - w * w));
                double errBody[3] = { 0, 0, 0 };
                if (sn > 1e-9)
                    for (int k = 0; k < 3; ++k) errBody[k] = qerr[k + 1] / sn * ang;
                // 用旋转矩阵转置将世界系角速度投影至本体系，匹配内环误差坐标系
                const double* R = g_d->xmat + 9 * root;
                double wb[3] = { 0, 0, 0 };
                for (int i = 0; i < 3; ++i)
                    wb[i] = R[0 * 3 + i] * vel[0] + R[1 * 3 + i] * vel[1] + R[2 * 3 + i] * vel[2];
                const double wmax = std::max(0.05, g_cfg.maxAngularSpeed * JOG);
                for (int k = 0; k < 3; ++k)
                {
                    ClPidState& sa = g_clAttPid[k];
                    sa.i = Clamp(sa.i + errBody[k] * dt, -2.0, 2.0);
                    double da = 0.0;
                    if (dt > 1e-9)
                    {
                        if (sa.hasPrev) da = (errBody[k] - sa.prev) / dt;
                        sa.prev = errBody[k];
                        sa.hasPrev = true;
                    }
                    const double wdes = Clamp(g_cfg.tuneClAttKp[k] * errBody[k] + g_cfg.tuneClAttKi[k] * sa.i +
                                              g_cfg.tuneClAttKd[k] * da, -wmax, wmax);
                    const double ew = wdes - wb[k];
                    ClPidState& s = g_clRatePid[k];
                    s.i = Clamp(s.i + ew * dt, -2.0, 2.0);
                    double d = 0.0;
                    if (dt > 1e-9)
                    {
                        if (s.hasPrev) d = (ew - s.prev) / dt;
                        s.prev = ew;
                        s.hasPrev = true;
                    }
                    tw[k] = Clamp(g_cfg.tuneClRateKp[k] * ew + g_cfg.tuneClRateKi[k] * s.i +
                                  g_cfg.tuneClRateKd[k] * d, -300.0, 300.0);
                }
            }
            double twW[3];
            mju_rotVecQuat(twW, tw, g_d->xquat + 4 * root);
            mj_applyFT(g_m, g_d, fw, twW, comW, root, g_d->qfrc_applied);
        }
    }

    // 统计 robot 子树总质量并按浮力系数施加竖直向上浮力于世界系浮心
    if (g_cfg.buoyFactor > 0.0)
    {
        const int rootBody = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (rootBody >= 0)
        {
            const double g = std::max(0.0, -g_m->opt.gravity[2]);
            double robotMass = 0.0;
            for (int b = 1; b < g_m->nbody; ++b)
            {
                bool inRobot = false;
                for (int p = b; p > 0; p = g_m->body_parentid[p])
                    if (p == rootBody) { inRobot = true; break; }
                if (inRobot) robotMass += g_m->body_mass[b];
            }
            const double B = robotMass * g * g_cfg.buoyFactor;
            double cbLocal[3] = { g_cfg.buoyCenter[0], g_cfg.buoyCenter[1], g_cfg.buoyCenter[2] };
            double cbWorld[3] = { 0, 0, 0 };
            mju_rotVecQuat(cbWorld, cbLocal, g_d->xquat + 4 * rootBody);
            for (int k = 0; k < 3; ++k)
                cbWorld[k] += g_d->xpos[3 * rootBody + k];
            const double F[3] = { 0.0, 0.0, B };
            const double T[3] = { 0.0, 0.0, 0.0 };
            mj_applyFT(g_m, g_d, F, T, cbWorld, rootBody, g_d->qfrc_applied);

            const auto val = [&](const char* k) {
                const auto it = values.find(k);
                return it == values.end() ? 0.0 : it->second;
            };
            // 开环且无俯仰横滚指令时，围绕全机总质心施加自稳扶正力矩与偏航阻尼
            if (!g_closedLoop.load() &&
                std::fabs(val("Motion.RX")) < 0.05 && std::fabs(val("Motion.RY")) < 0.05)
            {
                const double* R = g_d->xmat + 9 * rootBody;
                const double up[3] = { R[2], R[5], R[8] };
                double vel[6] = { 0 };
                mj_objectVelocity(g_m, g_d, mjOBJ_BODY, rootBody, vel, 0);
                const double kp = g_cfg.tuneLevelKp, kd = g_cfg.tuneLevelKd;
                double comW[3] = { 0, 0, 0 };
                double mtot = 0;
                for (int b = 1; b < g_m->nbody; ++b)
                {
                    const double bm = g_m->body_mass[b];
                    if (bm <= 0) continue;
                    mtot += bm;
                    for (int k = 0; k < 3; ++k) comW[k] += bm * g_d->xipos[3 * b + k];
                }
                if (mtot > 0)
                    for (int k = 0; k < 3; ++k) comW[k] /= mtot;
                const double yawT = -g_cfg.tuneYawDamp * vel[2];
                const double T2[3] = {
                    kp * up[1] - kd * vel[0],
                    kp * (-up[0]) - kd * vel[1],
                    yawT };
                mj_applyFT(g_m, g_d, nullptr, T2, comW, rootBody, g_d->qfrc_applied);
            }
        }
    }

    // 机器人移动时对半径 1.5m 内非自身刚体施加按距离平方衰减的流场拖曳力
    {
        const int rb = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (rb >= 0)
        {
            double rvel[6] = { 0 };
            mj_objectVelocity(g_m, g_d, mjOBJ_BODY, rb, rvel, 0);
            const double vx = rvel[3], vy = rvel[4], vz = rvel[5];
            const double sp2 = vx * vx + vy * vy + vz * vz;
            if (sp2 > 0.0004)
            {
                const double R = 1.5;
                for (int b = 1; b < g_m->nbody; ++b)
                {
                    if (b == rb) continue;
                    bool inRobot = false;
                    for (int p = b; p > 0; p = g_m->body_parentid[p])
                        if (p == rb) { inRobot = true; break; }
                    if (inRobot) continue;
                    const double bm = g_m->body_mass[b];
                    if (bm <= 0.0) continue;
                    const double* p = g_d->xipos + 3 * b;
                    double dx = p[0] - g_d->xpos[3 * rb];
                    double dy = p[1] - g_d->xpos[3 * rb + 1];
                    double dz = p[2] - g_d->xpos[3 * rb + 2];
                    const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (d >= R) continue;
                    double w = 1.0 - d / R;
                    w = w * w;
                    double ov[6] = { 0 };
                    mj_objectVelocity(g_m, g_d, mjOBJ_BODY, b, ov, 0);
                    const double F[3] = {
                        5.0 * bm * (vx * w - ov[3]),
                        5.0 * bm * (vy * w - ov[4]),
                        5.0 * bm * (vz * w - ov[5]) };
                    mj_applyFT(g_m, g_d, F, nullptr, p, b, g_d->qfrc_applied);
                }
            }
        }
    }

    // 按平动与偏航指令估算侧推及垂推转速，直接写入对应推进器关节速度
    {
        const auto val = [&](const char* k) {
            const auto it = values.find(k);
            return it == values.end() ? 0.0 : it->second;
        };
        const double x = val("Motion.X"), y = val("Motion.Y"), z = val("Motion.Z"), rz = val("Motion.RZ");
        const double sideMag = std::sqrt(x * x + y * y) + 0.4 * std::fabs(rz);
        const double sideSign = (x + y + rz) >= 0.0 ? 1.0 : -1.0;
        const double wSide = g_cfg.tunePropSpeed * sideMag * sideSign;
        const double wVert = g_cfg.tunePropSpeed * z;
        const auto spin = [&](const char* joint, double target) {
            const int j = mj_name2id(g_m, mjOBJ_JOINT, joint);
            if (j < 0) return;
            const int dof = g_m->jnt_dofadr[j];
            g_d->qvel[dof] = target;
        };
        spin("cetuiyoushang_joint", wSide);
        spin("cetuiyouxia_joint", wSide);
        spin("cetuizuoshang_joint", -wSide);
        spin("cetuizuoxia_joint", -wSide);
        spin("chuituiyou_joint", wVert);
        spin("chuituizuo_joint", -wVert);
    }
}

// ----------------------------------------------------------------------------
// 传感器采集与仿真步进
// ----------------------------------------------------------------------------
// 将四元数转换为指定轴的欧拉角弧度值，支持滚转、俯仰与偏航
static double QuatToEuler(const mjtNum* q, const std::string& which)
{
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    const double roll = std::atan2(2.0 * (w * x + y * z), 1.0 - 2.0 * (x * x + y * y));
    const double pitch = std::asin(std::max(-1.0, std::min(1.0, 2.0 * (w * y - z * x))));
    const double yaw = std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z));
    if (which == "euler_roll") return roll;
    if (which == "euler_pitch") return pitch;
    if (which == "euler_yaw") return yaw;
    return 0.0;
}

// 遍历配置采集刚体、关节与内置传感器数据并经缩放偏移更新缓存
static void UpdateSensors()
{
    std::map<std::string, double> out;
    for (const auto& s : g_cfg.sensors)
    {
        double v = 0.0;
        if (s.kind == "constant")
        {
            v = s.constant;
        }
        else if (s.kind == "body")
        {
            const int id = s.id;
            if (id >= 0 && id < g_m->nbody)
            {
                if (s.source == "position")
                    v = g_d->xpos[3 * id + std::min(2, std::max(0, s.component))];
                else if (s.source == "quaternion")
                {
                    if (!s.transform.empty())
                        v = QuatToEuler(g_d->xquat + 4 * id, s.transform);
                    else
                        v = g_d->xquat[4 * id + std::min(3, std::max(0, s.component))];
                }
                else if (s.source == "linear_velocity" || s.source == "angular_velocity")
                {
                    mjtNum res[6] = { 0 };
                    mj_objectVelocity(g_m, g_d, mjOBJ_BODY, id, res, 0);
                    const int c = std::min(2, std::max(0, s.component));
                    v = (s.source == "linear_velocity") ? res[3 + c] : res[c];
                }
            }
        }
        else if (s.kind == "joint")
        {
            const int id = s.id;
            if (id >= 0 && id < g_m->njnt)
            {
                if (s.source == "joint_velocity")
                    v = g_d->qvel[g_m->jnt_dofadr[id]];
                else
                    v = g_d->qpos[g_m->jnt_qposadr[id]];
            }
        }
        else if (s.kind == "sensor")
        {
            const int id = s.id;
            if (id >= 0 && id < g_m->nsensor)
                v = g_d->sensordata[g_m->sensor_adr[id] + std::min((int)g_m->sensor_dim[id] - 1,
                    std::max(0, s.component))];
        }
        out[s.to] = v * s.scale + s.offset;
    }

    // 额外导出 robot 刚体的 INS 时间戳、位姿四元数及线角速度字段
    {
        const int rb = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (rb >= 0)
        {
            out["INS.timestamp"] = g_d->time * 1000.0;
            const double* q = g_d->xquat + 4 * rb;
            for (int i = 0; i < 4; ++i) out[i == 0 ? "INS.qw" : (i == 1 ? "INS.qx" : (i == 2 ? "INS.qy" : "INS.qz"))] = q[i];
            for (int i = 0; i < 3; ++i) out[i == 0 ? "INS.x" : (i == 1 ? "INS.y" : "INS.z")] = g_d->xpos[3 * rb + i];
            double vel[6] = { 0 };
            mj_objectVelocity(g_m, g_d, mjOBJ_BODY, rb, vel, 0);
            for (int i = 0; i < 3; ++i)
            {
                out[i == 0 ? "INS.vx" : (i == 1 ? "INS.vy" : "INS.vz")] = vel[3 + i];
                out[i == 0 ? "INS.wx" : (i == 1 ? "INS.wy" : "INS.wz")] = vel[i];
            }
        }
    }

    // 加锁并用 swap 交换更新全局传感器表，避免在采样过程中长期持锁
    std::lock_guard<std::mutex> lk(g_valMx);
    g_sensorValues.swap(out);
}

// 施加本步控制外力、推进一帧 MuJoCo 仿真并刷新传感器输出
static void StepOnce()
{
    ApplyCommands(g_m->opt.timestep);
    mj_step(g_m, g_d);
    UpdateSensors();
}

// ----------------------------------------------------------------------------
// 网络通信与协议收发
// ----------------------------------------------------------------------------
// 初始化 Winsock 并创建绑定本地回环端口的非阻塞 TCP 或 UDP 套接字
static bool OpenSocket(std::string& err)
{
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { err = "WSAStartup 失败"; return false; }
    const bool tcp = (g_cfg.transport == "tcp");
    g_sock = socket(AF_INET, tcp ? SOCK_STREAM : SOCK_DGRAM, tcp ? IPPROTO_TCP : IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET) { err = "socket 创建失败"; return false; }
    BOOL reuse = TRUE;
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));
    u_long nb = 1;
    ioctlsocket(g_sock, FIONBIO, &nb);

    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons((u_short)g_cfg.port);
    local.sin_addr.s_addr = inet_addr("127.0.0.1");
    if (bind(g_sock, (sockaddr*)&local, sizeof(local)) == SOCKET_ERROR)
    {
        err = (tcp ? "TCP" : "UDP") + std::string(" 端口监听失败（可能被占用）: ") + std::to_string(g_cfg.port);
        return false;
    }
    if (tcp && listen(g_sock, 1) == SOCKET_ERROR)
    {
        err = "TCP listen 失败";
        return false;
    }
    return true;
}

// 针对非阻塞 TCP 套接字在 200ms 超时内循环发完缓冲区全部字节
static bool SendAllTcp(SOCKET s, const uint8_t* data, int size)
{
    int off = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (off < size)
    {
        const int n = ::send(s, (const char*)data + off, size - off, 0);
        if (n > 0) { off += n; continue; }
        if (std::chrono::steady_clock::now() >= deadline)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// 网络主循环，负责收发宿主控制帧并在链路启用时更新全局指令与状态
static void NetLoop()
{
    const bool tcp = (g_cfg.transport == "tcp");
    proto::FrameStream stream(g_pm, g_txFrames, !tcp);
    if (!stream.Valid())
    {
        Log("TX 流不可用: %s", stream.Error().c_str());
        return;
    }

    std::vector<uint8_t> buf(65536);
    auto nextRx = std::chrono::steady_clock::now();
    auto lastVerbose = std::chrono::steady_clock::time_point{};
    SOCKET client = INVALID_SOCKET;
    auto lastRx = std::chrono::steady_clock::now();

    // 循环从字节流提取并解码协议帧，解码失败时拒收当前帧以重同步
    auto drain = [&]()
    {
        proto::Frame f;
        const uint8_t* p = nullptr;
        size_t len = 0;
        while (stream.Peek(f, p, len))
        {
            std::vector<uint8_t> slice(p, p + len);
            std::map<std::string, double> vals;
            if (g_pm.Decode(f, slice, vals))
            {
                stream.Accept();
                ++g_rxCount;
                if (g_verbose.load())
                {
                    const auto now = std::chrono::steady_clock::now();
                    if (lastVerbose.time_since_epoch().count() == 0 ||
                        now - lastVerbose >= std::chrono::seconds(1))
                    {
                        lastVerbose = now;
                        std::string line;
                        for (const char* k : { "Motion.X", "Motion.Y", "Motion.Z",
                                               "Motion.RX", "Motion.RY", "Motion.RZ", "Motion.Angle" })
                        {
                            const auto it = vals.find(k);
                            char buf[64] = {};
                            std::snprintf(buf, sizeof(buf), "%s=%.4f ",
                                k + 7, it == vals.end() ? 0.0 : it->second);
                            line += buf;
                        }
                        Log("cmd %s", line.c_str());
                    }
                }
                // 仅在 g_linkEnabled 为真时加锁增量覆盖 g_cmdValues
                if (g_linkEnabled.load())
                {
                    std::lock_guard<std::mutex> lk(g_valMx);
                    for (const auto& kv : vals)
                        g_cmdValues[kv.first] = kv.second;
                }
            }
            else
            {
                stream.Reject();
            }
        }
    };

    while (g_run.load())
    {
        if (tcp)
        {
            if (client == INVALID_SOCKET)
            {
                client = ::accept(g_sock, nullptr, nullptr);
                if (client != INVALID_SOCKET)
                {
                    u_long nb = 1;
                    ioctlsocket(client, FIONBIO, &nb);
                    Log("宿主已连接（TCP）");
                }
            }
            if (client != INVALID_SOCKET)
            {
                for (;;)
                {
                    const int n = ::recv(client, (char*)buf.data(), (int)buf.size(), 0);
                    if (n > 0)
                    {
                        stream.Push(buf.data(), (size_t)n);
                        drain();
                        continue;
                    }
                    if (n == 0)
                    {
                        closesocket(client);
                        client = INVALID_SOCKET;
                        Log("宿主断开（TCP）");
                    }
                    break;
                }
            }
        }
        else
        {
            for (;;)
            {
                sockaddr_in from{};
                int fromLen = (int)sizeof(from);
                const int n = ::recvfrom(g_sock, (char*)buf.data(), (int)buf.size(), 0,
                    (sockaddr*)&from, &fromLen);
                if (n == SOCKET_ERROR)
                    break;
                if (n <= 0)
                    continue;

                {
                    std::lock_guard<std::mutex> lk(g_peerMx);
                    if (!g_hasPeer)
                        Log("宿主已连接: %s:%d", inet_ntoa(from.sin_addr), ntohs(from.sin_port));
                    g_peer = from;
                    g_hasPeer = true;
                }
                lastRx = std::chrono::steady_clock::now();

                stream.Push(buf.data(), (size_t)n);
                drain();
                // UDP 以独立报文收包，每次排空后丢弃残余字节防止跨包拼接错误
                stream.DropRemainder();
            }
        }

        const auto now = std::chrono::steady_clock::now();
        // UDP 超时 2 秒无收包即重置对端标记，并结合链路开关刷新连接状态
        {
            std::lock_guard<std::mutex> lk(g_peerMx);
            if (!tcp && g_hasPeer && now - lastRx > std::chrono::seconds(2))
                g_hasPeer = false;
            const bool peer = (tcp && client != INVALID_SOCKET) || (!tcp && g_hasPeer);
            g_peerConnected = g_linkEnabled.load() && peer;
        }
        if (now >= nextRx)
        {
            nextRx = now + std::chrono::microseconds((long long)(1000000.0 / std::max(1.0, g_cfg.rxHz)));

            sockaddr_in peer{};
            bool hasPeer = false;
            {
                std::lock_guard<std::mutex> lk(g_peerMx);
                peer = g_peer;
                hasPeer = g_hasPeer;
            }
            if ((tcp && client != INVALID_SOCKET) || (!tcp && hasPeer))
            {
                std::map<std::string, double> sensors;
                {
                    std::lock_guard<std::mutex> lk(g_valMx);
                    sensors = g_sensorValues;
                }
                for (const auto& rf : g_rxFrames)
                {
                    std::map<std::string, double> values;
                    const std::string prefix = rf.name + ".";
                    for (const auto& sv : sensors)
                        if (sv.first.rfind(prefix, 0) == 0)
                            values[sv.first] = sv.second;
                    std::vector<uint8_t> out;
                    if (!g_pm.Encode(rf, values, out))
                        continue;
                    ++g_txCount;

                    if (tcp)
                    {
                        // 启用 tcpSplit 时将编码帧拆成两段间隔 2ms 发送以测试 TCP 拆包处理
                        if (g_cfg.tcpSplit && out.size() > 4)
                        {
                            const size_t half = out.size() / 2;
                            SendAllTcp(client, out.data(), (int)half);
                            std::this_thread::sleep_for(std::chrono::milliseconds(2));
                            SendAllTcp(client, out.data() + half, (int)(out.size() - half));
                        }
                        else
                        {
                            SendAllTcp(client, out.data(), (int)out.size());
                        }
                    }
                    else
                    {
                        ::sendto(g_sock, (const char*)out.data(), (int)out.size(), 0,
                            (sockaddr*)&peer, sizeof(peer));
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    if (client != INVALID_SOCKET)
        closesocket(client);
}

// ----------------------------------------------------------------------------
// GLFW 窗口与输入回调
// ----------------------------------------------------------------------------
// 处理键盘按键事件，支持全屏切换、暂停、仿真复位及关闭窗口
static void KeyCB(GLFWwindow* w, int key, int, int act, int)
{
    if (act != GLFW_PRESS) return;
    if (key == GLFW_KEY_F11) { ToggleFullscreen(); return; }
    if (key == GLFW_KEY_ESCAPE && g_fullscreen) { ToggleFullscreen(); return; }
    // ImGui 捕获键盘时屏蔽常规按键，但保留 ESC 键用于关闭窗口
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureKeyboard && key != GLFW_KEY_ESCAPE)
        return;
    if (key == GLFW_KEY_SPACE) g_paused = !g_paused;
    else if (key == GLFW_KEY_BACKSPACE)
    {
        if (g_m && g_d)
        {
            // 按 Backspace 将 MuJoCo 复位到关键帧 0 并同步重置闭环目标
            mj_resetDataKeyframe(g_m, g_d, 0);
            if (g_closedLoop.load()) ResetClosedLoopTarget();
        }
    }
    else if (key == GLFW_KEY_ESCAPE) glfwSetWindowShouldClose(w, GLFW_TRUE);
}

static void ButtonCB(GLFWwindow*, int button, int act, int)
{
    if (act == GLFW_PRESS) g_button = button;
    else if (act == GLFW_RELEASE) g_button = -1;
}

// 响应鼠标拖拽以旋转或平移 MuJoCo 相机视角
static void CursorCB(GLFWwindow*, double x, double y)
{
    const double dx = x - g_lastX;
    const double dy = y - g_lastY;
    g_lastX = x;
    g_lastY = y;
    // 鼠标悬停于 ImGui 界面上方时屏蔽三维视角拖拽
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse)
        return;
    if (g_button == GLFW_MOUSE_BUTTON_LEFT && g_m)
    {
        mjv_moveCamera(g_m, mjMOUSE_ROTATE_H, dx / 100.0, 0.0, &g_cam);
        mjv_moveCamera(g_m, mjMOUSE_ROTATE_V, 0.0, dy / 100.0, &g_cam);
    }
    else if (g_button == GLFW_MOUSE_BUTTON_RIGHT && g_m)
    {
        mjv_moveCamera(g_m, mjMOUSE_MOVE_H, dx / 100.0, 0.0, &g_cam);
        mjv_moveCamera(g_m, mjMOUSE_MOVE_V, 0.0, dy / 100.0, &g_cam);
    }
}

static void ScrollCB(GLFWwindow*, double, double yoff)
{
    if (ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse)
        return;
    if (g_m)
        mjv_moveCamera(g_m, mjMOUSE_ZOOM, 0.0, -0.05 * yoff, &g_cam);
}

// ----------------------------------------------------------------------------
// 路径探测与仿真生命周期管理
// ----------------------------------------------------------------------------
// 获取当前可执行文件所在目录的 UTF-8 编码路径
static std::string ExeDir()
{
    // 通过宽字符 Win32 API 获取模块路径并转为 UTF-8 以兼容中文目录
    wchar_t buf[4096] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0) return {};
    return SimWideToUtf8(fs::path(std::wstring(buf, n)).parent_path().wstring());
}

// 按工作目录与可执行文件多级上级目录顺序查找默认配置文件路径
static std::string DefaultConfigPath()
{
    const fs::path exe = fs::path(SimUtf8ToWide(ExeDir()));
    const fs::path candidates[] = {
        fs::current_path() / L"rov_simulator.yaml",
        exe / L"rov_simulator.yaml",
        exe / L".." / L".." / L"rov_simulator.yaml",
        exe / L".." / L".." / L".." / L"rov_simulator.yaml",
    };
    for (const auto& p : candidates)
    {
        std::error_code ec;
        if (fs::is_regular_file(p, ec))
            return SimWideToUtf8(p.lexically_normal().wstring());
    }
    // 所有候选路径均不存在时回退至可执行文件同级目录
    return SimPathUtf8((exe / L"rov_simulator.yaml").lexically_normal());
}

static void StopSim();

// 停止旧仿真并加载模型、网络协议与渲染上下文后启动新仿真
static bool StartSim(std::string& err)
{
    // 启动前先停止旧仿真，确保释放既有线程、套接字与 MuJoCo 资源
    StopSim();

    g_cfg.model = [&]
    {
        // 相对模型路径基于当前配置文件所在目录进行解析
        fs::path p = SimPath(g_uiModel);
        if (!p.is_absolute())
            p = SimPath(g_uiConfigPath).parent_path() / p;
        return SimPathUtf8(p.lexically_normal());
    }();
    g_cfg.bindHost = "127.0.0.1";
    g_cfg.port = g_uiPort;
    g_cfg.transport = (g_uiTransport == 0) ? "udp" : "tcp";
    g_cfg.physicsHz = std::max(1.0f, g_uiPhysHz);
    g_cfg.rxHz = std::max(1.0f, g_uiRxHz);

    g_txFrames.clear();
    g_rxFrames.clear();
    g_pm = proto::Model{};

    if (!BuildHardcodedProtocol(err)) return false;
    if (!LoadModel(err)) return false;
    if (!ResolveBindings(err)) return false;
    if (!OpenSocket(err)) return false;

    g_run = true;
    g_paused = false;
    g_txCount = 0;
    g_rxCount = 0;
    g_netThread = std::thread(NetLoop);

    mjv_defaultCamera(&g_cam);
    g_cam.lookat[2] = -0.5;
    g_cam.distance = 20.0;
    g_cam.azimuth = 135.0;
    g_cam.elevation = -30.0;
    {
        // 若模型存在名为 fpv 的相机则切换为第一人称固定视角
        const int cid = mj_name2id(g_m, mjOBJ_CAMERA, "fpv");
        if (cid >= 0)
        {
            g_cam.type = mjCAMERA_FIXED;
            g_cam.fixedcamid = cid;
        }
    }
    mjv_defaultOption(&g_opt);
    mjv_defaultScene(&g_scn);
    mjr_defaultContext(&g_con);
    // 初始化 MuJoCo 场景与渲染上下文并逐一上传模型纹理
    mjv_makeScene(g_m, &g_scn, 2000);
    mjr_makeContext(g_m, &g_con, mjFONTSCALE_150);
    for (int i = 0; i < g_m->ntex; ++i)
        mjr_uploadTexture(g_m, &g_con, i);

    g_simRunning = true;
    g_uiMessage.clear();
    Log("仿真已启动: model=%s  %s:%d", SimPathUtf8(SimPath(g_cfg.model).filename()).c_str(),
        g_cfg.transport.c_str(), g_cfg.port);
    Log("监听 %s 0.0.0.0:%d", g_cfg.transport.c_str(), g_cfg.port);
    Log("协议 ROV.protocol: TX %d 帧 / RX %d 帧", (int)g_txFrames.size(), (int)g_rxFrames.size());
    return true;
}

// 安全停止网络线程、关闭套接字并逆序释放渲染与 MuJoCo 资源
static void StopSim()
{
    if (!g_simRunning)
        return;
    g_run = false;
    g_peerConnected = false;
    // 先停用运行标志并等待网络线程退出，再关闭 socket 与清理 Winsock
    if (g_netThread.joinable())
        g_netThread.join();
    if (g_sock != INVALID_SOCKET)
    {
        closesocket(g_sock);
        g_sock = INVALID_SOCKET;
        WSACleanup();
    }
    // 按渲染上下文、场景、仿真数据与模型的依赖顺序逐级销毁资源
    mjr_freeContext(&g_con);
    mjv_freeScene(&g_scn);
    if (g_d) { mj_deleteData(g_d); g_d = nullptr; }
    if (g_m) { mj_deleteModel(g_m); g_m = nullptr; }
    g_simRunning = false;
}

// ----------------------------------------------------------------------------
// 配置文件持久化
// ----------------------------------------------------------------------------
// 将当前界面参数、浮力与闭环控制调参合并写回 YAML 配置文件
static bool SaveConfig(std::string& err)
{
    // 将绝对模型路径转为相对配置文件目录的通用路径以增强可移植性
    auto rel = [&](const std::string& s) -> std::string
    {
        fs::path p = SimPath(s);
        if (!p.is_absolute())
            return s;
        std::error_code ec;
        const fs::path base = SimPath(g_uiConfigPath).parent_path();
        const fs::path r = fs::relative(p, base, ec);
        return ec ? s : SimWideToUtf8(r.generic_wstring());
    };

    YAML::Node root;
    // 先加载原配置文件保留未覆盖字段，读取或解析失败则新建空映射
    try
    {
        std::ifstream fin(SimPath(g_uiConfigPath), std::ios::binary);
        root = fin ? YAML::Load(fin) : YAML::Node(YAML::NodeType::Map);
    }
    catch (...) { root = YAML::Node(YAML::NodeType::Map); }

    root["model"] = rel(g_uiModel);
    root["bind_host"] = g_uiHost;
    root["port"] = g_uiPort;
    root["transport"] = (g_uiTransport == 0) ? "udp" : "tcp";
    root["physics_hz"] = g_uiPhysHz;
    root["rx_hz"] = g_uiRxHz;
    root["buoyancy"]["factor"] = g_cfg.buoyFactor;
    root["buoyancy"]["center"].push_back(g_cfg.buoyCenter[0]);
    root["buoyancy"]["center"].push_back(g_cfg.buoyCenter[1]);
    root["buoyancy"]["center"].push_back(g_cfg.buoyCenter[2]);
    root["tuning"]["lin_scale"] = g_cfg.tuneLinScale;
    root["tuning"]["rot_scale"] = g_cfg.tuneRotScale;
    root["tuning"]["level_kp"] = g_cfg.tuneLevelKp;
    root["tuning"]["level_kd"] = g_cfg.tuneLevelKd;
    root["tuning"]["yaw_damp"] = g_cfg.tuneYawDamp;
    root["tuning"]["trim_fx"] = g_cfg.tuneTrimFx;
    root["tuning"]["trim_fy"] = g_cfg.tuneTrimFy;
    root["tuning"]["prop_speed"] = g_cfg.tunePropSpeed;
    {
        const auto save3 = [&](const char* key, const double (&v)[3]) {
            YAML::Node arr(YAML::NodeType::Sequence);
            for (int i = 0; i < 3; ++i) arr.push_back(v[i]);
            root["tuning"][key] = arr;
        };
        save3("cl_pos_kp", g_cfg.tuneClPosKp);
        save3("cl_pos_ki", g_cfg.tuneClPosKi);
        save3("cl_pos_kd", g_cfg.tuneClPosKd);
        save3("cl_vel_kp", g_cfg.tuneClVelKp);
        save3("cl_vel_ki", g_cfg.tuneClVelKi);
        save3("cl_vel_kd", g_cfg.tuneClVelKd);
        save3("cl_att_kp", g_cfg.tuneClAttKp);
        save3("cl_att_ki", g_cfg.tuneClAttKi);
        save3("cl_att_kd", g_cfg.tuneClAttKd);
        save3("cl_rate_kp", g_cfg.tuneClRateKp);
        save3("cl_rate_ki", g_cfg.tuneClRateKi);
        save3("cl_rate_kd", g_cfg.tuneClRateKd);
    }

    std::ofstream out(SimPath(g_uiConfigPath), std::ios::binary | std::ios::trunc);
    if (!out)
    {
        err = "无法写入配置: " + g_uiConfigPath;
        return false;
    }
    out << root;
    return true;
}

// ----------------------------------------------------------------------------
// OpenGL 离屏帧缓冲管理
// ----------------------------------------------------------------------------
// 通过 wglGetProcAddress 动态加载 OpenGL FBO 扩展函数指针
static bool LoadFboFns()
{
    auto get = [](const char* n) { return (void*)wglGetProcAddress(n); };
    p_glGenFramebuffers = (PFN_glGenFramebuffers)get("glGenFramebuffers");
    p_glDeleteFramebuffers = (PFN_glDeleteFramebuffers)get("glDeleteFramebuffers");
    p_glBindFramebuffer = (PFN_glBindFramebuffer)get("glBindFramebuffer");
    p_glFramebufferTexture2D = (PFN_glFramebufferTexture2D)get("glFramebufferTexture2D");
    p_glCheckFramebufferStatus = (PFN_glCheckFramebufferStatus)get("glCheckFramebufferStatus");
    p_glGenRenderbuffers = (PFN_glGenRenderbuffers)get("glGenRenderbuffers");
    p_glDeleteRenderbuffers = (PFN_glDeleteRenderbuffers)get("glDeleteRenderbuffers");
    p_glBindRenderbuffer = (PFN_glBindRenderbuffer)get("glBindRenderbuffer");
    p_glRenderbufferStorage = (PFN_glRenderbufferStorage)get("glRenderbufferStorage");
    p_glFramebufferRenderbuffer = (PFN_glFramebufferRenderbuffer)get("glFramebufferRenderbuffer");
    return p_glGenFramebuffers && p_glDeleteFramebuffers && p_glBindFramebuffer &&
        p_glFramebufferTexture2D && p_glCheckFramebufferStatus && p_glGenRenderbuffers &&
        p_glDeleteRenderbuffers && p_glBindRenderbuffer && p_glRenderbufferStorage &&
        p_glFramebufferRenderbuffer;
}

// 释放当前离屏帧缓冲、深度渲染缓冲与颜色纹理对象并重置尺寸
static void DestroyFbo()
{
    if (p_glDeleteFramebuffers && g_fbo) p_glDeleteFramebuffers(1, &g_fbo);
    if (p_glDeleteRenderbuffers && g_fboDepth) p_glDeleteRenderbuffers(1, &g_fboDepth);
    if (g_fboTex) glDeleteTextures(1, &g_fboTex);
    g_fbo = g_fboTex = g_fboDepth = 0;
    g_fboW = g_fboH = 0;
}

// 按需创建或重建指定尺寸的 RGBA 离屏帧缓冲与 24 位深度缓冲
static bool EnsureFbo(int w, int h)
{
    if (w <= 0 || h <= 0)
        return false;
    // 尺寸未变化且 FBO 已就绪时直接复用现有缓冲避免每帧重建
    if (g_fbo && w == g_fboW && h == g_fboH)
        return true;
    if (!g_fboReady && !LoadFboFns())
        return false;
    g_fboReady = true;
    DestroyFbo();

    glGenTextures(1, &g_fboTex);
    glBindTexture(GL_TEXTURE_2D, g_fboTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    p_glGenFramebuffers(1, &g_fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, g_fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_fboTex, 0);
    p_glGenRenderbuffers(1, &g_fboDepth);
    p_glBindRenderbuffer(GL_RENDERBUFFER, g_fboDepth);
    p_glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    p_glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_fboDepth);
    const bool ok = (p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    // 帧缓冲完整性校验失败时立即销毁半成品资源防止 OpenGL 状态泄漏
    if (!ok)
    {
        DestroyFbo();
        return false;
    }
    g_fboW = w;
    g_fboH = h;
    return true;
}

// ----------------------------------------------------------------------------
// ImGui 设置面板绘制
// ----------------------------------------------------------------------------
// 绘制系统状态监视、网络传输参数、仿真频率及启停保存操作面板
static void DrawSettingsSystemTab()
{
    const bool linked = g_peerConnected.load();
    ImGui::TextDisabled("STATUS");
    ImGui::Separator();
    ImGui::TextColored(linked ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f) : ImVec4(1.0f, 0.72f, 0.3f, 1.0f),
        linked ? "HOST" : "WAIT");
    ImGui::SameLine();
    ImGui::TextDisabled("%s 0.0.0.0:%d", g_uiTransport == 0 ? "UDP" : "TCP", g_uiPort);
    ImGui::Text("TX %lld   RX %lld   FPS %.0f",
        (long long)g_txCount.load(), (long long)g_rxCount.load(), g_fps);
    {
        // 读取指令与传感器缓存时加互斥锁 g_valMx 防止与网络线程竞态
        std::lock_guard<std::mutex> lk(g_valMx);
        auto v = [&](const char* k) {
            const auto it = g_cmdValues.find(k);
            return it == g_cmdValues.end() ? 0.0 : it->second;
        };
        ImGui::Text("CMD X %.2f  Y %.2f  Z %.2f", v("Motion.X"), v("Motion.Y"), v("Motion.Z"));
        ImGui::Text("    RX %.2f  RY %.2f  RZ %.2f  ANG %.2f",
            v("Motion.RX"), v("Motion.RY"), v("Motion.RZ"), v("Motion.Angle"));
    }
    double depth = 0.0;
    {
        std::lock_guard<std::mutex> lk(g_valMx);
        const auto it = g_sensorValues.find("Sensor.Depth");
        if (it != g_sensorValues.end()) depth = it->second;
    }
    ImGui::TextDisabled("Depth %.3f m", depth);

    ImGui::Spacing();
    const bool running = g_simRunning;
    ImGui::TextColored(running ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f) : ImVec4(0.75f, 0.75f, 0.75f, 1.0f),
        running ? "RUNNING" : "STOPPED");
    ImGui::SameLine();
    ImGui::TextDisabled("%s", SimPathUtf8(SimPath(g_uiConfigPath).filename()).c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", g_uiConfigPath.c_str());

    ImGui::Spacing();
    ImGui::TextDisabled("MODEL");
    ImGui::Separator();
    if (ImGui::BeginTable("##settings", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

        auto row = [](const char* label)
        {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 26.0f);
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
        };

        row("Model");
        ImGui::TextDisabled("asset/Robot/scene.xml (fixed)");

        row("Protocol");
        ImGui::TextDisabled("hardcoded");

        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::TextDisabled("NETWORK");
    ImGui::Separator();
    if (ImGui::BeginTable("##network", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

        auto row = [](const char* label)
        {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 26.0f);
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
        };

        const char* transports[] = { "UDP", "TCP" };
        row("Transport");
        ImGui::SetNextItemWidth(110.0f);
        ImGui::Combo("##transport", &g_uiTransport, transports, 2);

        row("Listen port");
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt("##port", &g_uiPort);
        // 将用户输入的监听端口钳位在 1 到 65535 合法范围内
        if (g_uiPort < 1) g_uiPort = 1;
        if (g_uiPort > 65535) g_uiPort = 65535;

        row("Host");
        ImGui::Text("%s", (std::string("127.0.0.1:") + std::to_string(g_uiPort)).c_str());
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("宿主 .protocol:\ntransport=%s\nhost=127.0.0.1\nremote_port=%d",
                (g_uiTransport == 0 ? "udp" : "tcp"), g_uiPort);
        ImGui::SameLine();
        ImGui::TextDisabled("(host 填 127.0.0.1)");

        ImGui::EndTable();
    }

    ImGui::Spacing();
    ImGui::TextDisabled("SIMULATION");
    ImGui::Separator();
    if (ImGui::BeginTable("##sim", 2, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

        auto row = [](const char* label)
        {
            ImGui::TableNextRow(ImGuiTableRowFlags_None, 26.0f);
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableSetColumnIndex(1);
        };

        row("Physics");
        ImGui::SetNextItemWidth(130.0f);
        ImGui::DragFloat("##phys", &g_uiPhysHz, 1.0f, 50.0f, 1000.0f, "%.0f Hz");

        row("Receive");
        ImGui::SetNextItemWidth(130.0f);
        ImGui::DragFloat("##rx", &g_uiRxHz, 1.0f, 10.0f, 500.0f, "%.0f Hz");

        ImGui::EndTable();
    }

    ImGui::Spacing();
    const float half = (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f;
    if (ImGui::Button(g_paused.load() ? "Resume" : "Pause", ImVec2(half, 24)))
        g_paused = !g_paused;
    ImGui::SameLine(0, 6);
    if (ImGui::Button("Reset", ImVec2(half, 24)))
    {
        std::string err;
        if (StartSim(err)) g_uiMessage = "已重新加载";
        else g_uiMessage = err;
    }

    if (ImGui::Button("Save config", ImVec2(-1, 26)))
    {
        std::string err;
        if (SaveConfig(err)) g_uiMessage = "配置已保存";
        else g_uiMessage = err;
    }

    if (!g_uiMessage.empty())
    {
        const bool bad = g_uiMessage.find("失败") != std::string::npos ||
                         g_uiMessage.find("无法") != std::string::npos ||
                         g_uiMessage.find("缺少") != std::string::npos;
        ImGui::TextColored(bad ? ImVec4(1, 0.42f, 0.42f, 1) : ImVec4(0.45f, 0.9f, 0.55f, 1),
            "%s", g_uiMessage.c_str());
    }

}

// 绘制手动推力缩放、螺旋桨转速与姿态自稳辅助参数调节面板
static void DrawSettingsMotionTab()
{
    const auto tune = [](const char* label, double& v, float lo, float hi, const char* fmt) {
        // 由于 ImGui 滑块仅支持 float，在此桥接 double 类型配置字段
        float f = static_cast<float>(v);
        if (ImGui::SliderFloat(label, &f, lo, hi, fmt)) v = static_cast<double>(f);
    };
    ImGui::TextDisabled("MANUAL MOTION");
    ImGui::Separator();
    tune("Thrust x", g_cfg.tuneLinScale, 0.1f, 3.0f, "%.2f");
    tune("Rotate x", g_cfg.tuneRotScale, 0.1f, 3.0f, "%.2f");
    tune("Prop spd", g_cfg.tunePropSpeed, 0.0f, 300.0f, "%.0f");
    ImGui::Spacing();
    ImGui::TextDisabled("ATTITUDE ASSIST");
    ImGui::Separator();
    tune("Level kp", g_cfg.tuneLevelKp, 0.0f, 2000.0f, "%.0f");
    tune("Level kd", g_cfg.tuneLevelKd, 0.0f, 400.0f, "%.0f");
    tune("Yaw damp", g_cfg.tuneYawDamp, 0.0f, 300.0f, "%.0f");
    tune("Trim fx", g_cfg.tuneTrimFx, -0.5f, 0.5f, "%.3f");
    tune("Trim fy", g_cfg.tuneTrimFy, -0.5f, 0.5f, "%.3f");
    if (ImGui::Button("Reset motion", ImVec2(-1, 24)))
    {
        g_cfg.tuneLinScale = 1.0; g_cfg.tuneRotScale = 1.0;
        g_cfg.tunePropSpeed = 90.0;
        g_cfg.tuneLevelKp = 500.0; g_cfg.tuneLevelKd = 120.0;
        g_cfg.tuneYawDamp = 60.0; g_cfg.tuneTrimFx = 0.0; g_cfg.tuneTrimFy = 0.0;
    }
}

// ----------------------------------------------------------------------------
// 设置子面板渲染
// ----------------------------------------------------------------------------
// 绘制浮力设置标签页，支持调节浮力系数与浮心坐标并重置默认值
static void DrawSettingsBuoyancyTab()
{
    const auto tune = [](const char* label, double& v, float lo, float hi, const char* fmt) {
        float f = static_cast<float>(v);
        if (ImGui::SliderFloat(label, &f, lo, hi, fmt)) v = static_cast<double>(f);
    };
    ImGui::TextDisabled("BUOYANCY");
    ImGui::Separator();
    tune("Factor", g_cfg.buoyFactor, 0.80f, 1.20f, "%.3f");
    tune("Center X", g_cfg.buoyCenter[0], -0.5f, 0.5f, "%.3f");
    tune("Center Y", g_cfg.buoyCenter[1], -0.5f, 0.5f, "%.3f");
    tune("Center Z", g_cfg.buoyCenter[2], -0.5f, 0.5f, "%.3f");
    if (ImGui::Button("Reset buoyancy", ImVec2(-1, 24)))
    {
        g_cfg.buoyFactor = 1.0;
        g_cfg.buoyCenter[0] = -0.0006; g_cfg.buoyCenter[1] = 0.13; g_cfg.buoyCenter[2] = 0.10;
    }
}

// 绘制相机设置标签页，支持切换机载 FPV 与自由视角及重置相机参数
static void DrawSettingsCameraTab()
{
    ImGui::Spacing();
    ImGui::TextDisabled("CAMERA");
    ImGui::Separator();
    bool fpv = (g_cam.type == mjCAMERA_FIXED);
    if (ImGui::Checkbox("Onboard camera (front)", &fpv))
    {
        if (fpv)
        {
            const int cid = mj_name2id(g_m, mjOBJ_CAMERA, "fpv");
            if (cid >= 0)
            {
                g_cam.type = mjCAMERA_FIXED;
                g_cam.fixedcamid = cid;
            }
        }
        else
        {
            g_cam.type = mjCAMERA_FREE;
            g_cam.fixedcamid = -1;
            g_cam.lookat[0] = 0.0;
            g_cam.lookat[1] = 0.0;
            g_cam.lookat[2] = -0.5;
            g_cam.distance = 20.0;
            g_cam.azimuth = 135.0;
            g_cam.elevation = -30.0;
        }
    }
    ImGui::BeginDisabled(fpv);
    float dist = (float)g_cam.distance;
    if (ImGui::SliderFloat("Distance", &dist, 0.35f, 60.0f, "%.1f"))
        g_cam.distance = dist;
    float azim = (float)g_cam.azimuth;
    if (ImGui::SliderFloat("Azimuth", &azim, -180.0f, 180.0f, "%.0f"))
        g_cam.azimuth = azim;
    float elev = (float)g_cam.elevation;
    if (ImGui::SliderFloat("Elevation", &elev, -89.0f, 89.0f, "%.0f"))
        g_cam.elevation = elev;
    float look[3] = { (float)g_cam.lookat[0], (float)g_cam.lookat[1], (float)g_cam.lookat[2] };
    if (ImGui::DragFloat3("Look at", look, 0.05f, -20.0f, 20.0f, "%.2f"))
    {
        for (int k = 0; k < 3; ++k)
            g_cam.lookat[k] = look[k];
    }
    ImGui::EndDisabled();
    if (ImGui::Button("Reset camera", ImVec2(-1, 24)))
    {
        g_cam.type = mjCAMERA_FREE;
        g_cam.fixedcamid = -1;
        g_cam.lookat[0] = 0.0;
        g_cam.lookat[1] = 0.0;
        g_cam.lookat[2] = -0.5;
        g_cam.distance = 20.0;
        g_cam.azimuth = 135.0;
        g_cam.elevation = -30.0;
    }}

// 绘制设置窗口的标签栏并按选中的标签分发渲染各配置子面板
static void DrawSettingsContent()
{
    if (!ImGui::BeginTabBar("##settingsTabs"))
        return;
    if (ImGui::BeginTabItem("系统")) { DrawSettingsSystemTab(); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("运动")) { DrawSettingsMotionTab(); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("浮力")) { DrawSettingsBuoyancyTab(); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("相机")) { DrawSettingsCameraTab(); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
}

// ----------------------------------------------------------------------------
// 视口与天空背景渲染
// ----------------------------------------------------------------------------
// 使用固定管线绘制全屏渐变天空背景，并在结束后恢复深度与面剔除状态
static void DrawSkyGradient()
{
    GLboolean depth = glIsEnabled(GL_DEPTH_TEST);
    GLboolean cull = glIsEnabled(GL_CULL_FACE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
    // 关闭深度写入并设为 GL_EQUAL，确保背景仅填充未被几何体覆盖的像素
    glDepthFunc(GL_EQUAL);
    glDepthMask(GL_FALSE);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glBegin(GL_QUADS);
    glColor3f(0.38f, 0.48f, 0.58f); glVertex3f(-1, -1, 0);
    glColor3f(0.38f, 0.48f, 0.58f); glVertex3f(1, -1, 0);
    glColor3f(0.08f, 0.13f, 0.22f); glVertex3f(1, 1, 0);
    glColor3f(0.08f, 0.13f, 0.22f); glVertex3f(-1, 1, 0);
    glEnd();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_GEQUAL);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
}

// 渲染 MuJoCo 3D 视口面板，包含离屏纹理回读、水下遮罩、推流与相机交互
static void DrawViewportPanel()
{
    ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const int vw = std::max(16, (int)avail.x);
    const int vh = std::max(16, (int)avail.y);

    if (g_simRunning && g_m && g_d)
    {
        int rw = vw, rh = vh;
        // 将视口尺寸钳位至 MuJoCo 全局离屏缓冲区上限且不小于 16 像素
        if (g_m->vis.global.offwidth > 0) rw = std::min(rw, (int)g_m->vis.global.offwidth);
        if (g_m->vis.global.offheight > 0) rh = std::min(rh, (int)g_m->vis.global.offheight);
        rw = std::max(16, rw);
        rh = std::max(16, rh);

        mjr_setBuffer(mjFB_OFFSCREEN, &g_con);
        glViewport(0, 0, rw, rh);
        mjv_updateScene(g_m, g_d, &g_opt, nullptr, &g_cam, mjCAT_ALL, &g_scn);
        g_scn.flags[mjRND_SKYBOX] = 1;
        g_scn.flags[mjRND_SHADOW] = 1;
        mjrRect vp{ 0, 0, rw, rh };
        mjr_render(vp, &g_scn, &g_con);
        g_viewPix.resize((size_t)rw * rh * 3);
        mjr_readPixels(g_viewPix.data(), nullptr, vp, &g_con);
        mjr_setBuffer(mjFB_WINDOW, &g_con);

        if (!g_viewTex)
        {
            glGenTextures(1, &g_viewTex);
            glBindTexture(GL_TEXTURE_2D, g_viewTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glBindTexture(GL_TEXTURE_2D, g_viewTex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, rw, rh, 0, GL_RGB, GL_UNSIGNED_BYTE, g_viewPix.data());

        // 翻转纵向 UV 坐标以适配 OpenGL 离屏像素自底向上的存储顺序
        ImGui::Image((ImTextureID)(intptr_t)g_viewTex, ImVec2((float)rw, (float)rh),
            ImVec2(0, 1), ImVec2(1, 0));

        {
            const double az = g_cam.azimuth * 3.14159265358979 / 180.0;
            const double el = g_cam.elevation * 3.14159265358979 / 180.0;
            (void)az;
            // 计算自由或固定相机的世界 Z 坐标，低于水面 0.70 时按深度叠加蓝色遮罩
            double camZ = g_cam.lookat[2] - g_cam.distance * std::sin(el);
            if (g_cam.type == mjCAMERA_FIXED && g_cam.fixedcamid >= 0 && g_cam.fixedcamid < g_m->ncam)
                camZ = g_d->cam_xpos[3 * g_cam.fixedcamid + 2];
            const double waterZ = 0.70;
            if (camZ < waterZ)
            {
                const float k = (float)std::min(1.0, (waterZ - camZ) / 1.2);
                const int alpha = 35 + (int)(70.0f * k);
                const ImVec2 p0 = ImGui::GetItemRectMin();
                const ImVec2 p1 = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddRectFilled(p0, p1, IM_COL32(24, 105, 170, alpha));
            }
        }

        // 推流激活时临时保存主相机并切换至 fpv 视角离屏渲染 960x540 画面后恢复
        if (g_rtspActive.load() || (g_streamRun.load() && g_streamClients.load() > 0))
        {
            const int fpvId = mj_name2id(g_m, mjOBJ_CAMERA, "fpv");
            if (fpvId >= 0)
            {
                const int sw = 960, sh = 540;
                mjvCamera saved = g_cam;
                g_cam.type = mjCAMERA_FIXED;
                g_cam.fixedcamid = fpvId;
                mjv_updateScene(g_m, g_d, &g_opt, nullptr, &g_cam, mjCAT_ALL, &g_scn);
                g_scn.flags[mjRND_SKYBOX] = 1;
                mjr_setBuffer(mjFB_OFFSCREEN, &g_con);
                glViewport(0, 0, sw, sh);
                mjrRect svp{ 0, 0, sw, sh };
                mjr_render(svp, &g_scn, &g_con);
                std::vector<unsigned char> fpvPix((size_t)sw * sh * 3);
                mjr_readPixels(fpvPix.data(), nullptr, svp, &g_con);
                mjr_setBuffer(mjFB_WINDOW, &g_con);
                PublishViewportFrame(fpvPix.data(), sw, sh);
                g_cam = saved;
            }
        }

        if (ImGui::IsItemHovered())
        {
            ImGuiIO& io = ImGui::GetIO();
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                mjv_moveCamera(g_m, mjMOUSE_ROTATE_H, io.MouseDelta.x / 100.0, 0.0, &g_cam);
                mjv_moveCamera(g_m, mjMOUSE_ROTATE_V, 0.0, io.MouseDelta.y / 100.0, &g_cam);
            }
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Right))
            {
                mjv_moveCamera(g_m, mjMOUSE_MOVE_H, io.MouseDelta.x / 100.0, 0.0, &g_cam);
                mjv_moveCamera(g_m, mjMOUSE_MOVE_V, 0.0, io.MouseDelta.y / 100.0, &g_cam);
            }
            if (io.MouseWheel != 0.0f)
                mjv_moveCamera(g_m, mjMOUSE_ZOOM, 0.0, -0.05 * io.MouseWheel, &g_cam);
        }
    }
    else
    {
        const char* hint = g_simRunning ? "3D viewport unavailable" : "Press Start to run the simulation";
        const ImVec2 text = ImGui::CalcTextSize(hint);
        ImGui::SetCursorPos(ImVec2((avail.x - text.x) * 0.5f, (avail.y - text.y) * 0.5f));
        ImGui::TextDisabled("%s", hint);
    }

    ImGui::End();
}

// ----------------------------------------------------------------------------
// 日志、闭环与遥测面板
// ----------------------------------------------------------------------------
// 绘制滚动日志面板，加锁拷贝日志行后渲染并自动跟随底部最新输出
static void DrawLogPanel()
{
    ImGui::Begin("Log", nullptr, ImGuiWindowFlags_NoCollapse);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 2));
    ImGui::BeginChild("##log", ImVec2(0, 0), false);
    {
        std::vector<std::string> lines;
        {
            // 持有 g_logMx 拷贝日志快照后立即解锁，避免 ImGui 绘制期间阻塞日志写入
            std::lock_guard<std::mutex> lk(g_logMx);
            lines.assign(g_logLines.begin(), g_logLines.end());
        }
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& line : lines)
            ImGui::TextWrapped("%s", line.c_str());
        ImGui::PopTextWrapPos();
        // 仅当滚动条已处于底部附近时自动滚至末尾，允许用户上翻查看历史日志
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f)
            ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::End();
}

// 绘制闭环控制标签页，管理位姿目标设定、串联 PID 增益调节与宿主锁定状态
static void DrawClosedLoopTab()
{
    const bool linkOn = g_linkEnabled.load();
    const bool on = g_closedLoop.load();
    if (ImGui::Button(on ? "闭环保持：开" : "闭环保持：关", ImVec2(-1.0f, 28.0f)))
    {
        g_closedLoop = !on;
        // 首次启用且未设目标时抓取当前位姿，否则仅清零速度与角速度内环 PID 状态
        if (!on)
        {
            if (!g_clTargetSet) ResetClosedLoopTarget();
            else
            {
                for (int k = 0; k < 3; ++k)
                {
                    g_clVelPid[k] = ClPidState();
                    g_clRatePid[k] = ClPidState();
                }
            }
            Log("闭环已启用（串联 PID，位置 + 姿态保持）");
        }
        else Log("闭环已关闭");
    }
    if (ImGui::Button("抓取当前为目标", ImVec2(-1.0f, 22.0f)))
    {
        if (g_m && g_d)
        {
            ResetClosedLoopTarget();
            Log("已抓取当前位置/姿态为目标");
        }
    }
    double actPos[3] = { 0, 0, 0 };
    double actRpy[3] = { 0, 0, 0 };
    if (g_m && g_d)
    {
        const int rb = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (rb >= 0)
        {
            for (int k = 0; k < 3; ++k) actPos[k] = g_d->xpos[3 * rb + k];
            QuatToRpyDeg(g_d->xquat + 4 * rb, actRpy);
        }
    }
    ImGui::TextDisabled("目标位置 (m)");
    bool edited = false;
    const auto drag3 = [&](const char* label, double& v)
    {
        ImGui::SetNextItemWidth(52.0f);
        float f = (float)v;
        if (ImGui::DragFloat(label, &f, 0.01f, -100.0f, 100.0f, "%.3f"))
        {
            v = (double)f;
            return true;
        }
        return false;
    };
    edited |= drag3("X##tgt", g_clTargetWorld[0]);
    ImGui::SameLine();
    edited |= drag3("Y##tgt", g_clTargetWorld[1]);
    ImGui::SameLine();
    edited |= drag3("Z##tgt", g_clTargetWorld[2]);
    ImGui::TextColored(ImVec4(0.55f, 0.75f, 0.95f, 1.0f), "实际  X %.3f  Y %.3f  Z %.3f",
        actPos[0], actPos[1], actPos[2]);
    ImGui::TextDisabled("目标姿态 (deg)");
    edited |= drag3("R##tgt", g_clTargetRpy[0]);
    ImGui::SameLine();
    edited |= drag3("P##tgt", g_clTargetRpy[1]);
    ImGui::SameLine();
    edited |= drag3("Yaw##tgt", g_clTargetRpy[2]);
    ImGui::TextColored(ImVec4(0.55f, 0.75f, 0.95f, 1.0f), "实际  R %.1f  P %.1f  Yaw %.1f",
        actRpy[0], actRpy[1], actRpy[2]);
    // 目标欧拉角被编辑后同步更新目标四元数 g_clQuatTarget
    if (edited)
    {
        g_clTargetSet = true;
        QuatFromRpyDeg(g_clQuatTarget, g_clTargetRpy);
    }
    if (on)
    {
        ImGui::TextColored(ImVec4(0.35f, 0.9f, 0.5f, 1.0f), "闭环运行中");
        ImGui::TextDisabled("X/Y/Z、RX/RY/RZ 为增量");
    }
    else
        ImGui::TextDisabled("闭环时 X/Y/Z、RX/RY/RZ 为增量");

    ImGui::Spacing();
    ImGui::TextDisabled("CONTROLLER");
    ImGui::Separator();
    ImGui::TextDisabled("串联 PID（每自由度独立参数）");
    ImGui::TextDisabled("位置外环 PID -> 速度内环 PID -> 推力");
    ImGui::TextDisabled("姿态外环 PID -> 角速度内环 PID -> 力矩");
    if (linkOn)
        ImGui::TextDisabled("只读：宿主 Param 帧驱动");
    else
        ImGui::TextDisabled("可编辑：连接后由宿主驱动");
    // 连接宿主后由外部 Param 帧驱动参数，界面禁用增益表与重置操作以防止冲突
    ImGui::BeginDisabled(linkOn);
    const auto gainTable = [&](const char* id, const char* a0, const char* a1, const char* a2,
                               double* kp, double* ki, double* kd,
                               float kpMax, float kiMax, float kdMax,
                               const char* fkp, const char* fki, const char* fkd)
    {
        if (!ImGui::BeginTable(id, 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerV))
            return;
        ImGui::TableSetupColumn("轴", ImGuiTableColumnFlags_WidthFixed, 22.0f);
        ImGui::TableSetupColumn("Kp", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Ki", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Kd", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const char* axes[3] = { a0, a1, a2 };
        for (int a = 0; a < 3; ++a)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(axes[a]);
            ImGui::PushID(a);
            ImGui::TableSetColumnIndex(1);
            float f = (float)kp[a];
            if (ImGui::SliderFloat("##kp", &f, 0.0f, kpMax, fkp)) kp[a] = f;
            ImGui::TableSetColumnIndex(2);
            f = (float)ki[a];
            if (ImGui::SliderFloat("##ki", &f, 0.0f, kiMax, fki)) ki[a] = f;
            ImGui::TableSetColumnIndex(3);
            f = (float)kd[a];
            if (ImGui::SliderFloat("##kd", &f, 0.0f, kdMax, fkd)) kd[a] = f;
            ImGui::PopID();
        }
        ImGui::EndTable();
    };
    if (ImGui::BeginTabBar("##clGainTabs"))
    {
        if (ImGui::BeginTabItem("位置"))
        {
            gainTable("##posGains", "X", "Y", "Z", g_cfg.tuneClPosKp, g_cfg.tuneClPosKi, g_cfg.tuneClPosKd,
                      3.0f, 2.0f, 2.0f, "%.2f", "%.2f", "%.2f");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("速度"))
        {
            gainTable("##velGains", "X", "Y", "Z", g_cfg.tuneClVelKp, g_cfg.tuneClVelKi, g_cfg.tuneClVelKd,
                      2000.0f, 500.0f, 200.0f, "%.0f", "%.0f", "%.0f");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("姿态"))
        {
            gainTable("##attGains", "R", "P", "Y", g_cfg.tuneClAttKp, g_cfg.tuneClAttKi, g_cfg.tuneClAttKd,
                      10.0f, 5.0f, 5.0f, "%.2f", "%.2f", "%.2f");
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("角速度"))
        {
            gainTable("##rateGains", "R", "P", "Y", g_cfg.tuneClRateKp, g_cfg.tuneClRateKi, g_cfg.tuneClRateKd,
                      500.0f, 100.0f, 50.0f, "%.0f", "%.0f", "%.1f");
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (ImGui::Button("Reset closed loop", ImVec2(-1, 24)))
    {
        for (int k = 0; k < 3; ++k)
        {
            g_cfg.tuneClPosKp[k] = 1.0; g_cfg.tuneClPosKi[k] = 0.0; g_cfg.tuneClPosKd[k] = 0.0;
            g_cfg.tuneClVelKp[k] = 800.0; g_cfg.tuneClVelKi[k] = 100.0; g_cfg.tuneClVelKd[k] = 30.0;
            g_cfg.tuneClAttKp[k] = 2.0; g_cfg.tuneClAttKi[k] = 0.0; g_cfg.tuneClAttKd[k] = 0.0;
            g_cfg.tuneClRateKp[k] = 80.0; g_cfg.tuneClRateKi[k] = 80.0; g_cfg.tuneClRateKd[k] = 2.0;
        }
    }
    ImGui::EndDisabled();
}

// 绘制控制指令标签页，在联机时只读展示宿主指令并在脱机时提供滑块编辑与归零
static void DrawCommandTab()
{
    const bool linkOn = g_linkEnabled.load();
    ImGui::TextDisabled("COMMAND VALUES");
    ImGui::Separator();
    if (g_closedLoop.load())
        ImGui::TextDisabled("闭环中：这些值作为目标增量");
    struct Row { const char* key; const char* label; float lo, hi, step; };
    static const Row rows[] = {
        { "Motion.X", "X", -1.0f, 1.0f, 0.01f },
        { "Motion.Y", "Y", -1.0f, 1.0f, 0.01f },
        { "Motion.Z", "Z", -1.0f, 1.0f, 0.01f },
        { "Motion.RX", "RX", -1.0f, 1.0f, 0.01f },
        { "Motion.RY", "RY", -1.0f, 1.0f, 0.01f },
        { "Motion.RZ", "RZ", -1.0f, 1.0f, 0.01f },
        { "Motion.Angle", "Angle", -0.78f, 0.85f, 0.01f },
    };

    // 加锁保护 g_cmdValues 的并发读写，联机模式下只读显示否则允许拖拽修改
    std::lock_guard<std::mutex> lk(g_valMx);
    for (const Row& r : rows)
    {
        double v = 0.0;
        const auto it = g_cmdValues.find(r.key);
        if (it != g_cmdValues.end())
            v = it->second;
        ImGui::PushID(r.key);
        if (linkOn)
        {
            ImGui::Text("%-5s  %.3f", r.label, v);
        }
        else
        {
            ImGui::TextUnformatted(r.label);
            ImGui::SameLine(64.0f);
            ImGui::SetNextItemWidth(-1.0f);
            float f = (float)v;
            if (ImGui::DragFloat("##v", &f, r.step, r.lo, r.hi, "%.2f"))
                g_cmdValues[r.key] = (double)f;
        }
        ImGui::PopID();
    }

    if (!linkOn)
    {
        ImGui::Spacing();
        if (ImGui::Button("全部归零", ImVec2(-1.0f, 24.0f)))
            for (const Row& r : rows)
                g_cmdValues[r.key] = 0.0;
    }
}

// 绘制传感器遥测标签页，展示深度、温度及由机器人四元数换算的欧拉角姿态
static void DrawTelemetryTab()
{
    ImGui::TextDisabled("SENSORS");
    ImGui::Separator();
    double depth = 0.0, temp = 0.0;
    {
        const auto it = g_sensorValues.find("Sensor.Depth");
        if (it != g_sensorValues.end()) depth = it->second;
        const auto it2 = g_sensorValues.find("Sensor.Temperature");
        if (it2 != g_sensorValues.end()) temp = it2->second;
    }
    ImGui::Text("Depth  %.3f m", depth);
    ImGui::Text("Temp   %.2f", temp);
    {
        const int rb = mj_name2id(g_m, mjOBJ_BODY, "robot");
        if (rb >= 0)
        {
            // 将 MuJoCo 机身四元数 (w,x,y,z) 转换为 Roll/Pitch/Yaw 角度并限幅防 asin 越界
            const double* q = g_d->xquat + 4 * rb;
            const double roll = std::atan2(2.0 * (q[0] * q[1] + q[2] * q[3]), 1.0 - 2.0 * (q[1] * q[1] + q[2] * q[2]));
            const double pitch = std::asin(std::max(-1.0, std::min(1.0, 2.0 * (q[0] * q[2] - q[3] * q[1]))));
            const double yaw = std::atan2(2.0 * (q[0] * q[3] + q[1] * q[2]), 1.0 - 2.0 * (q[2] * q[2] + q[3] * q[3]));
            ImGui::Text("Roll %.1f  Pitch %.1f  Yaw %.1f", roll * 57.29578, pitch * 57.29578, yaw * 57.29578);
        }
    }}

// 绘制控制侧边栏内容，包含链路状态切换与闭环、指令、遥测标签页
static void DrawControlContent()
{
    const bool linkOn = g_linkEnabled.load();
    const bool host = g_peerConnected.load();
    ImGui::TextDisabled("CONTROL LINK");
    ImGui::Separator();
    ImGui::TextColored(host ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f) : ImVec4(1.0f, 0.72f, 0.3f, 1.0f),
        host ? "CONNECTED (host)" : (linkOn ? "WAIT (host)" : "DISCONNECTED (manual)"));
    ImGui::TextDisabled("%s 0.0.0.0:%d", g_uiTransport == 0 ? "UDP" : "TCP", g_uiPort);
    if (ImGui::Button(linkOn ? "断开链接" : "连接链接", ImVec2(-1.0f, 28.0f)))
    {
        g_linkEnabled = !linkOn;
        g_peerConnected = false;
        Log(linkOn ? "控制链接已断开（手动模式）" : "控制链接已连接（等待宿主帧）");
    }
    ImGui::TextDisabled("%s", linkOn ? "只读：值由宿主帧驱动，断开后可手动修改"
                                     : "可编辑：值直接作用于仿真，连接后由宿主接管");

    ImGui::Spacing();
    if (!ImGui::BeginTabBar("##controlTabs"))
        return;
    if (ImGui::BeginTabItem("闭环")) { DrawClosedLoopTab(); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("指令")) { DrawCommandTab(); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("遥测")) { DrawTelemetryTab(); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
}

static bool g_sidebarVisible = true;
static bool g_sidebarPageControl = false;

// 使用 ImDrawList 绘制左侧导航栏矢量图标
static void DrawRailIcon(int kind, ImVec2 center, float size, ImU32 color)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float s = size * 0.5f;
    if (kind == 0)
    {
        dl->AddCircle(center, s * 0.55f, color, 16, 1.6f);
        dl->AddCircleFilled(center, s * 0.22f, color, 12);
        for (int i = 0; i < 8; ++i)
        {
            const float a = (float)i * 3.14159265f / 4.0f;
            const ImVec2 p0(center.x + std::cos(a) * s * 0.72f, center.y + std::sin(a) * s * 0.72f);
            const ImVec2 p1(center.x + std::cos(a) * s, center.y + std::sin(a) * s);
            dl->AddLine(p0, p1, color, 2.0f);
        }
    }
    else if (kind == 1)
    {
        const ImVec2 a(center.x - s, center.y - s * 0.75f);
        const ImVec2 b(center.x + s, center.y + s * 0.75f);
        dl->AddRect(a, b, color, 2.0f, 0, 1.6f);
        dl->AddLine(ImVec2(a.x + 2, center.y + 2), ImVec2(b.x - 2, center.y + 2), color, 1.2f);
        dl->AddCircleFilled(ImVec2(center.x, center.y - 3), 2.2f, color);
    }
    else if (kind == 2)
    {
        for (int i = 0; i < 3; ++i)
        {
            const float y = center.y - s * 0.6f + i * s * 0.6f;
            dl->AddLine(ImVec2(center.x - s, y), ImVec2(center.x + s, y), color, 1.6f);
        }
    }
    else if (kind == 4)
    {
        for (int i = 0; i < 3; ++i)
        {
            const float y = center.y - s * 0.6f + i * s * 0.6f;
            dl->AddLine(ImVec2(center.x - s, y), ImVec2(center.x + s, y), color, 1.6f);
            const float kx = center.x + (i == 0 ? -s * 0.35f : (i == 1 ? s * 0.35f : -s * 0.1f));
            dl->AddCircleFilled(ImVec2(kx, y), 2.4f, color);
        }
    }
    else
    {
        dl->AddCircle(center, s * 0.95f, color, 20, 1.6f);
        dl->AddCircleFilled(ImVec2(center.x, center.y - s * 0.38f), 1.8f, color);
        dl->AddLine(ImVec2(center.x, center.y - s * 0.05f), ImVec2(center.x, center.y + s * 0.48f), color, 1.8f);
    }
}

// 绘制带悬停高亮、选中指示条与纹理回退的导航栏按钮
static bool RailButton(const char* id, int kind, bool active, const char* tip)
{
    ImGui::SetCursorPosX(8.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(40, 40));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active)
        dl->AddRectFilled(p, p + ImVec2(40, 40), IM_COL32(236, 158, 36, 55), 6.0f);
    if (hovered)
        dl->AddRectFilled(p, p + ImVec2(40, 40), IM_COL32(255, 255, 255, 14), 6.0f);
    if (active)
        dl->AddRectFilled(p + ImVec2(0, 8), p + ImVec2(3, 32), IM_COL32(236, 158, 36, 255), 2.0f);
    const ImU32 color = hovered || active ? IM_COL32(236, 158, 36, 255) : IM_COL32(150, 150, 150, 255);
    if (kind == 0 && g_gearTex)
    {
        ImGui::SetCursorScreenPos(p + ImVec2(6, 6));
        const ImVec4 tint = (hovered || active)
            ? ImVec4(0.925f, 0.620f, 0.141f, 1.0f)
            : ImVec4(0.62f, 0.62f, 0.62f, 1.0f);
        ImGui::Image((ImTextureID)(intptr_t)g_gearTex, ImVec2(28, 28),
            ImVec2(0, 0), ImVec2(1, 1), tint);
    }
    else
        DrawRailIcon(kind, p + ImVec2(20, 20), 18.0f, color);
    if (hovered)
        ImGui::SetTooltip("%s", tip);
    // 重置光标纵坐标以消除图标图像绘制偏移并保持按钮固定步进
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + 42.0f));
    return clicked;
}

// 绘制最左侧 56px 窄导航栏并切换设置与控制侧边栏页面
static void DrawRail()
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##rail", ImVec2(56.0f, 0.0f), false,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    ImGui::Dummy(ImVec2(56, 10));
    if (RailButton("Settings", 0, !g_sidebarPageControl && g_sidebarVisible, "Settings"))
    {
        if (!g_sidebarPageControl && g_sidebarVisible)
            g_sidebarVisible = false;
        else
        {
            g_sidebarPageControl = false;
            g_sidebarVisible = true;
        }
    }
    if (RailButton("Control", 4, g_sidebarPageControl && g_sidebarVisible, "Control (manual values)"))
    {
        if (g_sidebarPageControl && g_sidebarVisible)
            g_sidebarVisible = false;
        else
        {
            g_sidebarPageControl = true;
            g_sidebarVisible = true;
        }
    }

    ImGui::EndChild();
}

static void DrawTitleBar();

// ----------------------------------------------------------------------------
// 主界面布局与停靠区渲染
// ----------------------------------------------------------------------------
// 构建主窗口菜单栏、侧边栏与 DockSpace 停靠区域并调度面板绘制
static void DrawMainUi()
{
    if (!g_fullscreen) DrawTitleBar();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + (g_fullscreen ? 0.0f : kTitleBarHeight)));
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, vp->WorkSize.y - (g_fullscreen ? 0.0f : kTitleBarHeight)));
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
        ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoDocking;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##DockHost", nullptr, flags);
    ImGui::PopStyleVar(3);

    if (ImGui::BeginMenuBar())
    {
        if (ImGui::BeginMenu("File"))
        {
            if (ImGui::MenuItem("Save config"))
            {
                std::string err;
                if (SaveConfig(err)) g_uiMessage = "配置已保存";
                else g_uiMessage = err;
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Exit"))
                glfwSetWindowShouldClose(glfwGetCurrentContext(), GLFW_TRUE);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Simulation"))
        {
            if (ImGui::MenuItem(g_paused.load() ? "Resume" : "Pause", nullptr, false, g_simRunning))
                g_paused = !g_paused;
            if (ImGui::MenuItem("Reset"))
            {
                std::string err;
                if (StartSim(err)) g_uiMessage = "已重新加载";
                else g_uiMessage = err;
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Window"))
        {
            if (ImGui::MenuItem("Settings", nullptr, !g_sidebarPageControl && g_sidebarVisible))
            {
                g_sidebarPageControl = false;
                g_sidebarVisible = true;
            }
            if (ImGui::MenuItem("Control", nullptr, g_sidebarPageControl && g_sidebarVisible))
            {
                g_sidebarPageControl = true;
                g_sidebarVisible = true;
            }
            ImGui::MenuItem("Viewport", nullptr, true, true);
            ImGui::MenuItem("Log", nullptr, true, true);
            ImGui::Separator();
            if (ImGui::MenuItem("Fullscreen", "F11", g_fullscreen))
                ToggleFullscreen();
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    DrawRail();
    ImGui::SameLine(0, 0);

    if (g_sidebarVisible)
    {
        ImGui::BeginChild("##sidebar", ImVec2(270.0f, 0.0f), false, ImGuiWindowFlags_None);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 10));
        ImGui::BeginChild("##sidebody", ImVec2(0, 0), false, ImGuiWindowFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        if (g_sidebarPageControl)
            DrawControlContent();
        else
            DrawSettingsContent();
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::SameLine(0, 0);
    }

    ImGui::End();
    // 依据导航栏、侧边栏与标题栏占位计算 DockArea 剩余客户区矩形
    const ImGuiViewport* mv = ImGui::GetMainViewport();
    const float left = mv->WorkPos.x + 56.0f + (g_sidebarVisible ? 270.0f : 0.0f);
    const float top = mv->WorkPos.y + (g_fullscreen ? 0.0f : kTitleBarHeight) + 30.0f;
    const float w = mv->WorkSize.x - (left - mv->WorkPos.x);
    const float h = mv->WorkSize.y - (top - mv->WorkPos.y);
    ImGui::SetNextWindowPos(ImVec2(left, top));
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##dockarea", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    const ImGuiID dockId = ImGui::GetID("MainDockSpace");
    // 首次运行或布局缺失时重建 MainDockSpace 默认上下分栏节点
    if (ImGui::DockBuilderGetNode(dockId) == nullptr)
    {
        ImGui::DockBuilderRemoveNode(dockId);
        ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockId, ImVec2(std::max(1.0f, w), std::max(1.0f, h)));
        ImGuiID topNode = dockId;
        const ImGuiID bottomNode = ImGui::DockBuilderSplitNode(topNode, ImGuiDir_Down, 0.22f, nullptr, &topNode);
        ImGui::DockBuilderDockWindow("Viewport", topNode);
        ImGui::DockBuilderDockWindow("Log", bottomNode);
        ImGui::DockBuilderFinish(dockId);
    }
    ImGui::DockSpace(dockId, ImVec2(0, 0), ImGuiDockNodeFlags_None);
    ImGui::End();
    DrawViewportPanel();
    DrawLogPanel();
}

// ----------------------------------------------------------------------------
// 视口截图与网络辅助
// ----------------------------------------------------------------------------
// 从 OpenGL 后备缓冲区读取像素并按 PPM P6 格式写入文件
static void SaveScreenshotPpm(const std::string& path, int w, int h)
{
    if (w <= 0 || h <= 0) return;
    std::vector<unsigned char> pix((size_t)w * h * 3);
    // 设置 1 字节像素对齐以防止非 4 倍数宽度图像读取出现行偏移
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pix.data());
    FILE* f = nullptr;
    // 将 UTF-8 路径转为宽字符以配合 _wfopen_s 支持中文路径
    const std::wstring wpath = SimUtf8ToWide(path);
    if (wpath.empty() || _wfopen_s(&f, wpath.c_str(), L"wb") != 0 || !f) return;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    // OpenGL 帧缓冲原点在左下角，写入 PPM 时需自底向上翻转行序
    for (int y = h - 1; y >= 0; --y)
        std::fwrite(&pix[(size_t)y * w * 3], 1, (size_t)w * 3, f);
    std::fclose(f);
    Log("截图已保存: %s (%dx%d)", path.c_str(), w, h);
}

// 解析本机首个非回环 IPv4 地址，查询失败时回退 127.0.0.1
static std::string LocalIPv4()
{
    char host[256] = {};
    if (gethostname(host, sizeof(host)) != 0) return "127.0.0.1";
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0) return "127.0.0.1";
    std::string fallback = "127.0.0.1";
    for (addrinfo* p = res; p; p = p->ai_next)
    {
        char ip[64] = {};
        auto* sa = reinterpret_cast<sockaddr_in*>(p->ai_addr);
        if (inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip)))
        {
            const std::string s = ip;
            if (s != "127.0.0.1") { fallback = s; break; }
        }
    }
    freeaddrinfo(res);
    return fallback;
}

// ----------------------------------------------------------------------------
// HTTP MJPEG 视频推流服务
// ----------------------------------------------------------------------------
static std::mutex g_streamClientSockMx;
static std::vector<SOCKET> g_streamClientSockets;

// 循环调用 send 确保缓冲区全部字节完整写入目标套接字
static bool StreamSendAll(SOCKET s, const void* data, int size)
{
    const char* p = static_cast<const char*>(data);
    while (size > 0)
    {
        const int n = send(s, p, size, 0);
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}

// stb_image_write JPEG 编码回调，将编码字节追加到输出缓冲区
static void JpegWriteCb(void* ctx, void* data, int size)
{
    auto* out = static_cast<std::vector<unsigned char>*>(ctx);
    const auto* p = static_cast<const unsigned char*>(data);
    out->insert(out->end(), p, p + size);
}

// 翻转、裁剪缩放视口帧并编码为 JPEG，同步投递至 MJPEG 与 RTSP
static void PublishViewportFrame(const unsigned char* rgb, int w, int h)
{
    const bool mjpegWanted = g_streamRun.load() && g_streamClients.load() > 0;
    if ((!mjpegWanted && !g_rtspActive.load()) || w <= 0 || h <= 0) return;
    // 限流为约 33ms 一帧，避免高频编码与锁竞争拖慢渲染主循环
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count() < 33) return;
    last = now;

    // 将 OpenGL 底向上像素缓冲垂直翻转为常规顶向下行序
    std::vector<unsigned char> top((size_t)w * h * 3);
    for (int y = 0; y < h; ++y)
        std::memcpy(top.data() + (size_t)y * w * 3, rgb + (size_t)(h - 1 - y) * w * 3, (size_t)w * 3);

    constexpr int kOutW = 960;
    constexpr int kOutH = 540;
    std::vector<unsigned char> scaled((size_t)kOutW * kOutH * 3, 0);
    {
        // 按 960x540 目标宽高比居中裁剪原图后再做最近邻缩放
        const int cw = std::min(w, (int)std::lround((double)kOutW * h / kOutH));
        const int ch = std::min(h, (int)std::lround((double)kOutH * w / kOutW));
        const int ox = (w - cw) / 2;
        const int oy = (h - ch) / 2;
        for (int y = 0; y < kOutH; ++y)
        {
            const int sy = oy + y * ch / kOutH;
            for (int x = 0; x < kOutW; ++x)
            {
                const int sx = ox + x * cw / kOutW;
                std::memcpy(&scaled[((size_t)y * kOutW + x) * 3],
                    &top[((size_t)sy * w + sx) * 3], 3);
            }
        }
    }
    g_rtspFrameW = kOutW;
    g_rtspFrameH = kOutH;

    std::vector<unsigned char> jpg;
    if (!stbi_write_jpg_to_func(JpegWriteCb, &jpg, kOutW, kOutH, 3, scaled.data(), 55)) return;
    if (mjpegWanted)
    {
        // 持锁更新全局最新 JPEG 帧并递增序号以通知推流线程
        std::lock_guard<std::mutex> lk(g_jpegMx);
        g_jpegFrame = jpg;
        ++g_jpegSeq;
    }
    if (g_rtspActive.load()) PushRtspJpeg(jpg);
}

// 处理单个 HTTP 客户端连接，按请求路径返回预览页或持续推送 MJPEG 流
static void StreamClientThread(SOCKET s)
{
    {
        std::lock_guard<std::mutex> lk(g_streamClientSockMx);
        g_streamClientSockets.push_back(s);
    }
    // 退出前从全局活跃套接字列表注销、关闭句柄并递减客户端计数
    auto cleanup = [&]() {
        {
            std::lock_guard<std::mutex> lk(g_streamClientSockMx);
            g_streamClientSockets.erase(
                std::remove(g_streamClientSockets.begin(), g_streamClientSockets.end(), s),
                g_streamClientSockets.end());
        }
        closesocket(s);
        --g_streamClients;
    };

    // 设置 2000ms 收发超时防止异常客户端无限挂起推流线程
    int timeout = 2000;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    char req[2048] = {};
    const int n = recv(s, req, sizeof(req) - 1, 0);
    if (n <= 0) { cleanup(); return; }
    req[n] = 0;

    const bool mjpeg = std::strstr(req, "GET /stream.mjpg") != nullptr;
    if (!mjpeg)
    {
        const char* html =
            "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
            "Cache-Control: no-cache\r\nConnection: close\r\n\r\n"
            "<html><body style='margin:0;background:#111'>"
            "<img src='/stream.mjpg' style='width:100%;height:auto'>"
            "</body></html>";
        StreamSendAll(s, html, (int)std::strlen(html));
        cleanup();
        return;
    }

    const char* hdr =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace; boundary=frame\r\n"
        "Cache-Control: no-cache, no-store\r\n"
        "Connection: close\r\n\r\n";
    if (!StreamSendAll(s, hdr, (int)std::strlen(hdr)))
    {
        cleanup();
        return;
    }

    unsigned long long last = 0;
    while (g_streamRun.load())
    {
        // 对比原子帧序号避免重复发送同一帧，无新帧时短暂休眠让出 CPU
        if (g_jpegSeq.load() == last)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        std::vector<unsigned char> frame;
        // 锁内仅拷贝帧数据与序号，随后在锁外执行阻塞网络发送
        {
            std::lock_guard<std::mutex> lk(g_jpegMx);
            frame = g_jpegFrame;
            last = g_jpegSeq.load();
        }
        if (frame.empty()) continue;

        char part[160] = {};
        std::snprintf(part, sizeof(part),
            "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n", frame.size());
        if (!StreamSendAll(s, part, (int)std::strlen(part)) ||
            !StreamSendAll(s, frame.data(), (int)frame.size()) ||
            !StreamSendAll(s, "\r\n", 2))
            break;
    }
    cleanup();
}

// 后台循环接收推流监听套接字连接并为每个客户端分离独立服务线程
static void StreamAcceptLoop()
{
    while (g_streamRun.load())
    {
        sockaddr_in addr{};
        int len = sizeof(addr);
        SOCKET c = accept(g_streamListen, reinterpret_cast<sockaddr*>(&addr), &len);
        // 监听套接字处于非阻塞模式，无新连接时休眠 20ms 避免空转
        if (c == INVALID_SOCKET)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }
        ++g_streamClients;
        std::thread(StreamClientThread, c).detach();
    }
}

// 初始化 Winsock 并在 127.0.0.1 启动非阻塞 HTTP MJPEG 监听服务
static bool StartStreamServer()
{
    if (g_streamRun.load()) return true;
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    g_streamListen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_streamListen == INVALID_SOCKET) return false;
    BOOL yes = TRUE;
    setsockopt(g_streamListen, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    // 仅绑定本地回环地址以限制推流服务仅本机访问
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons((u_short)g_cfg.streamPort);
    if (bind(g_streamListen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(g_streamListen, 8) != 0)
    {
        closesocket(g_streamListen);
        g_streamListen = INVALID_SOCKET;
        Log("视频推流端口 %d 绑定失败", g_cfg.streamPort);
        return false;
    }
    // 设为非阻塞模式以便退出时 StreamAcceptLoop 及时响应停止标志
    u_long nonblock = 1;
    ioctlsocket(g_streamListen, FIONBIO, &nonblock);
    g_streamRun = true;
    g_streamThread = std::thread(StreamAcceptLoop);
    Log("视频推流: http://127.0.0.1:%d/stream.mjpg", g_cfg.streamPort);
    return true;
}

// 停止视频流服务线程并关闭所有客户端连接以等待工作线程退出
static void StopStreamServer()
{
    if (!g_streamRun.exchange(false)) return;
    if (g_streamListen != INVALID_SOCKET)
    {
        closesocket(g_streamListen);
        g_streamListen = INVALID_SOCKET;
    }
    if (g_streamThread.joinable()) g_streamThread.join();
    {
        // 在锁内对活跃客户端套接字执行 shutdown 以唤醒阻塞收发线程
        std::lock_guard<std::mutex> lk(g_streamClientSockMx);
        for (SOCKET s : g_streamClientSockets)
            shutdown(s, SD_BOTH);
    }
    // 循环等待客户端计数归零，超时上限约 1 秒以防阻塞退出
    for (int i = 0; i < 200 && g_streamClients.load() > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

// ----------------------------------------------------------------------------
// RTSP 推流与 GStreamer 管线
// ----------------------------------------------------------------------------
// RTSP 媒体配置回调，获取 appsrc 并注册卸载清理信号
static void OnRtspMediaConfigure(GstRTSPMediaFactory*, GstRTSPMedia* media, gpointer)
{
    GstElement* element = gst_rtsp_media_get_element(media);
    GstElement* src = element ? gst_bin_get_by_name(GST_BIN(element), "src") : nullptr;
    if (element) gst_object_unref(element);
    {
        std::lock_guard<std::mutex> lk(g_rtspMx);
        if (g_rtspAppSrc) gst_object_unref(g_rtspAppSrc);
        g_rtspAppSrc = src;
        g_rtspActive = (src != nullptr);
    }
    // 媒体管线卸载时在互斥锁内释放 appsrc 引用并置空状态
    g_signal_connect(media, "unprepared", G_CALLBACK(+[](GstRTSPMedia*, gpointer)
    {
        std::lock_guard<std::mutex> lk(g_rtspMx);
        if (g_rtspAppSrc) { gst_object_unref(g_rtspAppSrc); g_rtspAppSrc = nullptr; }
        g_rtspActive = false;
    }), nullptr);
}

// 向 GStreamer RTSP 管线的 appsrc 推送单帧 JPEG 数据
static void PushRtspJpeg(const std::vector<unsigned char>& jpg)
{
    GstElement* src = nullptr;
    {
        // 仅在锁内增加 appsrc 引用计数，避免持锁推送缓冲区引发死锁
        std::lock_guard<std::mutex> lk(g_rtspMx);
        if (g_rtspAppSrc) src = GST_ELEMENT(gst_object_ref(g_rtspAppSrc));
    }
    if (!src) return;
    GstBuffer* buf = gst_buffer_new_allocate(nullptr, jpg.size(), nullptr);
    if (buf)
    {
        gst_buffer_fill(buf, 0, jpg.data(), jpg.size());
        GstFlowReturn ret = GST_FLOW_OK;
        g_signal_emit_by_name(src, "push-buffer", buf, &ret);
        gst_buffer_unref(buf);
    }
    gst_object_unref(src);
}

// 初始化 GStreamer 并启动本地 RTSP H.264 推流服务
static bool StartRtspServer()
{
    if (g_rtspRunning) return true;
    if (!gst_init_check(nullptr, nullptr, nullptr))
    {
        Log("GStreamer 初始化失败，RTSP 推流未启动");
        return false;
    }

    GstRTSPServer* server = gst_rtsp_server_new();
    if (!server) return false;
    char service[16] = {};
    std::snprintf(service, sizeof(service), "%d", g_cfg.rtspPort);
    gst_rtsp_server_set_service(server, service);
    gst_rtsp_server_set_address(server, "127.0.0.1");

    GstRTSPMountPoints* mounts = gst_rtsp_server_get_mount_points(server);
    auto addFactory = [&](const char* path)
    {
        GstRTSPMediaFactory* factory = gst_rtsp_media_factory_new();
        // 构建实时 JPEG 解码转 I420 并由 openh264enc 编码推流的漏斗管线
        gst_rtsp_media_factory_set_launch(factory,
            "( appsrc name=src is-live=true do-timestamp=true format=time "
            "caps=image/jpeg,framerate=30/1 "
            "! jpegparse ! jpegdec ! videoconvert "
            "! queue max-size-buffers=2 leaky=downstream "
            "! video/x-raw,format=I420,framerate=30/1 "
            "! openh264enc bitrate=4000000 complexity=low "
            "! queue max-size-buffers=4 leaky=downstream "
            "! rtph264pay name=pay0 pt=96 )");
        gst_rtsp_media_factory_set_shared(factory, TRUE);
        g_signal_connect(factory, "media-configure", G_CALLBACK(OnRtspMediaConfigure), nullptr);
        gst_rtsp_mount_points_add_factory(mounts, path, factory);
    };
    addFactory("/rov");
    addFactory("/main.264");
    g_object_unref(mounts);

    // 使用独立 GMainContext 与工作线程运行主循环，避免阻塞 UI
    g_rtspContext = g_main_context_new();
    g_rtspLoop = g_main_loop_new(g_rtspContext, FALSE);
    const guint attachId = gst_rtsp_server_attach(server, g_rtspContext);
    Log("RTSP attach id=%u", attachId);
    if (!attachId)
    {
        Log("RTSP 端口 %d 绑定失败", g_cfg.rtspPort);
        g_main_loop_unref(g_rtspLoop); g_rtspLoop = nullptr;
        g_main_context_unref(g_rtspContext); g_rtspContext = nullptr;
        gst_object_unref(server);
        return false;
    }
    g_rtspServer = server;
    g_rtspRunning = true;
    g_rtspThread = std::thread([ctx = g_rtspContext, loop = g_rtspLoop]
    {
        Log("RTSP loop start");
        g_main_context_push_thread_default(ctx);
        g_main_loop_run(loop);
        Log("RTSP loop end");
        g_main_context_pop_thread_default(ctx);
    });
    Log("RTSP 推流: rtsp://127.0.0.1:%d/rov (或 /main.264)", g_cfg.rtspPort);
    return true;
}

// 终止 RTSP 主循环线程并按序释放 GStreamer 与 GLib 资源
static void StopRtspServer()
{
    if (!g_rtspRunning) return;
    g_rtspRunning = false;
    if (g_rtspLoop) g_main_loop_quit(g_rtspLoop);
    if (g_rtspThread.joinable()) g_rtspThread.join();
    {
        // 需先退出循环并 join 线程后再按逆序清理 appsrc 与 server
        std::lock_guard<std::mutex> lk(g_rtspMx);
        if (g_rtspAppSrc) { gst_object_unref(g_rtspAppSrc); g_rtspAppSrc = nullptr; }
    }
    if (g_rtspServer) { gst_object_unref(g_rtspServer); g_rtspServer = nullptr; }
    if (g_rtspLoop) { g_main_loop_unref(g_rtspLoop); g_rtspLoop = nullptr; }
    if (g_rtspContext) { g_main_context_unref(g_rtspContext); g_rtspContext = nullptr; }
}

// ----------------------------------------------------------------------------
// 无边框窗口控制与自定义标题栏
// ----------------------------------------------------------------------------
// 切换窗口最大化与还原状态，处于全屏时先委托切换全屏
static void ToggleMaximize()
{
    if (!g_mainHwnd) return;
    if (g_fullscreen) { ToggleFullscreen(); return; }
    ShowWindow(g_mainHwnd, IsZoomed(g_mainHwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

// 在置顶无边框全屏与普通窗口之间切换并保存还原区域
static void ToggleFullscreen()
{
    if (!g_mainHwnd) return;
    if (!g_fullscreen)
    {
        GetWindowRect(g_mainHwnd, &g_savedWindowRect);
        HMONITOR mon = MonitorFromWindow(g_mainHwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoA(mon, &mi);
        SetWindowPos(g_mainHwnd, HWND_TOPMOST,
            mi.rcMonitor.left, mi.rcMonitor.top,
            mi.rcMonitor.right - mi.rcMonitor.left,
            mi.rcMonitor.bottom - mi.rcMonitor.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = true;
    }
    else
    {
        SetWindowPos(g_mainHwnd, HWND_NOTOPMOST,
            g_savedWindowRect.left, g_savedWindowRect.top,
            g_savedWindowRect.right - g_savedWindowRect.left,
            g_savedWindowRect.bottom - g_savedWindowRect.top,
            SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        g_fullscreen = false;
    }
}

// 自定义 Win32 窗口过程，处理无边框窗口四周 6px 边缘缩放命中
static LRESULT CALLBACK BorderlessWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_NCHITTEST)
    {
        // 将坐标字强转为有符号 short 再转 LONG，兼容多屏负坐标
        POINT pt{ (LONG)(short)LOWORD(lp), (LONG)(short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        const int border = 6;
        const bool left = pt.x < border;
        const bool right = pt.x >= rc.right - border;
        const bool top = pt.y < border;
        const bool bottom = pt.y >= rc.bottom - border;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
    }
    return CallWindowProc(g_oldWndProc, hwnd, msg, wp, lp);
}

// 加载标题栏与设置按钮 PNG 图标并上传为 OpenGL 纹理
static void LoadTitleIcon()
{
    auto load = [](const fs::path& path, GLuint& tex, int* w, int* h)
    {
        std::ifstream fin(path, std::ios::binary);
        if (!fin) return;
        const std::vector<unsigned char> bytes(
            (std::istreambuf_iterator<char>(fin)), std::istreambuf_iterator<char>());
        if (bytes.empty()) return;
        int comp = 0;
        unsigned char* data = stbi_load_from_memory(
            bytes.data(), (int)bytes.size(), w, h, &comp, 4);
        if (!data) return;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, *w, *h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        stbi_image_free(data);
    };
    const fs::path dir = SimPath(g_uiConfigPath).parent_path() / L"asset" / L"icons";
    int gw = 0, gh = 0;
    load(dir / L"rov_simulator_icon.png", g_iconTex, &g_iconW, &g_iconH);
    load(dir / L"codicon_settings_gear.png", g_gearTex, &gw, &gh);
}

// 绘制标题栏最小化、最大化/还原或关闭矢量按钮并检测点击
static bool TitleButton(const char* id, ImVec2 pos, int kind)
{
    ImGui::SetCursorScreenPos(pos);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(46, kTitleBarHeight));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered)
        dl->AddRectFilled(pos, pos + ImVec2(46, kTitleBarHeight),
            kind == 2 ? IM_COL32(196, 43, 28, 255) : IM_COL32(255, 255, 255, 18));
    const ImU32 col = IM_COL32(205, 205, 205, 255);
    const ImVec2 c = pos + ImVec2(23, kTitleBarHeight * 0.5f);
    if (kind == 0)
        dl->AddLine(c + ImVec2(-6, 4), c + ImVec2(6, 4), col, 1.4f);
    else if (kind == 1)
    {
        if (glfwGetWindowAttrib(g_mainWin, GLFW_MAXIMIZED))
        {
            dl->AddRect(c + ImVec2(-7, -6), c + ImVec2(4, 5), col, 0, 0, 1.3f);
            dl->AddRect(c + ImVec2(-4, -3), c + ImVec2(7, 8), col, 0, 0, 1.3f);
        }
        else
            dl->AddRect(c + ImVec2(-6, -6), c + ImVec2(6, 6), col, 0, 0, 1.3f);
    }
    else
        dl->AddLine(c + ImVec2(-6, -6), c + ImVec2(6, 6), col, 1.5f),
        dl->AddLine(c + ImVec2(6, -6), c + ImVec2(-6, 6), col, 1.5f);
    return clicked;
}

// 绘制全屏外的主窗口自定义标题栏，支持左键拖拽与窗口控制
static void DrawTitleBar()
{
    if (g_fullscreen) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(vp->WorkSize.x, kTitleBarHeight));
    ImGui::SetNextWindowViewport(vp->ID);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##ROVTitle", nullptr, flags);
    ImGui::PopStyleVar(3);

    const float w = ImGui::GetWindowWidth();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = vp->WorkPos;
    dl->AddRectFilled(origin, origin + ImVec2(w, kTitleBarHeight), IM_COL32(21, 21, 21, 255));
    dl->AddLine(origin + ImVec2(0, kTitleBarHeight - 1), origin + ImVec2(w, kTitleBarHeight - 1),
        IM_COL32(10, 10, 10, 255), 1.0f);

    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("##title_drag", ImVec2(w - 46.0f * 3.0f, kTitleBarHeight));
    // 左键按下标题空白区时释放捕获并转发 HTCAPTION 触发系统拖拽
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
    {
        ReleaseCapture();
        SendMessageA(g_mainHwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    }

    const float textW = ImGui::CalcTextSize("ROV Simulator").x;
    const float total = 26.0f + 8.0f + textW;
    float x = origin.x + (w - total) * 0.5f;
    if (g_iconTex)
    {
        ImGui::SetCursorScreenPos(ImVec2(x, origin.y + 7));
        ImGui::Image((ImTextureID)(intptr_t)g_iconTex, ImVec2(26, 26));
    }
    else
    {
        dl->AddRectFilled(ImVec2(x, origin.y + 7), ImVec2(x + 26, origin.y + 33),
            IM_COL32(236, 158, 36, 255), 5.0f);
    }
    x += 26.0f + 8.0f;
    ImGui::SetCursorScreenPos(ImVec2(x, origin.y + (kTitleBarHeight - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::TextUnformatted("ROV Simulator");

    const float bx = origin.x + w - 46.0f * 3.0f;
    if (TitleButton("##min", ImVec2(bx, origin.y), 0)) glfwIconifyWindow(g_mainWin);
    if (TitleButton("##max", ImVec2(bx + 46.0f, origin.y), 1)) ToggleMaximize();
    if (TitleButton("##close", ImVec2(bx + 92.0f, origin.y), 2)) glfwSetWindowShouldClose(g_mainWin, GLFW_TRUE);

    ImGui::End();
}

// ----------------------------------------------------------------------------
// GUI 应用生命周期与主渲染循环
// ----------------------------------------------------------------------------
// 初始化 GLFW、Win32 钩子、ImGui 与推流服务并运行主渲染循环
static int RunApp()
{
    if (!glfwInit())
    {
        Log("glfwInit 失败");
        return 2;
    }
    glfwWindowHint(GLFW_DECORATED, GLFW_FALSE);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    GLFWwindow* win = glfwCreateWindow(g_cfg.width, g_cfg.height, "ROV Simulator", nullptr, nullptr);
    if (!win)
    {
        Log("创建窗口失败");
        glfwTerminate();
        return 2;
    }
    g_mainWin = win;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    int mx = 0, my = 0, mw = 0, mh = 0;
    glfwGetMonitorWorkarea(monitor, &mx, &my, &mw, &mh);
    glfwSetWindowPos(win, mx + (mw - g_cfg.width) / 2, my + (mh - g_cfg.height) / 2);
    glfwSetWindowSizeLimits(win, 860, 600, GLFW_DONT_CARE, GLFW_DONT_CARE);

    if (HWND hwnd = glfwGetWin32Window(win))
    {
        g_mainHwnd = hwnd;
        // 子类化 Win32 窗口过程以接管无边框窗口边框拖拽命中测试
        g_oldWndProc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)BorderlessWndProc);
        HICON icon = (HICON)LoadImageA(GetModuleHandleA(nullptr), MAKEINTRESOURCEA(IDI_APPICON),
            IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
        if (icon)
        {
            SendMessageA(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
            SendMessageA(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
        }
    }
    glfwMakeContextCurrent(win);
    LoadTitleIcon();
    glfwSwapInterval(1);
    glfwSetKeyCallback(win, KeyCB);
    glfwSetMouseButtonCallback(win, ButtonCB);
    glfwSetCursorPosCallback(win, CursorCB);
    glfwSetScrollCallback(win, ScrollCB);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    {
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        // 优先加载微软雅黑全中文字符集，失败时回退至 ImGui 默认字体
        if (!io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msyh.ttc", 18.0f,
                nullptr, io.Fonts->GetGlyphRangesChineseFull()))
            io.Fonts->AddFontDefault();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 8.0f;
        style.FrameRounding = 4.0f;
        style.GrabRounding = 4.0f;
        style.WindowPadding = ImVec2(14, 14);
        style.ItemSpacing = ImVec2(8, 8);
    }
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    StartStreamServer();
    StartRtspServer();

    {
        std::string err;
        if (!StartSim(err))
            Log("自动启动失败: %s", err.c_str());
    }

    glfwGetCursorPos(win, &g_lastX, &g_lastY);
    double last = glfwGetTime();
    double acc = 0.0;
    int frames = 0;
    double fpsT = last;

    while (!glfwWindowShouldClose(win))
    {
        glfwPollEvents();
        // 每帧非阻塞轮询默认 GMainContext 以派发待处理的 GLib 事件
        if (g_main_context_pending(nullptr))
            g_main_context_iteration(nullptr, FALSE);
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const double now = glfwGetTime();
        double dt = now - last;
        last = now;
        if (dt > 0.1) dt = 0.1;

        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(win, &fbw, &fbh);
        glViewport(0, 0, fbw, fbh);
        glClearColor(0.09f, 0.10f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        if (g_simRunning && g_m && g_d && !g_paused.load())
        {
            // 累加帧时间并钳制单帧最多步进 50 个物理步以防卡顿雪崩
            acc += dt;
            int steps = 0;
            const double ts = g_m->opt.timestep;
            while (acc >= ts && steps < 50) { StepOnce(); acc -= ts; ++steps; }
        }

        DrawMainUi();
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        ++g_frameNo;
        // 启用截图参数时在第 45 帧导出 PPM 图像并自动关闭窗口
        if (!g_screenshotPath.empty() && g_frameNo == 45)
        {
            SaveScreenshotPpm(g_screenshotPath, fbw, fbh);
            glfwSetWindowShouldClose(win, GLFW_TRUE);
        }

        glfwSwapBuffers(win);

        ++frames;
        if (now - fpsT >= 0.5)
        {
            g_fps = (float)(frames / (now - fpsT));
            frames = 0;
            fpsT = now;
        }
    }

    // 按推流服务、仿真核心、ImGui 后端与 GLFW 的逆序释放资源
    StopRtspServer();
    StopStreamServer();
    StopSim();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}

// ----------------------------------------------------------------------------
// 无头仿真循环与程序入口
// ----------------------------------------------------------------------------
// 按配置的物理频率定周期推进仿真步进直至退出标志置位
static int RunHeadless()
{
    const auto period = std::chrono::microseconds((long long)(1000000.0 / std::max(1.0, g_cfg.physicsHz)));
    auto next = std::chrono::steady_clock::now();
    while (g_run.load())
    {
        StepOnce();
        next += period;
        std::this_thread::sleep_until(next);
    }
    return 0;
}

static BOOL WINAPI CtrlHandler(DWORD)
{
    g_run = false;
    return TRUE;
}

// 解析命令行参数并根据无头或桌面模式加载配置与启动仿真
int main(int argc, char** argv)
{
    std::string configPath;
    bool forceHeadless = false;
    int forceW = 0, forceH = 0;
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--config" && i + 1 < argc) configPath = argv[++i];
        else if (a == "--headless") forceHeadless = true;
        else if (a == "--screenshot" && i + 1 < argc) g_screenshotPath = argv[++i];
        else if (a == "--size" && i + 1 < argc) std::sscanf(argv[++i], "%dx%d", &forceW, &forceH);
        else if (a == "--verbose") g_verbose = true;
        else if (a == "--help") { std::printf("rov_simulator [--config <yaml>] [--headless] [--autostart] [--size WxH]\n"); return 0; }
    }
    if (configPath.empty())
        configPath = DefaultConfigPath();

    std::string err;

    if (forceHeadless)
    {
        if (!LoadConfig(configPath, err)) { Log("%s", err.c_str()); return 2; }
        if (!BuildHardcodedProtocol(err)) { Log("%s", err.c_str()); return 2; }
        if (!LoadModel(err)) { Log("%s", err.c_str()); return 2; }
        if (!ResolveBindings(err)) { Log("%s", err.c_str()); return 2; }
        if (!OpenSocket(err)) { Log("%s", err.c_str()); return 2; }
        g_run = true;
        std::thread net(NetLoop);
        SetConsoleCtrlHandler(CtrlHandler, TRUE);
        const int rc = RunHeadless();
        g_run = false;
        if (net.joinable()) net.join();
        if (g_sock != INVALID_SOCKET) { closesocket(g_sock); WSACleanup(); }
        if (g_d) mj_deleteData(g_d);
        if (g_m) mj_deleteModel(g_m);
        return rc;
    }

    // 桌面 GUI 模式下隐藏默认控制台窗口，仅保留图形界面
    if (HWND console = GetConsoleWindow())
        ShowWindow(console, SW_HIDE);
    g_uiConfigPath = configPath;
    Log("ROV Simulator starting, config=%s", SimPathUtf8(SimPath(configPath).filename()).c_str());
    if (fs::is_regular_file(SimPath(configPath)))
    {
        if (!LoadConfig(configPath, err))
            g_uiMessage = err;
    }
    else
    {
        g_uiMessage = "未找到配置，已使用默认值；可修改后 Save config";
    }

    if (forceW > 0 && forceH > 0)
    {
        g_cfg.width = forceW;
        g_cfg.height = forceH;
    }

    // 基于配置文件所在目录解析模型相对路径并统一转换为 UTF-8
    g_cfg.model = SimPathUtf8(
        (SimPath(configPath).parent_path() / L"asset" / L"Robot" / L"scene.xml").lexically_normal());
    std::snprintf(g_uiModel, sizeof(g_uiModel), "asset/Robot/scene.xml");
    std::snprintf(g_uiHost, sizeof(g_uiHost), "%s", g_cfg.bindHost.c_str());
    g_uiPort = g_cfg.port;
    g_uiTransport = (g_cfg.transport == "tcp") ? 1 : 0;
    g_uiPhysHz = (float)g_cfg.physicsHz;
    g_uiRxHz = (float)g_cfg.rxHz;

    return RunApp();
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    return main(__argc, __argv);
}
