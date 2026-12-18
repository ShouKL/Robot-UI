#pragma once
// ==========================================================================
// Stream.h — 图传配置（LiveStream）与其管理器
// ==========================================================================
#include "..\core\Core.h"
// 只持有 shared_ptr<Walnut::Image>：前向声明即可，纹理头留给 .cpp
#include <chrono>
#include <map>
#include <stop_token>
#include <thread>
#include <vector>
#include <string>
namespace Walnut { class Image; }
#include "..\core\ManagerBase.h"
// GStreamer C
extern "C" {
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
}
// ---  UI   ---
enum CodecType { H264 = 0, H265 = 1, H265_PLUS = 2 };
enum StreamType { Main = 0, Sub = 1 }; //
enum DecoderType {
    SOFTWARE = 0,    // CPU  (libav)
    NVIDIA_HW = 1,  // NVIDIA NVDEC
    D3D11_VA = 2,   // Windows D3D11
    INTEL_QSV = 3,  // Intel QuickSync
    AUTO_DECODER = 4 // 运行时按可用性选择
};
enum TransportProto { TCP = 0, UDP = 1 }; // RTSP
enum BufferMode { AUTO = 0, SLAVE = 1, BUFFER = 2, SYNC = 3 }; // GStreamer
enum CameraBrand { HIKVISION = 0, DAHUA = 1, CUSTOM = 2 };
// ==========================================================================
// LiveStream — 流数据 + GStreamer   （不含 UI 绘制，UI 在 LiveStreamManager）
// 合并原 StreamConfig / DeviceNode 的字段
// 视频节点图已迁到 .video（VideoGraph / VideoRuntime），.stream 只做源定义。
// ==========================================================================
enum class StreamState
{
    Idle,
    Connecting,
    Connected,
    Closing,
    Failed
};

