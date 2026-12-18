// ==========================================================================
// Stream.cpp — 图传配置（LiveStream）与其管理器
// ==========================================================================
#include "Stream.h"
#include "..\core\RuntimeManager.h"

#include "..\io\AtomicFile.h"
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
    // 定长字段赋值（.stream 序列化共用）
    void SetName(char* dst, size_t size, const std::string& src)
    {
        std::snprintf(dst, size, "%s", src.c_str());
    }
}
#include <thread>
#include <chrono>
#include "Walnut/Image.h"
// ---- GStreamer 安全初始化（启动时检测，不延迟） ----
static bool s_gst_available = false;
static void EnsureGstInit()
{
    static bool s_inited = false;
    if (s_inited) return;
    s_inited = true;
    WL_INFO_TAG("GSTREAMER", "Initializing GStreamer...");
    // 防止 gst_init 扫描插件时卡死（Windows 上最常见的卡死根因）
    _putenv_s("GST_REGISTRY_FORK_DISABLE", "1");
    _putenv_s("GST_PLUGIN_SCANNER", "gst-plugin-scanner");
    // 便携式分发：检测 exe 同目录下的 gstreamer-1.0/ 插件目录
    // 若存在则设置 GST_PLUGIN_PATH + GST_REGISTRY，解决：
    //  - "no element rtspsrc"（插件找不到）
    //  - 系统 GStreamer 注册表缓存冲突（registry 路径冲突）
    {
        char exePath[MAX_PATH];
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        std::string exeDir(exePath);
        size_t pos = exeDir.find_last_of("\\/");
        if (pos != std::string::npos)
            exeDir = exeDir.substr(0, pos);
        std::string localPluginPath = exeDir + "\\gstreamer-1.0";
        DWORD attr = GetFileAttributesA(localPluginPath.c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
        {
            // 使用本地插件目录
            _putenv_s("GST_PLUGIN_PATH", localPluginPath.c_str());
            WL_INFO_TAG("GSTREAMER", "Using local plugins: {}", localPluginPath);
            // 使用本地 registry 文件，避免与系统 GStreamer 注册表冲突
            std::string localRegPath = exeDir + "\\gstreamer-1.0\\registry.x86_64.bin";
            _putenv_s("GST_REGISTRY", localRegPath.c_str());
            WL_INFO_TAG("GSTREAMER", "Using local registry: {}", localRegPath);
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
LiveStream::LiveStream()
{
    // 启动时检测 GStreamer 环境 — 有 env var 防护不会卡死，失败立即打日志
    EnsureGstInit();
}
LiveStream::~LiveStream()
{
    // 先请求取消并 join 连接线程，再拆管线；不 detach，不接受悬空 this。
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
// 显式拷贝：仅拷贝配置字段（跳过 mutex / pipeline / 运行时状态）
LiveStream::LiveStream(const LiveStream& other)
{
    id = other.id;
    isStreaming = false;  // 拷贝后不保留流状态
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
    // m_mutex: default-constructed (mutex is non-copyable)
    // m_pipeline, m_pixels, m_image: default (no runtime state)
}
LiveStream& LiveStream::operator=(const LiveStream& other)
{
    if (this == &other) return *this;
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
// 显式移动：拷贝配置字段，运行时成员（mutex/pipeline/pixels）默认构造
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
// 返回用于 RTSP URL 路径的 codec 字符串
static std::string GetCodecUrlStr(const LiveStream& stream) {
    switch (stream.codec) {
    case CodecType::H265:       return "h265";
    case CodecType::H265_PLUS:  return "h265+";
    default:                    return "h264";
    }
}
// 返回用于 GStreamer 管线元素的 codec 字符串（H.265+ 解码器与 H.265 相同）
static std::string GetCodecPipelineStr(const LiveStream& stream) {
    switch (stream.codec) {
    case CodecType::H265:
    case CodecType::H265_PLUS:  return "h265";
    default:                    return "h264";
    }
}
// ---- GStreamer 管线构建 ----
// 构建 rtspsrc 的 RTSP URL 路径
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
// 构建 rtspsrc 的属性字符串（仅包含非默认值的参数）
static std::string QuotePropValue(const std::string& v);
static std::string BuildRTSPSrcProperties(const LiveStream& stream) {
    // 显式覆盖的 rtspsrc.* 优先于界面字段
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
    // 基础属性 — 始终输出
    put("protocols", adv("protocols").empty()
        ? (stream.protocol == TransportProto::TCP ? std::string("tcp") : std::string("udp"))
        : adv("protocols"));
    put("latency", adv("latency").empty() ? std::to_string(stream.latency) : adv("latency"));
    // 可选属性 — 仅在非默认值/显式设置时输出，让 GStreamer 使用自身默认值
    if (has("buffer-mode") || stream.bufferMode != BufferMode::AUTO)
        put("buffer-mode", has("buffer-mode") ? adv("buffer-mode") : std::to_string((int)stream.bufferMode));
    if (has("drop-on-latency") || stream.dropOnLatency)
        put("drop-on-latency", has("drop-on-latency") ? adv("drop-on-latency") : std::string("true"));
    // UDP: 不设超时，避免 rtspsrc 因暂时丢包触发 EOS 导致管线断开
    if (has("timeout"))
        put("timeout", adv("timeout"));
    else if (stream.protocol == TransportProto::UDP)
        put("timeout", "0");
    else if (stream.timeout != 5000000)
        put("timeout", std::to_string(stream.timeout));
    if (has("udp-buffer-size") || stream.udpBufferSize > 0)
        put("udp-buffer-size", has("udp-buffer-size") ? adv("udp-buffer-size") : std::to_string(stream.udpBufferSize));
    if (has("ntp-sync") || stream.ntpSync)
        put("ntp-sync", has("ntp-sync") ? adv("ntp-sync") : std::string("true"));
    // 其余 rtspsrc.* 原样追加（未知属性交给 GStreamer 报错，便于排障）
    static const std::set<std::string> known = {
        "protocols", "latency", "buffer-mode", "drop-on-latency",
        "timeout", "udp-buffer-size", "ntp-sync" };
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
// 把 props 里属于某个元素的属性原样拼成 " key=value"（skip 里的键由调用方显式处理）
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
// 解码器可用性 / 自动选择
static std::string DecoderCodecStr(CodecType codec)
{
    return (codec == CodecType::H265 || codec == CodecType::H265_PLUS) ? "h265" : "h264";
}
static bool HasFactory(const std::string& name)
{
    if (!gst_is_initialized())
        return false;
    GstElementFactory* f = gst_element_factory_find(name.c_str());
    if (!f)
        return false;
    gst_object_unref(f);
    return true;
}
static bool DecoderWorks(DecoderType type, const std::string& codec)
{
    switch (type)
    {
    case DecoderType::NVIDIA_HW: return HasFactory("nv" + codec + "dec");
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
// 用户选了 AUTO 或选了本机没有的硬解时，按 硬解 → 软解 顺序挑一个可用的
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
// 解码+转换段（到 video/x-raw,format=… 结束，不含 appsink）
static std::string BuildDecodeChain(const LiveStream& stream, const std::string& codecStr,
    const std::string& renderFormat) {
    std::stringstream ss;
    ss << "rtp" << codecStr << "depay" << ExtraProps(stream, "rtp" + codecStr + "depay")
        << " ! " << codecStr << "parse" << ExtraProps(stream, codecStr + "parse") << " ! ";
    const DecoderType dec = ResolveDecoder(stream, codecStr);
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
        if (!stream.props.count(decName + ".max-threads"))
            ss << " max-threads=" << std::to_string(stream.cpuThreads);
        ss << ExtraProps(stream, decName)
            << " ! videoconvert" << ExtraProps(stream, "videoconvert")
            << " ! video/x-raw,format=" << renderFormat;
    }
    return ss.str();
}
// 构建解码+转换管线（appsink 路径）
static std::string BuildDecoderPipeline(const LiveStream& stream, const std::string& codecStr) {
    std::stringstream ss;
    const std::string renderFormat = stream.useBGRA ? "BGRA" : "RGBA";
    ss << BuildDecodeChain(stream, codecStr, renderFormat) << " ! ";
    // appsink — 将帧传入 CPU 内存供 ImGui 渲染（props 里的 appsink.* 优先）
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
// 构建直接 GPU 渲染管线（d3d11videosink，用于 CLI 参考）
static std::string BuildDirectRenderPipeline(const LiveStream& stream, const std::string& codecStr) {
    std::stringstream ss;
    ss << "rtp" << codecStr << "depay ! " << codecStr << "parse ! ";
    const DecoderType dec = ResolveDecoder(stream, codecStr);
    if (dec == DecoderType::D3D11_VA) {
        ss << "d3d11" << codecStr << "dec ! d3d11videosink sync=false";
    }
    else if (dec == DecoderType::NVIDIA_HW) {
        ss << "nv" << codecStr << "dec ! d3d11videosink sync=false";
    }
    else if (dec == DecoderType::INTEL_QSV) {
        ss << "qsv" << codecStr << "dec ! d3d11videosink sync=false";
    }
    else {
        ss << "avdec_" << codecStr << " ! d3d11videosink sync=false";
    }
    return ss.str();
}
// ---- 属性值转义：含空格/逗号/引号/! 的值需要加引号 ----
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

std::string LiveStream::BuildPipelineString() const {
    // ① 整条覆盖：%URL% 展开
    if (!pipelineOverride.empty())
    {
        std::string out = pipelineOverride;
        const std::string url = GetUrl();
        size_t pos;
        while ((pos = out.find("%URL%")) != std::string::npos)
            out.replace(pos, 5, url);
        return out;
    }
    // ② 普通模式：url 是唯一地址来源（旧文件由 GetUrl() 从旧字段拼出）
    const std::string pipelineStr = GetCodecPipelineStr(*this);
    std::stringstream ss;
    ss << "rtspsrc location=\"" << GetUrl() << "\"";
    ss << BuildRTSPSrcProperties(*this);
    ss << " ! ";
    ss << BuildDecoderPipeline(*this, pipelineStr);
    return ss.str();
}
// 只到 decoded raw（不含 appsink），供 .video 图里作为源节点使用
static std::string PreviewKernelPath()
{
    char exe[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exe, MAX_PATH))
    {
        fs::path dir = fs::path(exe).parent_path();
        for (int i = 0; i < 6 && !dir.empty(); ++i)
        {
            fs::path p = dir / "asset" / "picture" / "Kernel.png";
            if (fs::exists(p)) return p.generic_string();
            dir = dir.parent_path();
        }
    }
    return "asset/picture/Kernel.png";
}
std::string LiveStream::BuildSourcePipelineString() const {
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
// 生成 CLI 参考命令（使用 d3d11videosink 直接渲染，最低延迟）
std::string LiveStream::BuildCLIReferenceString() const {
    std::string pipelineStr = GetCodecPipelineStr(*this);
    std::stringstream ss;
    ss << "gst-launch-1.0.exe -v rtspsrc location=\"" << GetUrl() << "\"";
    ss << BuildRTSPSrcProperties(*this);
    ss << " ! ";
    ss << BuildDirectRenderPipeline(*this, pipelineStr);
    return ss.str();
}
// ==========================================================================
// R2：源定义（url 唯一真相）
// ==========================================================================
// 解析 rtsp://[user[:pass]@]host[:port][/path]；解析失败时保守保留原值
static void ParseUrlFields(const std::string& u, char* ip, size_t ipCap,
    char* user, size_t userCap, char* pass, size_t passCap,
    int& port, char* path, size_t pathCap)
{
    std::string rest = u;
    const size_t scheme = rest.find("://");
    if (scheme != std::string::npos)
        rest = rest.substr(scheme + 3);
    // 认证
    std::string cred;
    const size_t at = rest.find('@');
    if (at != std::string::npos)
    {
        cred = rest.substr(0, at);
        rest = rest.substr(at + 1);
    }
    // 路径
    std::string pathPart;
    const size_t slash = rest.find('/');
    if (slash != std::string::npos)
    {
        pathPart = rest.substr(slash);
        rest = rest.substr(0, slash);
    }
    // host:port（IPv6 不处理；工程里都是 IPv4/域名）
    std::string host = rest;
    int p = 0;
    const size_t colon = rest.rfind(':');
    if (colon != std::string::npos)
    {
        host = rest.substr(0, colon);
        p = std::atoi(rest.c_str() + colon + 1);
    }
    // 写回（空值也要清，避免删掉 URL 里的密码后旧值残留）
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
std::string LiveStream::GetUrl() const
{
    if (url[0])
        return std::string(url);
    // 旧字段兜底：品牌模板 + 认证 + 端口 + 路径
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
        decoder = DecoderType::AUTO_DECODER;   // auto / 未知
}
// ==========================================================================
// StreamManager 实现
// ==========================================================================
#include "..\core\I18n.h"
LiveStreamManager::LiveStreamManager() {
    AddItem();
}
LiveStreamManager::~LiveStreamManager() {
    for (auto& stream : m_devices) {
        stream->Close(true);
    }
    m_devices.clear();
}
// ---- = ----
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
void LiveStreamManager::RemoveItem(int id) {
    //    unique_ptr  ，  FindNodeIndex（  .id → ->id）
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
std::vector<LiveStream> LiveStreamManager::GetAllItems() const {
    std::vector<LiveStream> configs;
    for (const auto& stream : m_devices) {
        configs.push_back(*stream);
    }
    return configs;
}
void LiveStreamManager::LoadItems(const std::vector<LiveStream>& configs) {
    for (auto& stream : m_devices) {
        if (stream->isStreaming)
            stream->Close(true);
    }
    // Remember previously selected item's name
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

// 状态卡：左边预览缩略图，右边名称与运行状态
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
// ==========================================================================
// UI    （  LiveStream    ）
// ==========================================================================
// 元素属性的默认值转字符串（只用于 UI 占位）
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
    // GstStructure / GstCaps 可能为 NULL；gst_value_serialize 对 NULL 会触发 CRITICAL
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
    gchar* s = gst_value_serialize(v);
    std::string out = s ? s : "";
    g_free(s);
    return out;
}
const std::vector<StreamPropRow>& StreamElementProps(const std::string& factory)
{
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
        while (true) {
            bool dup = false;
            for (auto& d : m_devices)
                if (std::string(d->name) == finalName) { dup = true; break; }
            if (!dup) break;
            finalName = baseName + "_" + std::to_string(n++);
        }
        AddItem();
        auto& dst = m_devices.back();
        strncpy_s(dst->name, sizeof(dst->name), finalName.c_str(), sizeof(dst->name) - 1);
        *dst = *m_devices[srcIdx];
        strncpy_s(dst->name, sizeof(dst->name), finalName.c_str(), sizeof(dst->name) - 1);
    }
    catch (...) {}
}

// ==========================================================================
//  .stream 序列化（从 editor/AssetEditor.cpp 迁回 model：数据与序列化同层）
// ==========================================================================
static bool LoadStreamYaml(const YAML::Node& root, const std::string& sourceName, LiveStream& out)
{
    try
    {
        const YAML::Node s = root["stream"] ? root["stream"] : root;

        // V1 的 .stream graph: 已迁到 .video，不再解析；有则提示用户重建
        if (s["graph"])
            WL_WARN_TAG("ASSET", "{}: .stream 的 V1 graph: 已不再支持，请在 .video 编辑器里重建", sourceName);
        // 名字以文件名为准，不再从 YAML 的 name 读取（避免图和文件名不一致）
        SetName(out.name, sizeof(out.name), fs::u8path(sourceName).stem().string());
        // ---- 旧字段先读（构建管线仍要 ip/user/pass/… 做兜底）----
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

        // ---- R2：规范化源定义（url / transport / latency_ms / decoder / props）----
        std::string u;
        if (s["url"])
            u = s["url"].as<std::string>();
        else if (const YAML::Node link = s["link"]; link && link.IsMap() && link["url"])
            u = link["url"].as<std::string>();
        if (!u.empty())
        {
            // 旧文件把认证写在独立字段里：URL 没带 @ 时补进去（否则保存后密码丢失）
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
            // 旧文件没有 url：把拼好的地址回填到 url，编辑器里才能直接看到/修改
            const std::string composed = out.GetUrl();
            std::snprintf(out.url, sizeof(out.url), "%s", composed.c_str());
        }

        std::string transport;
        if (s["transport"])
            transport = s["transport"].as<std::string>();
        else if (const YAML::Node link = s["link"]; link && link.IsMap() && link["transport"])
            transport = link["transport"].as<std::string>();
        std::transform(transport.begin(), transport.end(), transport.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });
        // 只认新的 tcp/udp；旧写法 transport: rtsp 不覆盖 protocol 字段（否则 UDP 会被改成 TCP）
        if (transport == "udp")
            out.protocol = TransportProto::UDP;
        else if (transport == "tcp")
            out.protocol = TransportProto::TCP;

        if (s["latency_ms"])
            out.latency = s["latency_ms"].as<int>();
        else if (s["latency"])
            out.latency = s["latency"].as<int>();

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

        if (const YAML::Node c = s["codec"]; c && c.IsScalar())
        {
            const std::string cs = c.as<std::string>();
            out.codec = (cs == "h265" || cs == "hevc" || cs == "H265") ? CodecType::H265 : CodecType::H264;
        }
        else if (!u.empty())
        {
            // 新格式没写 codec：从 URL 推断，推不出就用默认 H264
            std::string lower = u;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                [](unsigned char ch) { return (char)std::tolower(ch); });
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
bool LoadStreamFile(const std::string& path, LiveStream& out)
{
    try { return LoadStreamYaml(YAML::LoadFile(path), path, out); }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "图传读取失败 {}: {}", path, e.what());
        return false;
    }
}
bool LoadStreamText(const std::string& text, const std::string& name, LiveStream& out)
{
    try { return LoadStreamYaml(YAML::Load(text), name, out); }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "图传解析失败 {}: {}", name, e.what());
        return false;
    }
}
std::string StreamToText(const LiveStream& s)
{
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "stream" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "name" << YAML::Value << s.name;

    // ---- 图模式：节点 + 连线（地址等都在节点 props 里）----
    // ---- R2：源定义（地址只存在 url 里）----
    out << YAML::Key << "url" << YAML::Value << s.GetUrl();
    out << YAML::Key << "transport" << YAML::Value << s.GetTransportName();
    out << YAML::Key << "latency_ms" << YAML::Value << s.latency;
    out << YAML::Key << "retry" << YAML::Value << s.retry;
    out << YAML::Key << "decoder" << YAML::Value << s.GetDecoderName();
    // codec 只有在非默认（H264）时才写；读回时按 URL 推断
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
bool SaveStreamFile(const std::string& path, const LiveStream& s)
{
    const std::string text = SerializeStreamText(s);
    if (text.empty()) return false;
    return atomicfile::WriteText(fs::u8path(path), text + "\n");
}
std::string SerializeStreamText(const LiveStream& s)
{
    return StreamToText(s);
}

