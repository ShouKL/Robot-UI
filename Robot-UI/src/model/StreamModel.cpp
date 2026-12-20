// ============================================================================
// File   : Robot-UI/src/model/StreamModel.cpp
// Module : Model / Stream
// Brief  : 实现 GStreamer 流初始化、管线构建与流配置持久化
// Details:
//   - EnsureGstInit 配置本地插件与注册表路径并初始化 GStreamer
//   - LiveStream 实现 RTSP URL 解析、解码器选择与管线串构建
//   - LiveStreamManager 与 SaveStreamFile 维护设备列表及 YAML 导出
// ============================================================================
#include "model/StreamModel.h"
#include "core/StringUtil.h"
#include "runtime/bus/RuntimeMode.h"

#include "platform/AtomicFile.h"
#include "platform/FileService.h"
#include "Walnut/Core/Log.h"

#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#define NOMINMAX
#include <windows.h>

namespace fs = std::filesystem;

namespace
{
    void SetName(char* dst, size_t size, const std::string& src)
    {
        std::snprintf(dst, size, "%s", src.c_str());
    }
}
#include "Walnut/Image.h"
static bool s_gst_available = false;

// ----------------------------------------------------------------------------
// GStreamer 全局初始化
// ----------------------------------------------------------------------------
// 按需完成 GStreamer 全局初始化并优先配置本地插件与注册表路径
static void EnsureGstInit()
{
    static bool s_inited = false;
    if (s_inited) return;
    s_inited = true;
    WL_INFO_TAG("GSTREAMER", "Initializing GStreamer...");
    // 禁用注册表 fork 扫描以适配 Windows 进程模型
    _putenv_s("GST_REGISTRY_FORK_DISABLE", "1");
    _putenv_s("GST_PLUGIN_SCANNER", "gst-plugin-scanner");
    {
        const std::string exeDir = FileService::ExeDir();
        if (!exeDir.empty())
        {
            const std::string localPluginPath = exeDir + "\\gstreamer-1.0";
            std::error_code ec;
            if (fs::is_directory(rui::Utf8Path(localPluginPath), ec))
            {
                // 存在随包插件目录时通过宽字符环境变量指定本地插件与注册表
                _wputenv_s(L"GST_PLUGIN_PATH", rui::Utf8ToWide(localPluginPath).c_str());
                WL_INFO_TAG("GSTREAMER", "Using local plugins: {}", localPluginPath);
                const std::string localRegPath = exeDir + "\\gstreamer-1.0\\registry.x86_64.bin";
                _wputenv_s(L"GST_REGISTRY", rui::Utf8ToWide(localRegPath).c_str());
                WL_INFO_TAG("GSTREAMER", "Using local registry: {}", localRegPath);
            }
        }
    }
    WL_INFO_TAG("GSTREAMER", "Calling gst_init_check...");
    GError* gstErr = nullptr;
    if (!gst_init_check(nullptr, nullptr, &gstErr))
    {
        WL_ERROR_TAG("GSTREAMER", "gst_init failed: {}", gstErr ? gstErr->message : "unknown");
        if (gstErr) g_error_free(gstErr);
        return;
    }
    WL_INFO_TAG("GSTREAMER", "GStreamer initialized successfully");
    s_gst_available = true;
}

bool IsGstAvailable() { return s_gst_available; }