class LiveStream {
public:
    // R2：落盘字段 name/url/transport/latency_ms/decoder/props（+可选 codec）；
    // 其余字段只用于读旧文件、构建管线与界面兜底，保存时不再写回。
    // ---- = ----
    int  id = 0;
    std::atomic<bool> isStreaming{ false };
    bool isSelected = false;
    // ---- （原 StreamConfig 字段） ----
    char name[128] = "";
    // ---- R2：源定义（唯一真相）----
    // 完整地址（含 scheme/认证/端口/路径）。为空时由下面的旧字段拼出来，
    // 保存时一律写这里；旧字段只用于读旧文件与构建管线。
    char url[1024] = "";
    char ip[64] = "";
    char user[64] = "";
    char pass[64] = "";
    int port = 0;
    CameraBrand brand = CameraBrand::CUSTOM;
    int channel = 1;
    CodecType codec = CodecType::H264;
    StreamType streamType = StreamType::Main;
    TransportProto protocol = TransportProto::TCP;
    char customPath[256] = "";
    int latency = 0;
    int retry = 2;                  // 连接失败后的重试次数（不含首次）
    int udpBufferSize = 0;
    int timeout = 5000000;
    bool dropOnLatency = true;
    bool ntpSync = false;
    BufferMode bufferMode = BufferMode::AUTO;
    DecoderType decoder = DecoderType::AUTO_DECODER;
    int cpuThreads = 0;
    bool syncToClock = false;
    int maxBuffers = 0;
    bool lowLatencyMode = true;
    bool useBGRA = false;
    bool autoHardwareFallback = true;
    // ---- 显式属性覆盖 ----
    // 键 = "元素.属性"（rtspsrc.location / avdec.max-threads / appsink.max-buffers …）
    // UI 列出链路里每个元素的全部属性，默认值占位；这里只存用户改过的值。
    std::map<std::string, std::string> props;
    // 整条管线覆盖（非空则忽略上面的字段，直接用 gst_parse_launch；%URL% 会被替换成实际地址）
    std::string pipelineOverride;
    // ---- 构造 / 析构 / 拷贝 / 移动 ----
    LiveStream();
    ~LiveStream();
    // 显式拷贝（跳过互斥锁和运行时状态，仅拷贝配置数据用于序列化）
    LiveStream(const LiveStream& other);
    LiveStream& operator=(const LiveStream& other);
    // 显式移动：因 std::mutex 不可移动，实现为拷贝 + 默认构造 mutex
    LiveStream(LiveStream&& other);
    LiveStream& operator=(LiveStream&& other);
    // ---- = ----
    bool Open(std::stop_token stop = {});   // 同步单次尝试，由 ConnectLoop 调用
    void TryOpen(int maxRetries = 2, int intervalMs = 800);  // 非阻塞，后台线程重试
    void Close(bool manual = false);    // manual=true 表示用户手动断开（重置 wasStreaming）
    void CancelConnect();               // 取消正在进行的后台连接
    void StopAutoReconnect();           // 取消连接 + 停止自动重连（等同 Disconnect）
    void Update();
    // ---- 状态查询 ----
    StreamState State() const { return m_state.load(std::memory_order_acquire); }
    bool IsConnecting() const { return State() == StreamState::Connecting; }
    int  GetConnectAttempt() const { return m_connectAttempt.load(std::memory_order_relaxed); }
    int  GetConnectTotal()   const { return m_connectTotal.load(std::memory_order_relaxed); }
    // TCP 意外断连检测（曾成功推流过 && 当前未推流 && 未在连接/关闭中）
    bool IsUnexpectedDisconnect() const {
        const StreamState s = State();
        return m_wasStreaming.load(std::memory_order_acquire) &&
            !isStreaming.load(std::memory_order_acquire) &&
            s != StreamState::Connecting && s != StreamState::Closing;
    }
    // ---- = ----
    void* GetDescriptorSet() const;   // 实现见 Stream.cpp（需要 Walnut::Image 完整类型）
    bool IsReady() const { return m_image != nullptr; }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    int GetFPS() const { return m_currentFPS; }
    std::string GetLastErrorMsg() const;
    // ---- GStreamer ----
    std::string BuildPipelineString() const;
    // 只到 decoded raw（不含 appsink），供 .video 图里作为源节点使用
    std::string BuildSourcePipelineString() const;
    std::string BuildCLIReferenceString() const;
    // ---- R2：规范化字段的读写 ----
    // 统一地址：url 为空时用 ip/user/pass/port/brand/customPath 拼出（旧文件）
    std::string GetUrl() const;
    // 写入 url 并解析出 ip/user/pass/port/customPath（供旧 UI/管线兼容）
    void        SetUrl(const std::string& u);
    std::string GetCodecName() const;       // h264 / h265 / h265+
    std::string GetTransportName() const;   // tcp / udp
    std::string GetDecoderName() const;     // auto / software / nvidia / d3d11
    void        SetDecoderByName(const std::string& name);
private:
    static GstFlowReturn OnNewSample(GstAppSink* sink, gpointer user_data);
    void CloseInternal(GstClockTime timeout);  // 带超时的内部拆卸
    void ConnectLoop(std::stop_token stop, int totalAttempts, int intervalMs);
    void StopConnectThread();
    void SetError(const std::string& msg);
    // ---- GStreamer ----
    GstElement* m_pipeline = nullptr;
    std::mutex m_pipeMutex;  // 保护 m_pipeline（后台线程 Open / UI 线程 Update & Close）
    std::atomic<StreamState> m_state{ StreamState::Idle };
    std::jthread      m_connectThread;
    std::atomic<bool> m_hasError{ false };     // Update 检测到错误，标记需要 Close
    std::atomic<bool> m_wasStreaming{ false };  // 曾成功推流（用于 TCP 意外断连自动重连）
    std::atomic<bool> m_clearImage{ false };    // 后台关闭了管线：由 UI 线程释放纹理
    std::atomic<bool> m_sampleSeen{ false };    // 连接阶段收到第一帧（有些 rtspsrc 不发 PLAYING 消息）
    std::atomic<int>  m_connectAttempt{ 0 };   // 当前尝试次数（1-based，供 UI 显示）
    std::atomic<int>  m_connectTotal{ 0 };     // 总尝试次数
    std::chrono::steady_clock::time_point m_connectingStart{};  // 连接开始时间戳（用于最小显示时间）
    // ---- = ----
    std::mutex m_mutex;
    std::vector<uint8_t> m_pixels;       // CPU
    std::vector<uint8_t> m_localBuffer;
    int m_width = 0, m_height = 0;
    bool m_hasNewFrame = false;
    // ---- FPS ----
    int m_frameCount = 0;
    int m_currentFPS = 0;
    double m_lastFpsTime = 0.0;
    mutable std::mutex m_errorMutex;
    std::string m_lastErrorMsg;
    // ---- GPU  (Walnut) ----
    std::shared_ptr<Walnut::Image> m_image = nullptr;
    bool m_previewActive = false;
};
// 解码器是否可用（本机是否有对应 factory）
bool IsDecoderAvailable(DecoderType type, CodecType codec);
// 元素属性探测（GStreamer 反射，供属性面板使用）
struct StreamPropRow { std::string name; std::string def; GType type = G_TYPE_NONE; };
const std::vector<StreamPropRow>& StreamElementProps(const std::string& factory);
std::string StreamDecoderFactory(const LiveStream& s, const std::string& codec);
// GStreamer 是否初始化成功（引擎内部使用）
bool IsGstAvailable();
// 共用：绘制一个 LiveStream 的全部元素属性（默认占位、只存覆盖）；返回是否修改
bool DrawLiveStreamProperties(LiveStream& stream);
// ==========================================================================
// StreamManager
// ==========================================================================
#include "..\core\Core.h"

