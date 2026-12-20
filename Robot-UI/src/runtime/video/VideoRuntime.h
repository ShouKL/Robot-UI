// ============================================================================
// File   : Robot-UI/src/runtime/video/VideoRuntime.h
// Module : Runtime / Video
// Brief  : 声明视频运行时管理类 VideoRuntime 及输出节点信息结构体 VideoSinkInfo
// Details:
//   - VideoSinkInfo 记录输出节点的名称、角色、槽位索引及图像宽高
//   - VideoRuntime 提供静态方法 Active/SetActive、Expand 与 CheckLink
//   - 定义 Start、Stop、PreviewTexture、Update 与 LastError 等实例接口
// ============================================================================
#pragma once

#include "model/StreamModel.h"
#include "model/VideoGraphModel.h"

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <vector>

// 描述视频管线单个输出端点的名称、角色、槽位及当前帧尺寸
struct VideoSinkInfo
{
    std::string name;
    std::string role;
    int         slot = 0;
    int         width = 0;
    int         height = 0;
};

// 管理基于 GStreamer 的视频处理管线生命周期与纹理预览输出
class VideoRuntime
{
public:
    VideoRuntime();
    ~VideoRuntime();
    VideoRuntime(const VideoRuntime&) = delete;
    VideoRuntime& operator=(const VideoRuntime&) = delete;

    // ----------------------------------------------------------------------------
    // 全局实例与静态图校验
    // ----------------------------------------------------------------------------
    static VideoRuntime* Active();
    static void SetActive(VideoRuntime* rt);

    // 将视频图与流配置展开为可执行的 GStreamer 管线描述字符串
    static bool Expand(const VideoGraph& graph,
                       const std::map<std::string, LiveStream>& streams,
                       std::string& pipeline,
                       std::vector<std::string>& errors);
    // 检查两节点间连线是否合法、无环且 caps 兼容
    static bool CheckLink(const VideoGraph& graph, int from, int to, std::string& why);

    // ----------------------------------------------------------------------------
    // 管线生命周期控制
    // ----------------------------------------------------------------------------
    // 根据当前视频图启动 GStreamer 管线并收集构建期错误
    bool Start(const VideoGraph& graph,
               const std::map<std::string, LiveStream>& streams,
               std::vector<std::string>& errors);
    // 同步停止运行中的管线并释放所有 GStreamer 与纹理资源
    void Stop();
    bool IsRunning() const;
    std::string DumpPipeline() const;
    std::vector<VideoSinkInfo> Sinks() const;
    std::vector<std::string> StreamNames() const;

    // ----------------------------------------------------------------------------
    // 预览纹理与总线轮询
    // ----------------------------------------------------------------------------
    // 获取指定预览端点的 GPU 纹理句柄，有新帧时同步上传像素
    void* PreviewTexture(const std::string& sinkName);
    // 根据流名称获取对应预览端点的 GPU 纹理句柄及帧宽高
    void* PreviewTextureForStream(const std::string& streamName,
        int* outWidth = nullptr, int* outHeight = nullptr);
    long long PreviewFrameCount(const std::string& sinkName) const;
    // 轮询管线总线错误与 EOS 事件并更新最近错误信息
    void Update();
    std::string LastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_Impl;
};