// ----------------------------------------------------------------------------
// LiveStream 生命周期与拷贝语义
// ----------------------------------------------------------------------------
// 构造流对象时确保 GStreamer 已完成全局初始化
LiveStream::LiveStream()
{
    EnsureGstInit();
}
// 析构时先停止连接线程再限时关闭底层流资源
LiveStream::~LiveStream()
{
    // 必须先停止连接线程再关闭管线以避免后台线程竞争访问
    StopConnectThread();
    CloseInternal(5 * GST_SECOND);
}
void LiveStream::SetError(const std::string& msg)
{
    std::lock_guard<std::mutex> lock(m_errorMutex);
    m_lastErrorMsg = msg;
}
std::string LiveStream::GetLastErrorMsg() const
{
    std::lock_guard<std::mutex> lock(m_errorMutex);
    return m_lastErrorMsg;
}
// 拷贝流配置参数并将新对象的推流状态重置为未连接
LiveStream::LiveStream(const LiveStream& other)
{
    id = other.id;
    // 新拷贝实例不继承原连接句柄与推流活跃状态
    isStreaming = false;
    isSelected = other.isSelected;
    strncpy_s(name, other.name, sizeof(name) - 1);
    strncpy_s(url, other.url, sizeof(url) - 1);
    strncpy_s(ip, other.ip, sizeof(ip) - 1);
    strncpy_s(user, other.user, sizeof(user) - 1);
    strncpy_s(pass, other.pass, sizeof(pass) - 1);
    port = other.port;
    brand = other.brand;
    channel = other.channel;
    codec = other.codec;
    streamType = other.streamType;
    protocol = other.protocol;
    strncpy_s(customPath, other.customPath, sizeof(customPath) - 1);
    latency = other.latency;
    retry = other.retry;
    udpBufferSize = other.udpBufferSize;
    timeout = other.timeout;
    dropOnLatency = other.dropOnLatency;
    ntpSync = other.ntpSync;
    bufferMode = other.bufferMode;
    decoder = other.decoder;
    cpuThreads = other.cpuThreads;
    syncToClock = other.syncToClock;
    maxBuffers = other.maxBuffers;
    lowLatencyMode = other.lowLatencyMode;
    useBGRA = other.useBGRA;
autoHardwareFallback = other.autoHardwareFallback;
    props = other.props;
pipelineOverride = other.pipelineOverride;
}
// 赋值前先关闭当前活跃流再复制源对象的配置参数
LiveStream& LiveStream::operator=(const LiveStream& other)
{
    if (this == &other) return *this;
    // 自赋值保护后先释放既有流资源再覆盖配置字段
    Close();
    id = other.id;
    isStreaming = false;
    isSelected = other.isSelected;
    strncpy_s(name, other.name, sizeof(name) - 1);
    strncpy_s(url, other.url, sizeof(url) - 1);
    strncpy_s(ip, other.ip, sizeof(ip) - 1);
    strncpy_s(user, other.user, sizeof(user) - 1);
    strncpy_s(pass, other.pass, sizeof(pass) - 1);
    port = other.port;
    brand = other.brand;
    channel = other.channel;
    codec = other.codec;
    streamType = other.streamType;
    protocol = other.protocol;
    strncpy_s(customPath, other.customPath, sizeof(customPath) - 1);
    latency = other.latency;
    retry = other.retry;
    udpBufferSize = other.udpBufferSize;
    timeout = other.timeout;
    dropOnLatency = other.dropOnLatency;
    ntpSync = other.ntpSync;
    bufferMode = other.bufferMode;
    decoder = other.decoder;
    cpuThreads = other.cpuThreads;
    syncToClock = other.syncToClock;
    maxBuffers = other.maxBuffers;
    lowLatencyMode = other.lowLatencyMode;
    useBGRA = other.useBGRA;
autoHardwareFallback = other.autoHardwareFallback;
    props = other.props;
pipelineOverride = other.pipelineOverride;
    return *this;
}
LiveStream::LiveStream(LiveStream&& other)
    : LiveStream()
{
    *this = static_cast<const LiveStream&>(other);
}
LiveStream& LiveStream::operator=(LiveStream&& other)
{
    if (this == &other) return *this;
    return operator=(static_cast<const LiveStream&>(other));
}
static std::string GetCodecUrlStr(const LiveStream& stream) {
    switch (stream.codec) {
    case CodecType::H265:       return "h265";
    case CodecType::H265_PLUS:  return "h265+";
    default:                    return "h264";
    }
}
static std::string GetCodecPipelineStr(const LiveStream& stream) {
    switch (stream.codec) {
    case CodecType::H265:
    case CodecType::H265_PLUS:  return "h265";
    default:                    return "h264";
    }
}

