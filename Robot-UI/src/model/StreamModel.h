// ============================================================================
// File   : Robot-UI/src/model/StreamModel.h
// Module : Model / Stream
// Brief  : 声明视频流枚举、LiveStream 状态模型与设备管理器
// Details:
//   - 定义 CodecType、DecoderType、StreamState 等流配置与状态枚举
//   - LiveStream 封装 GStreamer 管线、jthread 重连与帧像素缓存
//   - LiveStreamManager 继承 ManagerBase，管理流设备及序列化接口
// ============================================================================
#pragma once

#include "core/Core.h"
#include <chrono>
#include <map>
#include <stop_token>
#include <thread>
#include <vector>
#include <string>
namespace Walnut { class Image; }
#include "core/RenameNotifier.h"
extern "C" {
#include <gst/gst.h>
#include <gst/app/gstappsink.h>
}

// ----------------------------------------------------------------------------
// 枚举与基础类型定义
// ----------------------------------------------------------------------------
// 定义视频流支持的编码格式类型
enum CodecType { H264 = 0, H265 = 1, H265_PLUS = 2 };
// 定义主码流与子码流通道类型
enum StreamType { Main = 0, Sub = 1 };
// 定义视频解码后端类型，支持软件解码、硬解与自动回退
enum DecoderType {
    SOFTWARE = 0,
    NVIDIA_HW = 1,
    D3D11_VA = 2,
    INTEL_QSV = 3,
    AUTO_DECODER = 4
};
// 定义 RTSP 拉流底层传输协议类型
enum TransportProto { TCP = 0, UDP = 1 };
// 定义 GStreamer rtspsrc 的抖动缓冲模式
enum BufferMode { AUTO = 0, SLAVE = 1, BUFFER = 2, SYNC = 3 };
// 定义相机品牌预设以决定默认 RTSP 路径拼接规则
enum CameraBrand { HIKVISION = 0, DAHUA = 1, CUSTOM = 2 };
// 表示视频流连接与推拉流生命周期的状态机枚举
enum class StreamState
{
    Idle,
    Connecting,
    Connected,
    Closing,
    Failed
};

// ----------------------------------------------------------------------------
// 单路视频流模型
// ----------------------------------------------------------------------------
// 封装单路 RTSP 视频流的配置、GStreamer 管线与帧纹理状态
class LiveStream {
public:

    // ----------------------------------------------------------------------------
    // 连接参数与解码配置
    // ----------------------------------------------------------------------------
    int  id = 0;
    std::atomic<bool> isStreaming{ false };
    bool isSelected = false;
    char name[128] = "";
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
    int retry = 2;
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
    std::map<std::string, std::string> props;
    std::string pipelineOverride;

    // ----------------------------------------------------------------------------
    // 构造与生命周期控制
    // ----------------------------------------------------------------------------
    LiveStream();
    ~LiveStream();
    LiveStream(const LiveStream& other);
    LiveStream& operator=(const LiveStream& other);
    LiveStream(LiveStream&& other);
    LiveStream& operator=(LiveStream&& other);
    // 同步建立 GStreamer 拉流管线并支持通过 stop_token 取消
    bool Open(std::stop_token stop = {});
    // 启动后台重连线程按指定次数和间隔尝试建链
    void TryOpen(int maxRetries = 2, int intervalMs = 800);
    // 关闭拉流管线并停止重连，manual 区分手动断开与异常断开
    void Close(bool manual = false);
    // 请求中止当前正在进行的异步建链流程
    void CancelConnect();
    // 停止后台自动重连线程并等待其退出
    void StopAutoReconnect();
    // 在主线程每帧同步新解码帧到 GPU 纹理并统计 FPS
    void Update();
    StreamState State() const { return m_state.load(std::memory_order_acquire); }
    bool IsConnecting() const { return State() == StreamState::Connecting; }
    int  GetConnectAttempt() const { return m_connectAttempt.load(std::memory_order_relaxed); }
    int  GetConnectTotal()   const { return m_connectTotal.load(std::memory_order_relaxed); }
    // 判断是否在曾经成功推流后发生非主动的意外掉线
    bool IsUnexpectedDisconnect() const {
        const StreamState s = State();
        // 排除正在建链和正在关闭阶段，避免连接切换期误报掉线
        return m_wasStreaming.load(std::memory_order_acquire) &&
            !isStreaming.load(std::memory_order_acquire) &&
            s != StreamState::Connecting && s != StreamState::Closing;
    }
    // 返回用于 ImGui 渲染的 Vulkan 纹理描述符集
    void* GetDescriptorSet() const;
    bool IsReady() const { return m_image != nullptr; }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    int GetFPS() const { return m_currentFPS; }
    std::string GetLastErrorMsg() const;
    // 根据当前配置或覆写字符串生成完整 GStreamer 管线描述
    std::string BuildPipelineString() const;
    // 仅构建用于探活或解复用前端的源端管线字符串
    std::string BuildSourcePipelineString() const;
    // 根据当前品牌参数或自定义地址拼装完整流媒体 URL
    std::string GetUrl() const;
    void        SetUrl(const std::string& u);
    std::string GetCodecName() const;
    std::string GetTransportName() const;
    std::string GetDecoderName() const;
    // 按名称或常见别名解析并设置解码器类型
    void        SetDecoderByName(const std::string& name);
private:

