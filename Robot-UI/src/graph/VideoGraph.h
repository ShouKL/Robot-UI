#pragma once
// ==========================================================================
// VideoGraph.h — 视频节点图（.video）的数据模型与序列化
// --------------------------------------------------------------------------
// 一张图 = 一组节点 + 一组有向连线；节点只有三种：
//   stream  —— 引用一个 .stream（地址/解码参数都在那边）
//   element —— 任意 GStreamer factory（tee / queue / compositor / …）
//   sink    —— 输出角色：preview（appsink）/ record（splitmuxsink）
// 运行时的展开规则见 runtime/VideoRuntime.cpp。
// ==========================================================================
#include <map>
#include <string>
#include <vector>

enum class VideoNodeType
{
    Stream = 0,   // 引用 .stream
    Element = 1,  // GStreamer 元素
    Sink = 2      // preview / record
};

struct VideoNode
{
    int           id = 0;
    VideoNodeType type = VideoNodeType::Element;
    std::string   stream;                 // type==Stream：.stream 的 name
    std::string   factory;                // type==Element：GStreamer factory
    std::string   role;                   // type==Sink：preview | record
    std::string   name;                   // 管线实例名（空则运行时生成）
    float         x = 0.0f, y = 0.0f;     // 画布坐标（随 .video 保存，撤销/重做也靠它）
    bool          hasPos = false;         // 文件里是否写了 x/y（旧文件没有：需要 .layout/网格兜底）
    std::map<std::string, std::string> props;   // 属性覆盖 / sink 参数
};

struct VideoLink
{
    int from = 0;   // 源节点 id
    int to = 0;     // 目标节点 id
};

struct VideoGraph
{
    std::vector<VideoNode> nodes;
    std::vector<VideoLink> links;

    bool Empty() const { return nodes.empty(); }
    const VideoNode* FindNode(int id) const;

    // ---- 序列化 ----
    std::string ToText() const;
    bool LoadFromText(const std::string& yaml, std::vector<std::string>* errors = nullptr);
    bool LoadFile(const std::string& path, std::vector<std::string>* errors = nullptr);

    // ---- 结构校验（不依赖 GStreamer）----
    // 返回空 = 通过；否则每行一个可读错误。
    std::vector<std::string> Validate() const;

    // 拓扑排序（供运行时展开使用；有环时返回 false）
    bool TopoOrder(std::vector<int>& order) const;
};