// ----------------------------------------------------------------------------
// RTSP 与解码管线构建
// ----------------------------------------------------------------------------
// 按相机品牌规则或自定义占位符模板拼接 RTSP 请求路径
static std::string BuildRTSPSrcPath(const LiveStream& stream, const std::string& codecStr) {
    if (stream.brand == CameraBrand::HIKVISION) {
        return "/" + codecStr + "/ch" + std::to_string(stream.channel) + "/" +
            (stream.streamType == StreamType::Main ? "main" : "sub") + "/av_stream";
    }
    else if (stream.brand == CameraBrand::DAHUA) {
        return "/cam/realmonitor?channel=" + std::to_string(stream.channel) +
            "&subtype=" + (stream.streamType == StreamType::Main ? "0" : "1");
    }
    else {
        std::string path = stream.customPath;
        size_t pos;
        while ((pos = path.find("{codec}")) != std::string::npos) path.replace(pos, 7, codecStr);
        while ((pos = path.find("{channel}")) != std::string::npos) path.replace(pos, 9, std::to_string(stream.channel));
        while ((pos = path.find("{streamType}")) != std::string::npos) path.replace(pos, 12, (stream.streamType == StreamType::Main ? "main" : "sub"));
        return path;
    }
}
static std::string QuotePropValue(const std::string& v);
// 汇总传输协议、延迟与缓冲等 rtspsrc 元素属性字符串
static std::string BuildRTSPSrcProperties(const LiveStream& stream) {
    std::stringstream ss;
    auto adv = [&](const char* key) -> std::string {
        const auto it = stream.props.find(std::string("rtspsrc.") + key);
        return it == stream.props.end() ? std::string() : it->second;
        };
    auto has = [&](const char* key) {
        return stream.props.find(std::string("rtspsrc.") + key) != stream.props.end();
        };
    auto put = [&](const char* key, const std::string& value) {
        if (!value.empty())
            ss << " " << key << "=" << value;
        };
    put("protocols", adv("protocols").empty()
        ? (stream.protocol == TransportProto::TCP ? std::string("tcp") : std::string("udp"))
        : adv("protocols"));
    put("latency", adv("latency").empty() ? std::to_string(stream.latency) : adv("latency"));
    if (has("buffer-mode") || stream.bufferMode != BufferMode::AUTO)
        put("buffer-mode", has("buffer-mode") ? adv("buffer-mode") : std::to_string((int)stream.bufferMode));
    if (has("drop-on-latency") || stream.dropOnLatency)
        put("drop-on-latency", has("drop-on-latency") ? adv("drop-on-latency") : std::string("true"));
    if (has("timeout"))
        put("timeout", adv("timeout"));
    // UDP 模式下默认将超时置零以避免无包重连阻塞
    else if (stream.protocol == TransportProto::UDP)
        put("timeout", "0");
    else if (stream.timeout != 5000000)
        put("timeout", std::to_string(stream.timeout));
    if (has("udp-buffer-size") || stream.udpBufferSize > 0)
        put("udp-buffer-size", has("udp-buffer-size") ? adv("udp-buffer-size") : std::to_string(stream.udpBufferSize));
    if (has("ntp-sync") || stream.ntpSync)
        put("ntp-sync", has("ntp-sync") ? adv("ntp-sync") : std::string("true"));
    static const std::set<std::string> known = {
        "protocols", "latency", "buffer-mode", "drop-on-latency",
        "timeout", "udp-buffer-size", "ntp-sync" };
    // 透传未在预设白名单内的 rtspsrc 扩展属性并转义
    for (const auto& kv : stream.props)
    {
        const std::string prefix = "rtspsrc.";
        if (kv.first.rfind(prefix, 0) != 0)
            continue;
        if (known.count(kv.first.substr(prefix.size())))
            continue;
        ss << " " << kv.first.substr(prefix.size()) << "=" << QuotePropValue(kv.second);
    }
    return ss.str();
}
// 提取指定 GStreamer 工厂前缀的扩展属性键值对并转义
static std::string ExtraProps(const LiveStream& stream, const std::string& factory,
    const std::set<std::string>& skip = {}) {
    std::string out;
    const std::string prefix = factory + ".";
    for (const auto& kv : stream.props)
    {
        if (kv.first.rfind(prefix, 0) != 0)
            continue;
        const std::string key = kv.first.substr(prefix.size());
        if (skip.count(key))
            continue;
        out += " " + key + "=" + QuotePropValue(kv.second);
    }
    return out;
}
static std::string DecoderCodecStr(CodecType codec)
{
    return (codec == CodecType::H265 || codec == CodecType::H265_PLUS) ? "h265" : "h264";
}
// 检查当前 GStreamer 环境是否注册了指定插件工厂
static bool HasFactory(const std::string& name)
{
    if (!gst_is_initialized())
        return false;
    GstElementFactory* f = gst_element_factory_find(name.c_str());
    if (!f)
        return false;
    // gst_element_factory_find 返回引用需显式 unref 释放
    gst_object_unref(f);
    return true;
}
// 校验目标解码器类型所需的 GStreamer 插件链是否完备
static bool DecoderWorks(DecoderType type, const std::string& codec)
{
    switch (type)
    {
    case DecoderType::NVIDIA_HW: return HasFactory("nv" + codec + "dec");
    // D3D11 硬解需同时具备解码、显存转换与下载三个插件
    case DecoderType::D3D11_VA:
        return HasFactory("d3d11" + codec + "dec") &&
            HasFactory("d3d11convert") && HasFactory("d3d11download");
    case DecoderType::INTEL_QSV: return HasFactory("qsv" + codec + "dec");
    case DecoderType::AUTO_DECODER: return true;
    default: return HasFactory("avdec_" + codec);
    }
}
bool IsDecoderAvailable(DecoderType type, CodecType codec)
{
    return DecoderWorks(type, DecoderCodecStr(codec));
}
// 按首选配置或硬解优先回退顺序解析最终可用的解码器
static DecoderType ResolveDecoder(const LiveStream& stream, const std::string& codec)
{
    if (stream.decoder != DecoderType::AUTO_DECODER && DecoderWorks(stream.decoder, codec))
        return stream.decoder;
    const DecoderType order[] = {
        DecoderType::NVIDIA_HW, DecoderType::D3D11_VA,
        DecoderType::INTEL_QSV, DecoderType::SOFTWARE };
    for (DecoderType d : order)
        if (DecoderWorks(d, codec))
            return d;
    return DecoderType::SOFTWARE;
}
// 构建 RTP 解包、码流解析、硬软解码及格式转换链
static std::string BuildDecodeChain(const LiveStream& stream, const std::string& codecStr,
    const std::string& renderFormat) {
    std::stringstream ss;
    ss << "rtp" << codecStr << "depay" << ExtraProps(stream, "rtp" + codecStr + "depay")
        << " ! " << codecStr << "parse" << ExtraProps(stream, codecStr + "parse") << " ! ";
    const DecoderType dec = ResolveDecoder(stream, codecStr);
    // D3D11 硬解需先在显存转换色彩格式再下载至系统内存
    if (dec == DecoderType::D3D11_VA) {
        ss << "d3d11" << codecStr << "dec" << ExtraProps(stream, "d3d11" + codecStr + "dec")
            << " ! d3d11convert ! video/x-raw(memory:D3D11Memory),format=" << renderFormat
            << " ! d3d11download ! video/x-raw,format=" << renderFormat;
    }
    else if (dec == DecoderType::NVIDIA_HW) {
        ss << "nv" << codecStr << "dec" << ExtraProps(stream, "nv" + codecStr + "dec")
            << " ! videoconvert" << ExtraProps(stream, "videoconvert")
            << " ! video/x-raw,format=" << renderFormat;
    }
    else if (dec == DecoderType::INTEL_QSV) {
        ss << "qsv" << codecStr << "dec" << ExtraProps(stream, "qsv" + codecStr + "dec")
            << " ! videoconvert" << ExtraProps(stream, "videoconvert")
            << " ! video/x-raw,format=" << renderFormat;
    }
    else {
        const std::string decName = "avdec_" + codecStr;
        ss << decName;
        // 仅在未通过扩展属性显式指定时注入默认软解线程数
        if (!stream.props.count(decName + ".max-threads"))
            ss << " max-threads=" << std::to_string(stream.cpuThreads);
        ss << ExtraProps(stream, decName)
            << " ! videoconvert" << ExtraProps(stream, "videoconvert")
            << " ! video/x-raw,format=" << renderFormat;
    }
    return ss.str();
}
// 拼接完整解码链及低延迟 appsink 输出节点属性
static std::string BuildDecoderPipeline(const LiveStream& stream, const std::string& codecStr) {
    std::stringstream ss;
    const std::string renderFormat = stream.useBGRA ? "BGRA" : "RGBA";
    ss << BuildDecodeChain(stream, codecStr, renderFormat) << " ! ";
    auto sinkAdv = [&](const char* key, const std::string& def) {
        const auto it = stream.props.find(std::string("appsink.") + key);
        return it == stream.props.end() ? def : it->second;
        };
    ss << "appsink name=mysink emit-signals=true "
        << "sync=" << sinkAdv("sync", stream.syncToClock ? "true" : "false") << " "
        << "max-buffers=" << sinkAdv("max-buffers", std::to_string(stream.maxBuffers)) << " "
        << "drop=" << sinkAdv("drop", "true")
        << ExtraProps(stream, "appsink", { "sync", "max-buffers", "drop" });
    return ss.str();
}
// 对包含 GStreamer 管线特殊字符的属性值加引号并转义
static std::string QuotePropValue(const std::string& v)
{
    const bool needQuote = v.find_first_of(" ,!\"[]()\\\\") != std::string::npos || v.empty();
    if (!needQuote)
        return v;
    std::string out = "\"";
    for (char ch : v)
    {
        if (ch == '"' || ch == '\\')
            out += '\\';
        out += ch;
    }
    out += '"';
    return out;
}

