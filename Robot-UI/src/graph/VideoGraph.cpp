// ==========================================================================
// VideoGraph.cpp — .video 的 YAML 读写与结构校验
// ==========================================================================
#include "VideoGraph.h"

#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

namespace
{
    const char* TypeName(VideoNodeType t)
    {
        switch (t)
        {
        case VideoNodeType::Stream:  return "stream";
        case VideoNodeType::Sink:    return "sink";
        default:                     return "element";
        }
    }
    bool ParseType(const std::string& s, VideoNodeType& t)
    {
        if (s == "stream")  { t = VideoNodeType::Stream;  return true; }
        if (s == "element") { t = VideoNodeType::Element; return true; }
        if (s == "sink")    { t = VideoNodeType::Sink;    return true; }
        return false;
    }
    void AddError(std::vector<std::string>* errors, const std::string& msg)
    {
        if (errors)
            errors->push_back(msg);
    }
}

const VideoNode* VideoGraph::FindNode(int id) const
{
    for (const auto& n : nodes)
        if (n.id == id)
            return &n;
    return nullptr;
}

std::string VideoGraph::ToText() const
{
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "video" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
    for (const auto& n : nodes)
    {
        out << YAML::Flow << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << n.id;
        out << YAML::Key << "type" << YAML::Value << TypeName(n.type);
        if (n.type == VideoNodeType::Stream && !n.stream.empty())
            out << YAML::Key << "stream" << YAML::Value << n.stream;
        if (n.type == VideoNodeType::Element && !n.factory.empty())
            out << YAML::Key << "factory" << YAML::Value << n.factory;
        if (n.type == VideoNodeType::Sink && !n.role.empty())
            out << YAML::Key << "role" << YAML::Value << n.role;
        if (!n.name.empty())
            out << YAML::Key << "name" << YAML::Value << n.name;
        // 坐标属于图数据：写进 .video 后，撤销/重做（整段文本快照）和
        // 没有 .layout 的机器都不会把节点丢回原点。
        out << YAML::Key << "x" << YAML::Value << (int)n.x;
        out << YAML::Key << "y" << YAML::Value << (int)n.y;
        if (!n.props.empty())
        {
            out << YAML::Key << "props" << YAML::Value << YAML::Flow << YAML::BeginMap;
            for (const auto& kv : n.props)
                out << YAML::Key << kv.first << YAML::Value << kv.second;
            out << YAML::EndMap;
        }
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
    for (const auto& l : links)
    {
        out << YAML::Flow << YAML::BeginMap
            << YAML::Key << "from" << YAML::Value << l.from
            << YAML::Key << "to" << YAML::Value << l.to
            << YAML::EndMap;
    }
    out << YAML::EndSeq;
    out << YAML::EndMap << YAML::EndMap;
    return out.good() ? std::string(out.c_str()) : std::string();
}

bool VideoGraph::LoadFromText(const std::string& yaml, std::vector<std::string>* errors)
{
    nodes.clear();
    links.clear();
    YAML::Node root;
    try
    {
        root = YAML::Load(yaml);
    }
    catch (const std::exception& e)
    {
        AddError(errors, std::string("YAML 解析失败: ") + e.what());
        return false;
    }
    try
    {
        const YAML::Node v = root["video"] ? root["video"] : root;
        if (!v || !v.IsMap())
        {
            AddError(errors, "缺少 video: 段");
            return false;
        }

        int nextId = 1;
        if (const YAML::Node ns = v["nodes"]; ns && ns.IsSequence())
        {
            for (const auto& yn : ns)
            {
                VideoNode n;
                n.id = yn["id"] ? yn["id"].as<int>() : 0;
                const std::string type = yn["type"] ? yn["type"].as<std::string>() : "element";
                if (!ParseType(type, n.type))
                {
                    AddError(errors, "节点 type 不认识: " + type);
                    continue;
                }
                n.stream = yn["stream"] ? yn["stream"].as<std::string>() : std::string();
                n.factory = yn["factory"] ? yn["factory"].as<std::string>() : std::string();
                n.role = yn["role"] ? yn["role"].as<std::string>() : std::string();
                n.name = yn["name"] ? yn["name"].as<std::string>() : std::string();
                n.x = yn["x"] ? yn["x"].as<float>() : 0.0f;
                n.y = yn["y"] ? yn["y"].as<float>() : 0.0f;
                n.hasPos = (yn["x"] || yn["y"]);
                if (const YAML::Node ps = yn["props"]; ps && ps.IsMap())
                    for (const auto& kv : ps)
                        n.props[kv.first.as<std::string>()] = kv.second.as<std::string>();
                if (n.id <= 0)
                    n.id = nextId;
                nextId = std::max(nextId, n.id + 1);
                nodes.push_back(std::move(n));
            }
        }

        if (const YAML::Node ls = v["links"]; ls && ls.IsSequence())
        {
            for (const auto& yl : ls)
            {
                VideoLink l;
                l.from = yl["from"] ? yl["from"].as<int>() : 0;
                l.to = yl["to"] ? yl["to"].as<int>() : 0;
                links.push_back(l);
            }
        }
    }
    catch (const std::exception& e)
    {
        nodes.clear();
        links.clear();
        AddError(errors, std::string("video 解析失败: ") + e.what());
        return false;
    }

    const std::vector<std::string> structure = Validate();
    if (errors)
        errors->insert(errors->end(), structure.begin(), structure.end());
    return structure.empty();
}

bool VideoGraph::LoadFile(const std::string& path, std::vector<std::string>* errors)
{
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
    {
        AddError(errors, "打不开: " + path);
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return LoadFromText(text, errors);
}

std::vector<std::string> VideoGraph::Validate() const
{
    std::vector<std::string> errors;
    // 空图是合法状态：新建工作区会先写一个空 .video，等用户往里加节点。
    // 运行侧由 StartVideoGraph 的 Empty() 判断，不把“空”当成加载失败。
    if (nodes.empty())
        return errors;
    std::set<int> ids;
    std::set<std::string> sinkNames;
    for (const auto& n : nodes)
    {
        if (n.id <= 0)
            errors.push_back("节点 id 必须 > 0");
        if (!ids.insert(n.id).second)
            errors.push_back("节点 id 重复: " + std::to_string(n.id));
        switch (n.type)
        {
        case VideoNodeType::Stream:
            if (n.stream.empty())
                errors.push_back("stream 节点缺少 stream:（节点 " + std::to_string(n.id) + "）");
            break;
        case VideoNodeType::Element:
            if (n.factory.empty())
                errors.push_back("element 节点缺少 factory:（节点 " + std::to_string(n.id) + "）");
            break;
        case VideoNodeType::Sink:
            if (n.role != "preview" && n.role != "record")
                errors.push_back("sink 节点 role 必须是 preview/record（节点 " + std::to_string(n.id) + "）");
            if (!n.name.empty() && !sinkNames.insert(n.name).second)
                errors.push_back("sink 名字重复: " + n.name);
            break;
        }
    }
    for (const auto& l : links)
    {
        if (!ids.count(l.from) || !ids.count(l.to))
            errors.push_back("连线引用了不存在的节点: " + std::to_string(l.from) + " -> " + std::to_string(l.to));
        if (l.from == l.to)
            errors.push_back("不允许自连: " + std::to_string(l.from));
    }
    // 重复连线
    std::set<std::pair<int, int>> seen;
    for (const auto& l : links)
        if (!seen.insert({ l.from, l.to }).second)
            errors.push_back("重复连线: " + std::to_string(l.from) + " -> " + std::to_string(l.to));

    std::vector<int> order;
    if (!errors.empty())
        return errors;
    if (!TopoOrder(order))
        errors.push_back("图里有环");
    return errors;
}

bool VideoGraph::TopoOrder(std::vector<int>& order) const
{
    order.clear();
    std::map<int, int> indeg;
    std::map<int, std::vector<int>> next;
    for (const auto& n : nodes)
        indeg[n.id] = 0;
    for (const auto& l : links)
    {
        if (!indeg.count(l.from) || !indeg.count(l.to))
            continue;
        next[l.from].push_back(l.to);
        ++indeg[l.to];
    }
    std::vector<int> ready;
    for (const auto& kv : indeg)
        if (kv.second == 0)
            ready.push_back(kv.first);
    std::sort(ready.begin(), ready.end());
    while (!ready.empty())
    {
        const int id = ready.front();
        ready.erase(ready.begin());
        order.push_back(id);
        for (int to : next[id])
            if (--indeg[to] == 0)
                ready.push_back(to);
        std::sort(ready.begin(), ready.end());
    }
    return order.size() == nodes.size();
}

