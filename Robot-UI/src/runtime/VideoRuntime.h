#pragma once
// ==========================================================================
// VideoRuntime.h — 把 .video 节点图展开成一条 GStreamer 管线并运行
// --------------------------------------------------------------------------
// 展开规则：
//   stream  → 引用 .stream 的 rtspsrc…decoder…videoconvert（已解码 raw）
//   element → <factory> name=… <props>
//   sink    → preview: appsink（RGBA）；record: splitmuxsink
// 启动前做干跑校验（factory 存在、属性存在、静态 caps 相交）；
// 预览帧在 GStreamer 线程拷贝到 CPU 缓冲，由 UI 线程上传成 Walnut::Image。
// ==========================================================================
#include "..\model\Stream.h"
#include "..\graph\VideoGraph.h"

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct VideoSinkInfo
{
    std::string name;
    std::string role;   // preview | record
    int         slot = 0;
    int         width = 0;    // 最近一帧的尺寸（0 = 还没收到帧）
    int         height = 0;
};

class VideoRuntime
{
public:
    VideoRuntime();
    ~VideoRuntime();
    VideoRuntime(const VideoRuntime&) = delete;
    VideoRuntime& operator=(const VideoRuntime&) = delete;

    // 编辑器/MonitorWallPanel 共享：当前正在运行的视频图（没有则 nullptr）
    static VideoRuntime* Active();
    static void SetActive(VideoRuntime* rt);

    // 只展开 + 干跑校验，不创建管线（编辑器/测试用）
    static bool Expand(const VideoGraph& graph,
                       const std::map<std::string, LiveStream>& streams,
                       std::string& pipeline,
                       std::vector<std::string>& errors);
    // 编辑器连线预判：类型/重复/环/caps（不创建元素）
    static bool CheckLink(const VideoGraph& graph, int from, int to, std::string& why);

    bool Start(const VideoGraph& graph,
               const std::map<std::string, LiveStream>& streams,
               std::vector<std::string>& errors);
    void Stop();
    bool IsRunning() const;
    std::string DumpPipeline() const;
    std::vector<VideoSinkInfo> Sinks() const;
    // 这次运行实际用到的 .stream 名字（供 .stream 编辑器判断“是否被视频图使用”）
    std::vector<std::string> StreamNames() const;

    // UI 线程：取预览纹理（内部按需创建 Walnut::Image）
    void* PreviewTexture(const std::string& sinkName);
    // UI 线程：按 .stream 名取“这一路在正在跑的视频图里”的预览纹理（没有则 nullptr）
    void* PreviewTextureForStream(const std::string& streamName,
        int* outWidth = nullptr, int* outHeight = nullptr);
    // 测试/状态：累计收到的预览帧数
    long long PreviewFrameCount(const std::string& sinkName) const;
    // UI 线程：轮询 bus 错误
    void Update();
    std::string LastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