// 生成用于实时拉流解码的完整 GStreamer 管线描述字符串
std::string LiveStream::BuildPipelineString() const {
    // 存在自定义管线覆写模板时替换 %URL% 占位符并直接返回
    if (!pipelineOverride.empty())
    {
        std::string out = pipelineOverride;
        const std::string url = GetUrl();
        size_t pos;
        while ((pos = out.find("%URL%")) != std::string::npos)
            out.replace(pos, 5, url);
        return out;
    }
    const std::string pipelineStr = GetCodecPipelineStr(*this);
    std::stringstream ss;
    ss << "rtspsrc location=\"" << GetUrl() << "\"";
    ss << BuildRTSPSrcProperties(*this);
    ss << " ! ";
    ss << BuildDecoderPipeline(*this, pipelineStr);
    return ss.str();
}

// ----------------------------------------------------------------------------
// 预览源与 URL 解析组装
// ----------------------------------------------------------------------------
// 从可执行文件目录逐级向上查找预览占位图并返回统一正斜杠路径
static std::string PreviewKernelPath()
{
    const std::string exeDir = FileService::ExeDir();
    if (!exeDir.empty())
    {
        fs::path dir = rui::Utf8Path(exeDir);
        std::error_code ec;
        for (int i = 0; i < 6 && !dir.empty(); ++i)
        {
            fs::path p = dir / L"asset" / L"picture" / L"Kernel.png";
            if (fs::exists(p, ec))
            {
                std::string s = FileService::PathToUtf8(p);
                // 将反斜杠统一替换为正斜杠以兼容 GStreamer filesrc 解析
                std::replace(s.begin(), s.end(), '\\', '/');
                return s;
            }
            dir = dir.parent_path();
        }
    }
    return "asset/picture/Kernel.png";
}
// 按运行模式生成不含 appsink 的源视频流或预览静态图管线
std::string LiveStream::BuildSourcePipelineString() const {
    // Preview 模式下改用静态图配合 imagefreeze 生成固定帧率画面
    if (RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview)
    {
        return "filesrc location=\"" + PreviewKernelPath() + "\" ! pngdec ! imagefreeze "
               "! videoconvert ! videorate ! video/x-raw,format=RGBA,framerate=30/1";
    }
    std::stringstream ss;
    ss << "rtspsrc location=\"" << GetUrl() << "\"" << BuildRTSPSrcProperties(*this);
    ss << " ! " << BuildDecodeChain(*this, GetCodecPipelineStr(*this),
        useBGRA ? "BGRA" : "RGBA");
    ss << " ! videoconvert";
    return ss.str();
}
// 从完整 URL 中拆解协议头、认证凭据、主机端口与路径字段
static void ParseUrlFields(const std::string& u, char* ip, size_t ipCap,
    char* user, size_t userCap, char* pass, size_t passCap,
    int& port, char* path, size_t pathCap)
{
    std::string rest = u;
    const size_t scheme = rest.find("://");
    if (scheme != std::string::npos)
        rest = rest.substr(scheme + 3);
    std::string cred;
    const size_t at = rest.find('@');
    if (at != std::string::npos)
    {
        cred = rest.substr(0, at);
        rest = rest.substr(at + 1);
    }
    std::string pathPart;
    const size_t slash = rest.find('/');
    if (slash != std::string::npos)
    {
        pathPart = rest.substr(slash);
        rest = rest.substr(0, slash);
    }
    std::string host = rest;
    int p = 0;
    // 使用反向查找冒号区分主机与端口以兼容常规地址分割
    const size_t colon = rest.rfind(':');
    if (colon != std::string::npos)
    {
        host = rest.substr(0, colon);
        p = std::atoi(rest.c_str() + colon + 1);
    }
    std::snprintf(ip, ipCap, "%s", host.c_str());
    std::snprintf(path, pathCap, "%s", pathPart.c_str());
    port = p;
    std::string userPart = cred, passPart;
    const size_t c = cred.find(':');
    if (c != std::string::npos)
    {
        userPart = cred.substr(0, c);
        passPart = cred.substr(c + 1);
    }
    std::snprintf(user, userCap, "%s", userPart.c_str());
    std::snprintf(pass, passCap, "%s", passPart.c_str());
}
// 优先返回显式 URL，否则由连接参数与品牌路径模板组装 RTSP 地址
std::string LiveStream::GetUrl() const
{
    if (url[0])
        return std::string(url);
    std::string path = BuildRTSPSrcPath(*this, GetCodecUrlStr(*this));
    std::string creds;
    if (user[0])
    {
        creds = user;
        if (pass[0])
            creds += std::string(":") + pass;
        creds += "@";
    }
    std::stringstream ss;
    ss << "rtsp://" << creds << ip;
    if (port > 0)
        ss << ":" << port;
    ss << path;
    return ss.str();
}
// 保存完整 URL 并同步反向解析填充主机、凭据与端口字段
void LiveStream::SetUrl(const std::string& u)
{
    std::snprintf(url, sizeof(url), "%s", u.c_str());
    ParseUrlFields(u, ip, sizeof(ip), user, sizeof(user), pass, sizeof(pass),
        port, customPath, sizeof(customPath));
}
std::string LiveStream::GetCodecName() const
{
    switch (codec)
    {
    case CodecType::H265:      return "h265";
    case CodecType::H265_PLUS: return "h265+";
    default:                   return "h264";
    }
}
std::string LiveStream::GetTransportName() const
{
    return protocol == TransportProto::UDP ? "udp" : "tcp";
}
std::string LiveStream::GetDecoderName() const
{
    switch (decoder)
    {
    case DecoderType::NVIDIA_HW: return "nvidia";
    case DecoderType::D3D11_VA:  return "d3d11";
    case DecoderType::INTEL_QSV: return "qsv";
    case DecoderType::AUTO_DECODER: return "auto";
    default:                     return "software";
    }
}
// 根据名称映射解码器类型，支持常见别名并默认回退到 AUTO_DECODER
void LiveStream::SetDecoderByName(const std::string& name)
{
    if (name == "nvidia" || name == "nvdec")
        decoder = DecoderType::NVIDIA_HW;
    else if (name == "d3d11" || name == "dxva")
        decoder = DecoderType::D3D11_VA;
    else if (name == "qsv" || name == "intel")
        decoder = DecoderType::INTEL_QSV;
    else if (name == "software")
        decoder = DecoderType::SOFTWARE;
    else
        decoder = DecoderType::AUTO_DECODER;
}