    // ----------------------------------------------------------------------------
    // 内部回调与线程同步
    // ----------------------------------------------------------------------------
    // GStreamer appsink 新帧回调，在流线程中拷贝像素并唤醒渲染
    static GstFlowReturn OnNewSample(GstAppSink* sink, gpointer user_data);
    // 在管线锁保护下向 GStreamer 发送关闭信号并安全释放资源
    void CloseInternal(GstClockTime timeout);
    // 后台连接循环线程入口，负责按间隔执行重试与状态更新
    void ConnectLoop(std::stop_token stop, int totalAttempts, int intervalMs);
    void StopConnectThread();
    void SetError(const std::string& msg);

    // ----------------------------------------------------------------------------
    // 管线、线程同步与帧缓冲成员
    // ----------------------------------------------------------------------------
    GstElement* m_pipeline = nullptr;
    std::mutex m_pipeMutex;
    std::atomic<StreamState> m_state{ StreamState::Idle };
    std::jthread      m_connectThread;
    std::atomic<bool> m_hasError{ false };
    std::atomic<bool> m_wasStreaming{ false };
    std::atomic<bool> m_clearImage{ false };
    std::atomic<bool> m_sampleSeen{ false };
    std::atomic<int>  m_connectAttempt{ 0 };
    std::atomic<int>  m_connectTotal{ 0 };
    std::chrono::steady_clock::time_point m_connectingStart{};
    std::mutex m_mutex;
    std::vector<uint8_t> m_pixels;
    std::vector<uint8_t> m_localBuffer;
    int m_width = 0, m_height = 0;
    bool m_hasNewFrame = false;
    int m_frameCount = 0;
    int m_currentFPS = 0;
    double m_lastFpsTime = 0.0;
    mutable std::mutex m_errorMutex;
    std::string m_lastErrorMsg;
    std::shared_ptr<Walnut::Image> m_image = nullptr;
    bool m_previewActive = false;
};

// ----------------------------------------------------------------------------
// 管线辅助、属性反射与序列化接口
// ----------------------------------------------------------------------------
// 检测运行环境是否具备指定硬件或软件解码器插件
bool IsDecoderAvailable(DecoderType type, CodecType codec);
// 描述单个 GStreamer 元素属性的名称、默认值与 GType 类型
struct StreamPropRow { std::string name; std::string def; GType type = G_TYPE_NONE; };
// 查询并缓存指定 GStreamer 元素工厂的所有可编辑属性
const std::vector<StreamPropRow>& StreamElementProps(const std::string& factory);
// 根据流配置与编码类型返回对应的 GStreamer 解码器工厂名
std::string StreamDecoderFactory(const LiveStream& s, const std::string& codec);
// 检查 GStreamer 运行时环境是否已完成初始化且可用
bool IsGstAvailable();
// 绘制单路视频流的通用属性编辑表单，返回是否有参数变更
bool DrawLiveStreamProperties(LiveStream& stream);

// 从指定路径的 YAML 文件加载并解析视频流配置
bool LoadStreamFile(const std::string& path, LiveStream& out);
// 从内存 YAML 字符串解析视频流配置
bool LoadStreamText(const std::string& text, const std::string& name, LiveStream& out);
// 将视频流配置序列化并原子写入指定文件路径
bool SaveStreamFile(const std::string& path, const LiveStream& s);
// 将 LiveStream 配置序列化为 YAML 字符串
std::string SerializeStreamText(const LiveStream& s);

// ----------------------------------------------------------------------------
// 多路视频流管理器
// ----------------------------------------------------------------------------
// 管理多路 LiveStream 实例列表，提供增删改、序列化与配置面板绘制
class LiveStreamManager : public ManagerBase {
public:
    LiveStreamManager();
    ~LiveStreamManager();
    // 新增默认视频流配置项并在列表为空时设为选中
    void AddItem() override;
    // 按 ID 移除流实例，至少保留一项且移除前先关闭活动流
    void RemoveItem(int id) override;
    // 重命名指定流实例并广播名称变更通知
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
    // 绘制当前选中视频流的完整配置界面与实时预览区域
    void DrawContent() override;
    // 将当前选中视频流信息导出为剪贴板 YAML 字符串
    std::string ClipboardCopySelected() override;
    // 解析剪贴板 YAML 并克隆生成不重名的新流实例
    void        ClipboardPaste(const std::string& yaml) override;
    // 导出所有已配置流实例的拷贝列表用于持久化
    std::vector<LiveStream> GetAllItems() const;
    // 从配置列表重建所有流实例并尽量保持原选中项
    void LoadItems(const std::vector<LiveStream>& configs);
    // 关闭所有活动流并将列表重置为单个默认项
    void ResetToDefault();
    // 批量触发所有已配置视频流的连接流程
    void ConnectAll();
    // 批量关闭所有正在运行或连接中的视频流
    void DisconnectAll();
private:

    // ----------------------------------------------------------------------------
    // 私有面板绘制辅助
    // ----------------------------------------------------------------------------
    // 绘制相机品牌、地址、传输协议与凭据等流源设置控件
    void DrawSourceSettings(LiveStream& stream);
    // 绘制底层 GStreamer 插件的动态高级属性表格
    void DrawAllProperties(LiveStream& stream);
    // 绘制流状态摘要卡片及连接控制操作按钮
    void DrawStreamHeaderCard(LiveStream& stream);
    // 绘制单路视频流的完整参数配置分区面板
    void DrawStreamConfigPanel(LiveStream& stream);
    std::vector<std::unique_ptr<LiveStream>> m_devices;
};