// ---- .stream 文件读写（与 LiveStream 同层，工程加载/编辑器共用）----
bool LoadStreamFile(const std::string& path, LiveStream& out);
bool LoadStreamText(const std::string& text, const std::string& name, LiveStream& out);
bool SaveStreamFile(const std::string& path, const LiveStream& s);
std::string SerializeStreamText(const LiveStream& s);

class LiveStreamManager : public ManagerBase {
public:
    LiveStreamManager();
    ~LiveStreamManager();
    void AddItem() override;
    void RemoveItem(int id) override;
    void RenameItem(int id, const char* newName) override;
    LiveStream* GetSelectedDevice();
    LiveStream* GetDeviceByIndex(int index);
    int    GetItemCount() const override { return (int)m_devices.size(); }
    int    GetItemId(int index) const override { return m_devices[index]->id; }
    char* GetItemNameBuf(int index) override { return m_devices[index]->name; }
    size_t GetItemNameBufSize(int index) const override { return sizeof(m_devices[index]->name); }
    bool   IsItemSelected(int index) const override { return m_devices[index]->isSelected; }
    int    GetSelectedIndex() const override;
    void   SelectItem(int index) override;
    const char* GetDeleteLabel() const override { return "Delete Device"; }
    //   ConfigManagers       使用
    void DrawContent() override;
    std::string ClipboardCopySelected() override;
    void        ClipboardPaste(const std::string& yaml) override;
    //    ：获取所有设备的流配置（以 LiveStream 副本形式）
    std::vector<LiveStream> GetAllItems() const;
    //        （替换所有现有设备）
    void LoadItems(const std::vector<LiveStream>& configs);
    void ResetToDefault();
    void ConnectAll();
    void DisconnectAll();
private:
    // ---- UI ----
    static void DrawPropertyLabel(const char* label);
    void DrawSourceSettings(LiveStream& stream);
    void DrawAllProperties(LiveStream& stream);
    void DrawStreamHeaderCard(LiveStream& stream);
    void DrawNoticePanel(LiveStream& stream);
    void DrawStreamConfigPanel(LiveStream& stream);
    std::vector<std::unique_ptr<LiveStream>> m_devices;
};