// ----------------------------------------------------------------------------
// 生命周期与设备列表管理
// ----------------------------------------------------------------------------
// 初始化流管理器并创建首个默认流项
LiveStreamManager::LiveStreamManager() {
    AddItem();
}
// 析构时手动关闭所有流实例并清空列表
LiveStreamManager::~LiveStreamManager() {
    for (auto& stream : m_devices) {
        stream->Close(true);
    }
    m_devices.clear();
}
// 新增默认流配置项并在首个项加入时自动设为选中
void LiveStreamManager::AddItem() {
    auto stream = std::make_unique<LiveStream>();
    stream->id = NextId();
    char buf[64];
    snprintf(buf, sizeof(buf), "Item_%d", stream->id);
    strncpy_s(stream->name, buf, sizeof(stream->name) - 1);
    strncpy_s(stream->ip, "0.0.0.0", sizeof(stream->ip) - 1);
    m_devices.push_back(std::move(stream));
    if (m_devices.size() == 1) {
        m_devices[0]->isSelected = true;
    }
}
// 按 ID 移除指定流项，至少保留一项并在删除前关闭活动流
void LiveStreamManager::RemoveItem(int id) {
    int index = -1;
    for (int i = 0; i < (int)m_devices.size(); ++i)
        if (m_devices[i]->id == id) { index = i; break; }
    if (index < 0 || index >= (int)m_devices.size()) return;
    if (m_devices.size() <= 1) return;
    if (m_devices[index]->isStreaming) {
        m_devices[index]->Close(true);
    }
    m_devices.erase(m_devices.begin() + index);
}
// 拷贝返回当前所有流配置项的快照列表
std::vector<LiveStream> LiveStreamManager::GetAllItems() const {
    std::vector<LiveStream> configs;
    for (const auto& stream : m_devices) {
        configs.push_back(*stream);
    }
    return configs;
}
// 批量重载流配置列表并尽量按名称保留原有选中项
void LiveStreamManager::LoadItems(const std::vector<LiveStream>& configs) {
    for (auto& stream : m_devices) {
        if (stream->isStreaming)
            stream->Close(true);
    }
    // 重载前记录原选中流名称以便在重建后恢复选中状态
    std::string prevSelectedName;
    for (auto& s : m_devices)
        if (s->isSelected) { prevSelectedName = s->name; break; }
    m_devices.clear();
    ResetNextId(1);
    if (configs.empty()) {
        AddItem();
        return;
    }
    int newSelIdx = 0;
    for (size_t i = 0; i < configs.size(); ++i) {
        auto stream = std::make_unique<LiveStream>(configs[i]);
        stream->id = NextId();
        if (strcmp(stream->name, prevSelectedName.c_str()) == 0) newSelIdx = (int)i;
        m_devices.push_back(std::move(stream));
    }
    for (auto& s : m_devices) s->isSelected = false;
    if (newSelIdx >= 0 && newSelIdx < (int)m_devices.size())
        m_devices[newSelIdx]->isSelected = true;
    else if (!m_devices.empty())
        m_devices[0]->isSelected = true;
}
// 关闭全部活动流后重置为仅含单个默认项的初始状态
void LiveStreamManager::ResetToDefault()
{
    for (auto& stream : m_devices) {
        if (stream->isStreaming)
            stream->Close(true);
    }
    m_devices.clear();
    ResetNextId(1);
    AddItem();
    if (!m_devices.empty())
        m_devices[0]->isSelected = true;
}
// 修改指定流名称并触发全局重命名通知以同步引用方
void LiveStreamManager::RenameItem(int id, const char* newName)
{
    for (auto& stream : m_devices)
        if (stream->id == id)
        {
            const std::string oldName = stream->name;
            strncpy_s(stream->name, newName, sizeof(stream->name) - 1);
            NotifyRenamed("stream", oldName, newName);
            break;
        }
}
void LiveStreamManager::SelectItem(int index) {
    for (auto& n : m_devices) n->isSelected = false;
    if (index >= 0 && index < (int)m_devices.size())
        m_devices[index]->isSelected = true;
}
int LiveStreamManager::GetSelectedIndex() const {
    for (int i = 0; i < (int)m_devices.size(); ++i)
        if (m_devices[i]->isSelected) return i;
    return -1;
}

