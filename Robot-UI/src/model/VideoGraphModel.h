// ============================================================================
// File   : Robot-UI/src/model/VideoGraphModel.h
// Module : Model / Video
// Brief  : 声明视频节点类型、连线与 VideoGraph 图模型接口
// Details:
//   - 定义 VideoNodeType 枚举及 VideoNode、VideoLink 图元结构体
//   - VideoGraph 聚合节点与连线，声明加载、校验与拓扑排序方法
// ============================================================================
#pragma once

#include <map>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 节点类型与数据结构定义
// ----------------------------------------------------------------------------
// 标识视频流图中节点的角色类型
enum class VideoNodeType
{
    Stream = 0,
    Element = 1,
    Sink = 2
};

// 描述视频流图中的单个处理节点及其画布位置与属性
struct VideoNode
{
    int           id = 0;
    VideoNodeType type = VideoNodeType::Element;
    std::string   stream;
    std::string   factory;
    std::string   role;
    std::string   name;
    float         x = 0.0f, y = 0.0f;
    bool          hasPos = false;
    std::map<std::string, std::string> props;
};

// 表示视频流图中两个节点之间的有向连接边
struct VideoLink
{
    int from = 0;
    int to = 0;
};

// ----------------------------------------------------------------------------
// 视频流图模型
// ----------------------------------------------------------------------------
// 管理视频管线节点与连线，提供序列化、校验与拓扑排序
struct VideoGraph
{
    std::vector<VideoNode> nodes;
    std::vector<VideoLink> links;

    bool Empty() const { return nodes.empty(); }
    // 按 id 查找节点，未找到时返回空指针
    const VideoNode* FindNode(int id) const;

    // 将图结构序列化为 YAML 文本
    std::string ToText() const;
    // 从 YAML 文本加载图数据并收集校验错误
    bool LoadFromText(const std::string& yaml, std::vector<std::string>* errors = nullptr);
    // 从磁盘文件读取 YAML 并加载图数据
    bool LoadFile(const std::string& path, std::vector<std::string>* errors = nullptr);

    // 校验节点字段、连线引用及无环约束
    std::vector<std::string> Validate() const;

    // 计算图节点的拓扑序，存在环路时返回 false
    bool TopoOrder(std::vector<int>& order) const;
};