LiveStream* LiveStreamManager::GetSelectedDevice()
{
    for (auto& n : m_devices) if (n->isSelected) return n.get();
    return nullptr;
}
LiveStream* LiveStreamManager::GetDeviceByIndex(int index)
{
    if (index < 0 || index >= (int)m_devices.size()) return nullptr;
    return m_devices[index].get();
}

// ----------------------------------------------------------------------------
// GStreamer 属性与解码器查询
// ----------------------------------------------------------------------------
// 将 GValue 属性值转换为可读字符串以便展示与序列化
static std::string PropValueToString(const GValue* v)
{
    if (G_VALUE_HOLDS_STRING(v))
    {
        const char* s = g_value_get_string(v);
        return s ? s : "";
    }
    if (G_VALUE_HOLDS_BOOLEAN(v))
        return g_value_get_boolean(v) ? "true" : "false";
    if (G_VALUE_HOLDS_INT(v))
        return std::to_string(g_value_get_int(v));
    if (G_VALUE_HOLDS_UINT(v))
        return std::to_string(g_value_get_uint(v));
    if (G_VALUE_HOLDS_INT64(v))
        return std::to_string(g_value_get_int64(v));
    if (G_VALUE_HOLDS_UINT64(v))
        return std::to_string(g_value_get_uint64(v));
    if (G_VALUE_HOLDS_FLOAT(v))
        return std::to_string(g_value_get_float(v));
    if (G_VALUE_HOLDS_DOUBLE(v))
        return std::to_string(g_value_get_double(v));
    if (G_VALUE_TYPE(v) == GST_TYPE_STRUCTURE)
    {
        const GstStructure* s = gst_value_get_structure(v);
        if (!s)
            return "";
        gchar* str = gst_structure_to_string(s);
        std::string out = str ? str : "";
        g_free(str);
        return out;
    }
    if (G_VALUE_TYPE(v) == GST_TYPE_CAPS)
    {
        const GstCaps* c = gst_value_get_caps(v);
        if (!c)
            return "";
        gchar* str = gst_caps_to_string(c);
        std::string out = str ? str : "";
        g_free(str);
        return out;
    }
    // 未匹配基础类型的 GValue 回退到 GStreamer 通用序列化并释放内存
    gchar* s = gst_value_serialize(v);
    std::string out = s ? s : "";
    g_free(s);
    return out;
}
// 枚举并缓存指定 GStreamer 元素工厂的可写属性列表
const std::vector<StreamPropRow>& StreamElementProps(const std::string& factory)
{
    // 使用静态 map 按工厂名缓存结果，避免重复创建 GstElement
    static std::map<std::string, std::vector<StreamPropRow>> cache;
    const auto hit = cache.find(factory);
    if (hit != cache.end())
        return hit->second;
    std::vector<StreamPropRow> rows;
    if (GstElement* e = gst_element_factory_make(factory.c_str(), nullptr))
    {
        GParamSpec** ps = nullptr;
        guint n = 0;
        ps = g_object_class_list_properties(G_OBJECT_GET_CLASS(e), &n);
        for (guint i = 0; i < n; ++i)
        {
            GParamSpec* p = ps[i];
            // 过滤只读、仅构造期有效及对象指针属性，仅保留可编辑标量项
            if (!p || !(p->flags & G_PARAM_WRITABLE) || (p->flags & G_PARAM_CONSTRUCT_ONLY))
                continue;
            if (std::string(p->name) == "name" || std::string(p->name) == "parent")
                continue;
            if (p->value_type == GST_TYPE_OBJECT || p->value_type == G_TYPE_OBJECT ||
                p->value_type == G_TYPE_POINTER)
                continue;
            GValue v = G_VALUE_INIT;
            g_value_init(&v, p->value_type);
            g_object_get_property(G_OBJECT(e), p->name, &v);
            rows.push_back({ p->name, PropValueToString(&v), p->value_type });
            g_value_unset(&v);
        }
        g_free(ps);
        gst_object_unref(e);
    }
    return cache.emplace(factory, std::move(rows)).first->second;
}
// 根据流配置与编码格式拼接对应的 GStreamer 解码器工厂名
std::string StreamDecoderFactory(const LiveStream& s, const std::string& codec)
{
    switch (ResolveDecoder(s, codec))
    {
    case DecoderType::NVIDIA_HW: return "nv" + codec + "dec";
    case DecoderType::D3D11_VA:  return "d3d11" + codec + "dec";
    case DecoderType::INTEL_QSV: return "qsv" + codec + "dec";
    default:                     return "avdec_" + codec;
    }
}

// ----------------------------------------------------------------------------
// 剪贴板复制与粘贴
// ----------------------------------------------------------------------------
// 将当前选中流的名称与索引序列化为剪贴板 YAML 片段
std::string LiveStreamManager::ClipboardCopySelected()
{
    int idx = -1;
    for (int i = 0; i < (int)m_devices.size(); ++i)
        if (m_devices[i]->isSelected) { idx = i; break; }
    if (idx < 0 || idx >= (int)m_devices.size()) return {};
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "type" << YAML::Value << "livestream";
    out << YAML::Key << "name" << YAML::Value << m_devices[idx]->name;
    out << YAML::Key << "index" << YAML::Value << idx;
    out << YAML::EndMap;
    return out.c_str();
}
// 解析剪贴板 YAML 并复制源流配置生成不重名的新流项
void LiveStreamManager::ClipboardPaste(const std::string& yaml)
{
    try {
        YAML::Node root = YAML::Load(yaml);
        if (!root.IsMap()) return;
        std::string type = root["type"] ? root["type"].as<std::string>() : "";
        int srcIdx = root["index"] ? root["index"].as<int>() : -1;
        if (type != "livestream" || srcIdx < 0 || srcIdx >= (int)m_devices.size()) return;
        std::string baseName = root["name"] ? root["name"].as<std::string>() : "Pasted";
        int n = 1;
        std::string finalName = baseName;
        // 循环追加数字后缀直至生成不与现有设备冲突的唯一名称
        while (true) {
            bool dup = false;
            for (auto& d : m_devices)
                if (std::string(d->name) == finalName) { dup = true; break; }
            if (!dup) break;
            finalName = baseName + "_" + std::to_string(n++);
        }
        AddItem();
        auto& dst = m_devices.back();
        *dst = *m_devices[srcIdx];
        strncpy_s(dst->name, sizeof(dst->name), finalName.c_str(), sizeof(dst->name) - 1);
    }
    catch (const std::exception& e)
    {
        WL_WARN_TAG("STREAM", "Duplicate stream failed: {}", e.what());
    }
    catch (...)
    {
        WL_WARN_TAG("STREAM", "Duplicate stream failed (unknown exception)");
    }
}

// ----------------------------------------------------------------------------
// YAML 序列化与文件持久化
// ----------------------------------------------------------------------------
// 从 YAML 节点解析流配置并兼容旧版结构与多种字段别名
static bool LoadStreamYaml(const YAML::Node& root, const std::string& sourceName, LiveStream& out)
{
    try
    {
        // 兼容带 stream 根键与扁平根节点两种 YAML 结构
        const YAML::Node s = root["stream"] ? root["stream"] : root;

        if (s["graph"])
            WL_WARN_TAG("ASSET", "{}: .stream 的 V1 graph: 已不再支持，请在 .video 编辑器里重建", sourceName);
        // 以来源路径的 UTF-8 文件茎名作为流默认名称
        SetName(out.name, sizeof(out.name), FileService::PathToUtf8(fs::u8path(sourceName).stem()));
        auto rdInt = [&](const char* k, int& v) { if (s[k]) v = s[k].as<int>(); };
        auto rdBool = [&](const char* k, bool& v) { if (s[k]) v = s[k].as<bool>(); };
        auto rdStr = [&](const char* k, char* dst, size_t n) {
            if (s[k]) SetName(dst, n, s[k].as<std::string>());
            };
        rdStr("ip", out.ip, sizeof(out.ip));
        rdStr("user", out.user, sizeof(out.user));
        rdStr("pass", out.pass, sizeof(out.pass));
        rdStr("custom_path", out.customPath, sizeof(out.customPath));
        rdInt("port", out.port);
        rdInt("brand", (int&)out.brand);
        rdInt("channel", out.channel);
        rdInt("stream_type", (int&)out.streamType);
        rdInt("protocol", (int&)out.protocol);
        rdInt("udp_buffer_size", out.udpBufferSize);
        rdInt("timeout", out.timeout);
        rdInt("retry", out.retry);
        rdInt("buffer_mode", (int&)out.bufferMode);
        rdInt("cpu_threads", out.cpuThreads);
        rdInt("max_buffers", out.maxBuffers);
        rdBool("drop_on_latency", out.dropOnLatency);
        rdBool("ntp_sync", out.ntpSync);
        rdBool("sync_to_clock", out.syncToClock);
        rdBool("low_latency_mode", out.lowLatencyMode);
        rdBool("use_bgra", out.useBGRA);
        rdBool("auto_hardware_fallback", out.autoHardwareFallback);

        std::string u;
        if (s["url"])
            u = s["url"].as<std::string>();
        else if (const YAML::Node link = s["link"]; link && link.IsMap() && link["url"])
            u = link["url"].as<std::string>();
        // 显式提供 url 且不含凭据时自动注入 user 与 pass
        if (!u.empty())
        {
            if (u.find('@') == std::string::npos && out.user[0])
            {
                std::string creds = out.user;
                if (out.pass[0])
                    creds += std::string(":") + out.pass;
                creds += "@";
                const size_t scheme = u.find("://");
                u.insert(scheme == std::string::npos ? 0 : scheme + 3, creds);
            }
            out.SetUrl(u);
        }
        else
        {
            const std::string composed = out.GetUrl();
            std::snprintf(out.url, sizeof(out.url), "%s", composed.c_str());
        }

        std::string transport;
        if (s["transport"])
            transport = s["transport"].as<std::string>();
        else if (const YAML::Node link = s["link"]; link && link.IsMap() && link["transport"])
            transport = link["transport"].as<std::string>();
        transport = rui::ToLower(transport);
        if (transport == "udp")
            out.protocol = TransportProto::UDP;
        else if (transport == "tcp")
            out.protocol = TransportProto::TCP;

        if (s["latency_ms"])
            out.latency = s["latency_ms"].as<int>();
        else if (s["latency"])
            out.latency = s["latency"].as<int>();

        // 解码器字段兼容纯数字枚举值与字符串别名两种写法
        if (const YAML::Node d = s["decoder"]; d && d.IsScalar())
        {
            const std::string ds = d.as<std::string>();
            const bool numeric = !ds.empty() &&
                std::all_of(ds.begin(), ds.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
            if (numeric)
                out.decoder = (DecoderType)std::atoi(ds.c_str());
            else
                out.SetDecoderByName(ds);
        }

        // 显式 codec 优先，缺省时从 URL 中嗅探 h265 或 hevc 关键字
        if (const YAML::Node c = s["codec"]; c && c.IsScalar())
        {
            const std::string cs = c.as<std::string>();
            out.codec = (cs == "h265" || cs == "hevc" || cs == "H265") ? CodecType::H265 : CodecType::H264;
        }
        else if (!u.empty())
        {
            const std::string lower = rui::ToLower(u);
            if (lower.find("h265") != std::string::npos || lower.find("hevc") != std::string::npos)
                out.codec = CodecType::H265;
        }

        if (const YAML::Node a = s["props"] ? s["props"] : s["advanced"]; a && a.IsMap())
            for (const auto& kv : a)
                out.props[kv.first.as<std::string>()] = kv.second.as<std::string>();
        if (s["pipeline_override"])
            out.pipelineOverride = s["pipeline_override"].as<std::string>();
        return true;
    }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "图传读取失败 {}: {}", sourceName, e.what());
        return false;
    }
}
// 从磁盘文件读取文本并解析填充 LiveStream 配置
bool LoadStreamFile(const std::string& path, LiveStream& out)
{
    try { return LoadStreamYaml(YAML::Load(FileService::ReadTextOrThrow(path)), path, out); }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "图传读取失败 {}: {}", path, e.what());
        return false;
    }
}
// 从内存 YAML 文本解析填充 LiveStream 配置
bool LoadStreamText(const std::string& text, const std::string& name, LiveStream& out)
{
    try { return LoadStreamYaml(YAML::Load(text), name, out); }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "图传解析失败 {}: {}", name, e.what());
        return false;
    }
}
// 将 LiveStream 配置序列化为规范化的 YAML 文本
std::string SerializeStreamText(const LiveStream& s)
{
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "stream" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "name" << YAML::Value << s.name;

    out << YAML::Key << "url" << YAML::Value << s.GetUrl();
    out << YAML::Key << "transport" << YAML::Value << s.GetTransportName();
    out << YAML::Key << "latency_ms" << YAML::Value << s.latency;
    out << YAML::Key << "retry" << YAML::Value << s.retry;
    out << YAML::Key << "decoder" << YAML::Value << s.GetDecoderName();
    if (s.codec != CodecType::H264)
        out << YAML::Key << "codec" << YAML::Value << s.GetCodecName();
    if (!s.props.empty())
    {
        out << YAML::Key << "props" << YAML::Value << YAML::BeginMap;
        for (const auto& kv : s.props)
            out << YAML::Key << kv.first << YAML::Value << kv.second;
        out << YAML::EndMap;
    }
    if (!s.pipelineOverride.empty())
        out << YAML::Key << "pipeline_override" << YAML::Value << s.pipelineOverride;
    out << YAML::EndMap << YAML::EndMap;
    return out.good() ? std::string(out.c_str()) : std::string();
}
// 将流配置序列化并以 UTF-8 路径原子写入目标文件
bool SaveStreamFile(const std::string& path, const LiveStream& s)
{
    const std::string text = SerializeStreamText(s);
    if (text.empty()) return false;
    return atomicfile::WriteText(fs::u8path(path), text + "\n");
}
