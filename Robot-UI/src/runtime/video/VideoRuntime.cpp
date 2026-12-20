// ============================================================================
// File   : Robot-UI/src/runtime/video/VideoRuntime.cpp
// Module : Runtime / Video
// Brief  : 实现 VideoRuntime 的视频图校验、GStreamer 管线构建与多路帧渲染
// Details:
//   - Builder 校验 VideoGraph 与节点 Caps 并生成含自动分支的管线串
//   - Expand、CheckLink、Start 与 LastError 负责展开、连线检查及错误汇报
//   - Impl 与 SinkState 维护多路预览帧缓冲、纹理及总线错误与 EOS 状态
// ============================================================================
#include "runtime/video/VideoRuntime.h"

#include "Walnut/Image.h"

#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

namespace
{
    const char* kPreviewFormat = "RGBA";

    // ----------------------------------------------------------------------------
    // GStreamer 辅助工具
    // ----------------------------------------------------------------------------
    // 按 GStreamer 管线语法对含特殊字符的属性值加引号并转义
    std::string Quote(const std::string& v)
    {
        if (!v.empty() && v.find_first_of(" ,!\"[]()\\\\") == std::string::npos)
            return v;
        std::string out = "\"";
        for (char c : v)
        {
            if (c == '"' || c == '\\')
                out += '\\';
            out += c;
        }
        out += '"';
        return out;
    }
    // 将节点名称清洗为仅含字母数字与下划线的合法元素名
    std::string Sanitize(const std::string& s)
    {
        std::string out;
        for (char c : s)
            out += (std::isalnum((unsigned char)c) || c == '_') ? c : '_';
        if (out.empty())
            out = "n";
        return out;
    }
    const char* CodecName(const LiveStream& s)
    {
        return s.codec == CodecType::H265 || s.codec == CodecType::H265_PLUS ? "h265" : "h264";
    }

    // 查询元素工厂指定方向的合并 Caps 调用方需释放返回值
    GstCaps* FactoryCaps(const std::string& factory, GstPadDirection dir)
    {
        GstElementFactory* f = gst_element_factory_find(factory.c_str());
        if (!f)
            return nullptr;
        GstCaps* acc = gst_caps_new_empty();
        for (const GList* it = gst_element_factory_get_static_pad_templates(f); it; it = it->next)
        {
            GstStaticPadTemplate* t = (GstStaticPadTemplate*)it->data;
            if (t->direction != dir)
                continue;
            GstCaps* c = gst_static_pad_template_get_caps(t);
            // gst_caps_merge 会接管参数 c 的所有权无需手动释放
            acc = gst_caps_merge(acc, c);
        }
        gst_object_unref(f);
        return acc;
    }
    // 检查 GStreamer 元素工厂是否支持按需请求的 sink pad
    bool HasRequestSink(const std::string& factory)
    {
        GstElementFactory* f = gst_element_factory_find(factory.c_str());
        if (!f)
            return false;
        bool found = false;
        for (const GList* it = gst_element_factory_get_static_pad_templates(f); it; it = it->next)
        {
            GstStaticPadTemplate* t = (GstStaticPadTemplate*)it->data;
            if (t->direction == GST_PAD_SINK && t->presence == GST_PAD_REQUEST)
            {
                found = true;
                break;
            }
        }
        gst_object_unref(f);
        return found;
    }

    // ----------------------------------------------------------------------------
    // 管线布局数据结构
    // ----------------------------------------------------------------------------
    // 描述管线输出端点的元素名角色与预览槽位索引
    struct SinkSpec
    {
        std::string name;
        std::string role;
        int         slot = 0;
    };

    // 封装构建后的 GStreamer 管线字符串与活跃节点及输出映射
    struct Layout
    {
        std::string pipeline;
        std::vector<SinkSpec> sinks;
        std::map<int, std::string> names;
        std::set<int> activeNodes;
    };

    // ----------------------------------------------------------------------------
    // VideoGraph 管线构建器
    // ----------------------------------------------------------------------------
    // 负责将 VideoGraph 校验并编译为可执行的 GStreamer 管线布局
    class Builder
    {
    public:
        Builder(const VideoGraph& g, const std::map<std::string, LiveStream>& streams,
            std::vector<std::string>& errors)
            : m_Graph(g), m_Streams(streams), m_Errors(errors) {}

        // 依次执行图校验能力匹配片段构建与拼接并输出管线布局
        bool Build(Layout& out)
        {
            // 确保在调用任何元素工厂或 Caps 查询前初始化 GStreamer
            gst_init(nullptr, nullptr);
            const std::vector<std::string> structural = m_Graph.Validate();
            if (!structural.empty())
            {
                m_Errors.insert(m_Errors.end(), structural.begin(), structural.end());
                return false;
            }
            if (!Collect())
                return false;
            if (!ValidateCaps())
                return false;
            if (!MakeSegments())
                return false;
            if (!Assemble())
                return false;
            out.pipeline = m_Pipeline;
            out.sinks = m_Sinks;
            out.names = m_Names;
            out.activeNodes = m_ActiveNodes;
            return true;
        }

    private:
        const VideoGraph& m_Graph;
        const std::map<std::string, LiveStream>& m_Streams;
        std::vector<std::string>& m_Errors;
        std::map<int, int> m_Indeg;
        std::map<int, int> m_Outdeg;
        std::map<int, std::vector<int>> m_Next;
        std::set<int> m_ActiveNodes;
        std::map<int, std::string> m_Seg;
        std::map<int, std::string> m_Names;
        std::map<int, std::string> m_BranchNames;
        std::set<std::string> m_UsedNames;
        std::vector<SinkSpec> m_Sinks;
        std::string m_Pipeline;

        void Error(const std::string& msg)
        {
            m_Errors.push_back(msg);
        }
        // 基于清洗后的基础名生成管线内全局唯一的 GStreamer 元素名
        std::string UniqueName(const std::string& base)
        {
            std::string name = Sanitize(base);
            std::string candidate = name;
            int n = 2;
            while (!m_UsedNames.insert(candidate).second)
                candidate = name + "_" + std::to_string(n++);
            return candidate;
        }

        // ----------------------------------------------------------------------------
        // 图拓扑筛选与校验
        // ----------------------------------------------------------------------------
        // 筛选从 Stream 可达 Sink 的活跃子图并校验出入度与环路
        bool Collect()
        {
            std::map<int, std::vector<int>> fwd, rev;
            for (const auto& l : m_Graph.links)
            {
                fwd[l.from].push_back(l.to);
                rev[l.to].push_back(l.from);
            }
            auto bfs = [](const std::vector<int>& seeds, const std::map<int, std::vector<int>>& adj) {
                std::set<int> vis(seeds.begin(), seeds.end());
                std::vector<int> q = seeds;
                for (size_t qi = 0; qi < q.size(); ++qi)
                {
                    const auto it = adj.find(q[qi]);
                    if (it == adj.end()) continue;
                    for (int nxt : it->second)
                        if (vis.insert(nxt).second)
                            q.push_back(nxt);
                }
                return vis;
            };
            std::vector<int> streamSeeds, sinkSeeds;
            for (const auto& n : m_Graph.nodes)
            {
                if (n.type == VideoNodeType::Stream) streamSeeds.push_back(n.id);
                else if (n.type == VideoNodeType::Sink) sinkSeeds.push_back(n.id);
            }
            // 仅保留同时从 Stream 出发可达且能逆向抵达 Sink 的交集节点
            const std::set<int> fromStream = bfs(streamSeeds, fwd);
            const std::set<int> toSink = bfs(sinkSeeds, rev);
            m_ActiveNodes.clear();
            for (int id : fromStream)
                if (toSink.count(id))
                    m_ActiveNodes.insert(id);

            const int ignored = (int)m_Graph.nodes.size() - (int)m_ActiveNodes.size();
            if (ignored > 0)
                WL_INFO_TAG("VIDEO", "忽略 {} 个未接入有效链路的孤立/悬空节点", ignored);
            if (m_ActiveNodes.empty())
            {
                Error("没有从 stream 连接到 sink 的有效视频链路");
                return false;
            }

            for (int id : m_ActiveNodes)
            {
                m_Indeg[id] = 0;
                m_Outdeg[id] = 0;
            }
            for (const auto& l : m_Graph.links)
            {
                if (!m_ActiveNodes.count(l.from) || !m_ActiveNodes.count(l.to))
                    continue;
                m_Next[l.from].push_back(l.to);
                ++m_Outdeg[l.from];
                ++m_Indeg[l.to];
            }
            for (const auto& n : m_Graph.nodes)
            {
                if (!m_ActiveNodes.count(n.id))
                    continue;
                if (n.type == VideoNodeType::Sink && m_Outdeg[n.id] > 0)
                    Error("sink 节点不能再有出边: " + std::to_string(n.id));
                if (n.type == VideoNodeType::Sink && m_Indeg[n.id] > 1)
                    Error("sink 节点不能有多个输入: " + std::to_string(n.id));
                if (n.type == VideoNodeType::Stream && m_Indeg[n.id] != 0)
                    Error("stream 节点不能有输入: " + std::to_string(n.id));
                // 多路汇聚仅允许落在拥有 request sink pad 的元素节点上
                if (m_Indeg[n.id] > 1)
                {
                    if (n.type != VideoNodeType::Element)
                        Error("只有 element 支持多输入: " + std::to_string(n.id));
                    else if (!HasRequestSink(n.factory))
                        Error("元素没有请求 sink pad，不能多输入: " + n.factory);
                }
                if (m_Outdeg[n.id] > 1)
                {
                    if (n.type == VideoNodeType::Sink)
                        Error("sink 不能分叉: " + std::to_string(n.id));
                }
            }
            if (!m_Errors.empty())
                return false;
            std::vector<int> order;
            // 通过拓扑排序检查图结构中是否存在有向环
            if (!m_Graph.TopoOrder(order))
            {
                Error("图里有环");
                return false;
            }
            return true;
        }
        // 沿活跃边检查上下游节点的 GStreamer Caps 是否能够相交
        bool ValidateCaps()
        {
            auto srcCaps = [&](const VideoNode& n) -> GstCaps* {
                if (n.type == VideoNodeType::Element)
                    return FactoryCaps(n.factory, GST_PAD_SRC);
                // Stream 源端与 Sink 端默认按 video/x-raw 参与 Caps 协商
                if (n.type == VideoNodeType::Stream)
                    return gst_caps_from_string("video/x-raw");
                return nullptr;
                };
            auto sinkCaps = [&](const VideoNode& n) -> GstCaps* {
                if (n.type == VideoNodeType::Element)
                {
                    GstElementFactory* f = gst_element_factory_find(n.factory.c_str());
                    if (!f)
                    {
                        Error("GStreamer 元素不存在: " + n.factory);
                        return nullptr;
                    }
                    gst_object_unref(f);
                    return FactoryCaps(n.factory, GST_PAD_SINK);
                }
                if (n.type == VideoNodeType::Sink)
                    return gst_caps_from_string("video/x-raw");
                return nullptr;
                };
            for (const auto& l : m_Graph.links)
            {
                if (!m_ActiveNodes.count(l.from) || !m_ActiveNodes.count(l.to))
                    continue;
                const VideoNode* a = m_Graph.FindNode(l.from);
                const VideoNode* b = m_Graph.FindNode(l.to);
                if (!a || !b)
                    continue;
                GstCaps* ac = srcCaps(*a);
                GstCaps* bc = sinkCaps(*b);
                if (ac && bc)
                {
                    // 任一端为空 Caps 时放行以兼容动态 pad 或未声明模板的元素
                    const bool ok = gst_caps_is_empty(ac) || gst_caps_is_empty(bc) ||
                        gst_caps_can_intersect(ac, bc);
                    if (!ok)
                        Error("caps 不相容: " + std::to_string(l.from) + " -> " + std::to_string(l.to));
                }
                if (ac) gst_caps_unref(ac);
                if (bc) gst_caps_unref(bc);
            }
            return m_Errors.empty();
        }

        // ----------------------------------------------------------------------------
        // 节点片段与输出配置
        // ----------------------------------------------------------------------------
        // 校验活跃节点属性并生成对应的 GStreamer 管线文本片段
        bool MakeSegments()
        {
            for (const auto& n : m_Graph.nodes)
            {
                if (!m_ActiveNodes.count(n.id))
                    continue;
                if (n.type == VideoNodeType::Stream)
                {
                    const auto it = m_Streams.find(n.stream);
                    if (it == m_Streams.end())
                    {
                        Error("引用的 .stream 不存在: " + n.stream);
                        continue;
                    }
                    if (it->second.GetUrl().empty())
                    {
                        Error(".stream 没有 url: " + n.stream);
                        continue;
                    }
                    m_Seg[n.id] = it->second.BuildSourcePipelineString();
                    // Stream 节点出度大于 1 时自动串联 tee 以分发多路下游
                    if (m_Outdeg[n.id] > 1)
                    {
                        const std::string tn = UniqueName("autotee_" + std::to_string(n.id));
                        m_Seg[n.id] += " ! tee name=" + tn;
                        m_BranchNames[n.id] = tn;
                    }
                }
                else if (n.type == VideoNodeType::Element)
                {
                    GstElementFactory* f = gst_element_factory_find(n.factory.c_str());
                    if (!f)
                    {
                        Error("GStreamer 元素不存在: " + n.factory);
                        continue;
                    }
                    // 实例化临时探测元素校验属性是否存在并跳过级联子属性
                    GstElement* probe = gst_element_factory_make(n.factory.c_str(), nullptr);
                    if (probe)
                    {
                        GObjectClass* klass = G_OBJECT_GET_CLASS(probe);
                        for (const auto& kv : n.props)
                        {
                            if (kv.first == "name")
                                continue;
                            if (kv.first.find("::") != std::string::npos)
                                continue;
                            if (!g_object_class_find_property(klass, kv.first.c_str()))
                                Error("元素 " + n.factory + " 没有属性 " + kv.first);
                        }
                        gst_object_unref(probe);
                    }
                    gst_object_unref(f);

                    const std::string name = n.name.empty()
                        ? UniqueName("e" + std::to_string(n.id))
                        : UniqueName(n.name);
                    m_Names[n.id] = name;
                    std::string seg = n.factory + " name=" + name;
                    for (const auto& kv : n.props)
                        if (kv.first != "name")
                            seg += " " + kv.first + "=" + Quote(kv.second);
                    m_Seg[n.id] = seg;
                    // 元素出度大于 1 时若非原生 tee 则自动追加 tee 分支节点
                    if (m_Outdeg[n.id] > 1)
                    {
                        if (n.factory == "tee")
                            m_BranchNames[n.id] = name;
                        else
                        {
                            const std::string tn = UniqueName("autotee_" + std::to_string(n.id));
                            m_Seg[n.id] += " ! tee name=" + tn;
                            m_BranchNames[n.id] = tn;
                        }
                    }
                }
                else if (n.type == VideoNodeType::Sink)
                {
                    const std::string name = n.name.empty()
                        ? UniqueName(n.role + "_" + std::to_string(n.id))
                        : UniqueName(n.name);
                    m_Names[n.id] = name;
                    if (n.role == "preview")
                    {
                        auto prop = [&](const char* k, const std::string& def) {
                            const auto it = n.props.find(k);
                            return it == n.props.end() ? def : it->second;
                            };
                        // 预览端转为 RGBA 并配置丢帧非同步 appsink 以降低渲染延迟
                        std::string seg = "videoconvert ! video/x-raw,format=" + std::string(kPreviewFormat) +
                            " ! appsink name=" + name + " emit-signals=true sync=" +
                            prop("sync", "false") + " async=false max-buffers=" + prop("max-buffers", "1") +
                            " drop=" + prop("drop", "true");
                        m_Seg[n.id] = seg;
                        SinkSpec spec;
                        spec.name = name;
                        spec.role = n.role;
                        spec.slot = n.props.count("slot") ? std::atoi(n.props.at("slot").c_str()) : 0;
                        m_Sinks.push_back(spec);
                    }
                    else
                    {
                        const std::string path = n.props.count("path") ? n.props.at("path") : "recordings";
                        const std::string fmt = n.props.count("format") ? n.props.at("format") : "mp4";
                        const std::string enc = n.props.count("encoder") ? n.props.at("encoder") : "x264enc";
                        const int splitSec = n.props.count("split_sec") ? std::atoi(n.props.at("split_sec").c_str()) : 0;
                        const int fps = n.props.count("fps") ? std::atoi(n.props.at("fps").c_str()) : 30;
                        std::string encProps;
                        // 分段录制时按 split_sec 与帧率绑定关键帧间隔确保准点切片
                        if (enc == "x264enc")
                        {
                            encProps = " tune=zerolatency speed-preset=ultrafast";
                            if (splitSec > 0)
                                encProps += " key-int-max=" + std::to_string(splitSec * std::max(1, fps));
                        }
                        else if (enc == "nvh264enc")
                        {
                            encProps = " preset=llhp";
                            if (splitSec > 0)
                                encProps += " gop-size=" + std::to_string(splitSec * std::max(1, fps));
                        }
                        const std::string base = "queue ! videoconvert ! video/x-raw,format=I420 ! " + enc + encProps +
                            " ! h264parse ! ";
                        std::string seg;
                        if (splitSec > 0)
                        {
                            const std::string loc = path + "/" + name + "_%05d." + fmt;
                            // 启用 splitmuxsink 分段录制并将秒数转换为纳秒级时长
                            seg = base + "splitmuxsink name=" + name + " async-handling=true location=" +
                                Quote(loc) + " max-size-time=" + std::to_string((long long)splitSec * 1000000000LL) +
                                " muxer-factory=" + (fmt == "mkv" ? "matroskamux" : "mp4mux");
                        }
                        else
                        {
                            const std::string loc = path + "/" + name + "." + fmt;
                            seg = base + (fmt == "mkv" ? "matroskamux" : "mp4mux") +
                                " ! filesink name=" + name + " location=" + Quote(loc) + " sync=false async=false";
                        }
                        m_Seg[n.id] = seg;
                        SinkSpec spec;
                        spec.name = name;
                        spec.role = n.role;
                        m_Sinks.push_back(spec);
                    }
                }
            }
            return m_Errors.empty();
        }

        // ----------------------------------------------------------------------------
        // 分支汇聚与管线拼接
        // ----------------------------------------------------------------------------
        // 解析汇聚 pad 编号并沿拓扑分支拼接完整 GStreamer 管线链
        bool Assemble()
        {
            // 按图边声明顺序为多输入汇聚节点预先分配 sink_N 索引
            std::map<std::pair<int, int>, int> padIndex;
            for (const auto& n : m_Graph.nodes)
            {
                if (!m_ActiveNodes.count(n.id) || m_Indeg[n.id] <= 1)
                    continue;
                int idx = 0;
                for (const auto& l : m_Graph.links)
                    if (l.to == n.id && m_ActiveNodes.count(l.from))
                        padIndex[{n.id, l.from}] = idx++;
            }

            std::vector<std::string> chains;
            std::set<int> started;
            // 沿单向链路递归拼接并在分叉点或汇聚点处切分为独立链条
            std::function<void(int, const std::string&)> walk = [&](int id, const std::string& prefix) {
                if (!m_Seg.count(id))
                    return;
                std::string chain = prefix;
                if (!chain.empty())
                    chain += " ! ";
                chain += m_Seg[id];
                started.insert(id);

                const auto it = m_Next.find(id);
                if (it == m_Next.end() || it->second.empty())
                {
                    chains.push_back(chain);
                    return;
                }
                if (it->second.size() == 1)
                {
                    const int child = it->second.front();
                    // 下游为多输入节点时显式连接对应 sink_N pad 后结束本链
                    if (m_Indeg[child] > 1)
                    {
                        const int pad = padIndex[{child, id}];
                        chain += " ! " + m_Names[child] + ".sink_" + std::to_string(pad);
                        chains.push_back(chain);
                    }
                    else
                        walk(child, chain);
                    return;
                }
                chains.push_back(chain);
                // 分叉节点自身先成链再以名称点号语法引出各条下游分支
                const std::string branchName = m_BranchNames.count(id) ? m_BranchNames[id] : m_Names[id];
                for (int child : it->second)
                {
                    if (m_Indeg[child] > 1)
                    {
                        const int pad = padIndex[{child, id}];
                        chains.push_back(branchName + ". ! " + m_Names[child] +
                            ".sink_" + std::to_string(pad));
                    }
                    else
                        walk(child, branchName + ".");
                }
                };

            // 优先从起点或合流节点展开各链，再兜底处理剩余节点
            for (const auto& n : m_Graph.nodes)
            {
                if (!m_ActiveNodes.count(n.id) || started.count(n.id))
                    continue;
                if (m_Indeg[n.id] == 0 || m_Indeg[n.id] > 1)
                    walk(n.id, std::string());
            }
            for (const auto& n : m_Graph.nodes)
                if (m_ActiveNodes.count(n.id) && !started.count(n.id))
                    walk(n.id, std::string());
            if (started.size() != m_ActiveNodes.size())
                Error("有节点没有被展开（可能断开或成环）");
            for (size_t i = 0; i < chains.size(); ++i)
            {
                if (i)
                    m_Pipeline += " ";
                m_Pipeline += chains[i];
            }
            return m_Errors.empty();
        }
    };
}

// ----------------------------------------------------------------------------
// 运行时内部状态
// ----------------------------------------------------------------------------
// 单个预览或录制输出端点的状态与最新帧像素缓存
struct SinkState
{
    std::string name;
    std::string role;
    int         slot = 0;
    GstElement* appsink = nullptr;
    std::mutex  mutex;
    std::vector<uint8_t> pixels;
    int         width = 0;
    int         height = 0;
    bool        hasNew = false;
    std::atomic<long long> frames{ 0 };
    std::shared_ptr<Walnut::Image> image;
};

// 封装 GStreamer 管线、总线、端点列表与线程安全状态
struct VideoRuntime::Impl
{
    GstElement* pipeline = nullptr;
    GstBus*     bus = nullptr;
    std::string pipelineText;
    std::vector<std::unique_ptr<SinkState>> sinks;
    std::vector<std::string> streamNames;
    std::map<std::string, std::string> streamPreviewSink;
    std::atomic<bool> running{ false };
    mutable std::mutex mutex;
    std::string lastError;
};

namespace
{
    // ----------------------------------------------------------------------------
    // 视频帧采样回调
    // ----------------------------------------------------------------------------
    // appsink 新样本回调，提取 RGBA 像素并更新帧计数
    GstFlowReturn OnNewSample(GstAppSink* sink, gpointer user)
    {
        SinkState* st = (SinkState*)user;
        if (!st)
            return GST_FLOW_OK;
        GstSample* sample = gst_app_sink_pull_sample(sink);
        if (!sample)
            return GST_FLOW_OK;
        GstCaps* caps = gst_sample_get_caps(sample);
        GstBuffer* buf = gst_sample_get_buffer(sample);
        if (caps && buf)
        {
            GstStructure* s = gst_caps_get_structure(caps, 0);
            int w = 0, h = 0;
            if (s && gst_structure_get_int(s, "width", &w) && gst_structure_get_int(s, "height", &h) &&
                w > 0 && h > 0)
            {
                GstMapInfo map;
                if (gst_buffer_map(buf, &map, GST_MAP_READ))
                {
                    // 按 RGBA 四通道校验字节长度后再加锁拷贝像素数据
                    const size_t need = (size_t)w * (size_t)h * 4;
                    if (map.size >= need)
                    {
                        std::lock_guard<std::mutex> lock(st->mutex);
                        st->pixels.assign(map.data, map.data + need);
                        st->width = w;
                        st->height = h;
                        st->hasNew = true;
                        ++st->frames;
                    }
                    gst_buffer_unmap(buf, &map);
                }
            }
        }
        gst_sample_unref(sample);
        return GST_FLOW_OK;
    }
}

namespace
{
    VideoRuntime* g_ActiveRuntime = nullptr;
}

VideoRuntime* VideoRuntime::Active()
{
    return g_ActiveRuntime;
}
void VideoRuntime::SetActive(VideoRuntime* rt)
{
    g_ActiveRuntime = rt;
}

VideoRuntime::VideoRuntime() : m_Impl(std::make_unique<Impl>()) {}
VideoRuntime::~VideoRuntime() { Stop(); }

// ----------------------------------------------------------------------------
// 管线校验与生命周期管理
// ----------------------------------------------------------------------------
// 基于视频图与实时流配置展开生成 GStreamer 管线文本
bool VideoRuntime::Expand(const VideoGraph& graph,
    const std::map<std::string, LiveStream>& streams,
    std::string& pipeline,
    std::vector<std::string>& errors)
{
    Layout layout;
    Builder builder(graph, streams, errors);
    if (!builder.Build(layout))
        return false;
    pipeline = layout.pipeline;
    return true;
}

// 校验两节点连线的合法性、无环性及 pad caps 兼容性
bool VideoRuntime::CheckLink(const VideoGraph& graph, int from, int to, std::string& why)
{
    // 校验前先确保 GStreamer 已初始化以查询元件工厂 caps
    gst_init(nullptr, nullptr);
    const VideoNode* a = graph.FindNode(from);
    const VideoNode* b = graph.FindNode(to);
    if (!a || !b)
    {
        why = "节点不存在";
        return false;
    }
    if (from == to)
    {
        why = "不能自连";
        return false;
    }
    if (a->type == VideoNodeType::Sink)
    {
        why = "sink 不能作为源";
        return false;
    }
    if (b->type == VideoNodeType::Stream)
    {
        why = "stream 节点不接受输入";
        return false;
    }
    for (const auto& l : graph.links)
        if (l.from == from && l.to == to)
        {
            why = "连线已存在";
            return false;
        }
    // 构造临时副本预演连线并通过拓扑排序检测是否成环
    VideoGraph probe = graph;
    probe.links.push_back({ from, to });
    std::vector<int> order;
    if (!probe.TopoOrder(order))
    {
        why = "会形成环";
        return false;
    }
    auto srcCaps = [&](const VideoNode& n) -> GstCaps* {
        if (n.type == VideoNodeType::Element)
            return FactoryCaps(n.factory, GST_PAD_SRC);
        if (n.type == VideoNodeType::Stream)
            return gst_caps_from_string("video/x-raw");
        return nullptr;
        };
    auto sinkCaps = [&](const VideoNode& n) -> GstCaps* {
        if (n.type == VideoNodeType::Element)
            return FactoryCaps(n.factory, GST_PAD_SINK);
        return gst_caps_from_string("video/x-raw");
        };
    GstCaps* ac = srcCaps(*a);
    GstCaps* bc = sinkCaps(*b);
    bool ok = true;
    if (ac && bc && !gst_caps_is_empty(ac) && !gst_caps_is_empty(bc) &&
        !gst_caps_can_intersect(ac, bc))
    {
        ok = false;
        why = "caps 不相容";
    }
    // 无论 caps 是否兼容均需手动释放 GstCaps 引用
    if (ac) gst_caps_unref(ac);
    if (bc) gst_caps_unref(bc);
    return ok;
}

// 构建并启动 GStreamer 管线，绑定预览回调与流映射关系
bool VideoRuntime::Start(const VideoGraph& graph,
    const std::map<std::string, LiveStream>& streams,
    std::vector<std::string>& errors)
{
    Stop();
    Layout layout;
    Builder builder(graph, streams, errors);
    if (!builder.Build(layout))
        return false;

    // 为活跃的 record 节点预先创建 UTF-8 路径对应的输出目录
    for (const auto& n : graph.nodes)
    {
        if (!layout.activeNodes.count(n.id) || n.type != VideoNodeType::Sink || n.role != "record")
            continue;
        const auto it = n.props.find("path");
        const std::string path = it == n.props.end() ? "recordings" : it->second;
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(path), ec);
    }

    GError* err = nullptr;
    GstElement* pipeline = gst_parse_launch(layout.pipeline.c_str(), &err);
    if (!pipeline)
    {
        errors.push_back(std::string("gst_parse_launch 失败: ") + (err ? err->message : "unknown"));
        if (err) g_error_free(err);
        return false;
    }
    if (err)
    {
        errors.push_back(std::string("管线警告: ") + err->message);
        g_error_free(err);
        err = nullptr;
    }

    {
        std::lock_guard<std::mutex> lock(m_Impl->mutex);
        m_Impl->pipeline = pipeline;
        m_Impl->pipelineText = layout.pipeline;
        m_Impl->bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
        m_Impl->lastError.clear();
    }

    for (const auto& spec : layout.sinks)
    {
        if (spec.role != "preview")
            continue;
        GstElement* sink = gst_bin_get_by_name(GST_BIN(pipeline), spec.name.c_str());
        if (!sink)
        {
            errors.push_back("找不到 appsink: " + spec.name);
            continue;
        }
        auto st = std::make_unique<SinkState>();
        st->name = spec.name;
        st->role = spec.role;
        st->slot = spec.slot;
        st->appsink = sink;
        // 向 appsink 注册静态回调并传入 SinkState 裸指针
        GstAppSinkCallbacks cbs = {};
        cbs.new_sample = &OnNewSample;
        gst_app_sink_set_callbacks(GST_APP_SINK(sink), &cbs, st.get(), nullptr);
        m_Impl->sinks.push_back(std::move(st));
    }
    if (!errors.empty())
    {
        Stop();
        return false;
    }

    const GstStateChangeReturn ret = gst_element_set_state(pipeline, GST_STATE_PLAYING);
    if (ret == GST_STATE_CHANGE_FAILURE)
    {
        errors.push_back("管线无法进入 PLAYING");
        Stop();
        return false;
    }
    // 同步等待管线进入 PLAYING，最多阻塞 3 秒
    gst_element_get_state(pipeline, nullptr, nullptr, 3 * GST_SECOND);
    {
        std::lock_guard<std::mutex> lock(m_Impl->mutex);
        m_Impl->streamNames.clear();
        m_Impl->streamPreviewSink.clear();
        for (const auto& n : graph.nodes)
            if (layout.activeNodes.count(n.id) && n.type == VideoNodeType::Stream && !n.stream.empty())
                m_Impl->streamNames.push_back(n.stream);
        std::map<int, std::vector<int>> prev;
        for (const auto& l : graph.links)
            prev[l.to].push_back(l.from);
        // 沿连线反向回溯每个 preview 节点，建立流名到预览端点的映射
        for (const auto& n : graph.nodes)
        {
            if (n.type != VideoNodeType::Sink || n.role != "preview")
                continue;
            const auto nameIt = layout.names.find(n.id);
            if (nameIt == layout.names.end())
                continue;
            std::set<int> seen;
            std::vector<int> stack{ n.id };
            std::set<std::string> sourceStreams;
            while (!stack.empty())
            {
                const int id = stack.back();
                stack.pop_back();
                if (!seen.insert(id).second)
                    continue;
                const VideoNode* up = graph.FindNode(id);
                if (!up)
                    continue;
                if (up->type == VideoNodeType::Stream && !up->stream.empty())
                    sourceStreams.insert(up->stream);
                const auto it = prev.find(id);
                if (it != prev.end())
                    for (int from : it->second)
                        stack.push_back(from);
            }
            for (const auto& s : sourceStreams)
                if (m_Impl->streamPreviewSink.find(s) == m_Impl->streamPreviewSink.end())
                    m_Impl->streamPreviewSink[s] = nameIt->second;
        }
    }
    m_Impl->running = true;
    SetActive(this);
    return true;
}

// 停止并销毁当前 GStreamer 管线，按序注销回调与释放资源
void VideoRuntime::Stop()
{
    if (!m_Impl)
        return;
    if (g_ActiveRuntime == this)
        g_ActiveRuntime = nullptr;
    std::lock_guard<std::mutex> lock(m_Impl->mutex);
    m_Impl->running = false;
    m_Impl->streamNames.clear();
    m_Impl->streamPreviewSink.clear();
    if (m_Impl->pipeline)
    {
        // 先清空 appsink 回调再发 EOS，防止销毁期间回调触发悬空指针
        for (auto& st : m_Impl->sinks)
            if (st->appsink)
            {
                GstAppSinkCallbacks empty = {};
                gst_app_sink_set_callbacks(GST_APP_SINK(st->appsink), &empty, nullptr, nullptr);
            }
        if (m_Impl->bus)
        {
            // 发送 EOS 并短时等待处理，确保录制端正常写完文件尾
            gst_element_send_event(m_Impl->pipeline, gst_event_new_eos());
            GstMessage* msg = gst_bus_timed_pop_filtered(m_Impl->bus, 1 * GST_SECOND,
                (GstMessageType)(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
            if (msg)
                gst_message_unref(msg);
        }
        // 管线置为 NULL 状态后再释放 appsink、总线与管线引用
        gst_element_set_state(m_Impl->pipeline, GST_STATE_NULL);
        gst_element_get_state(m_Impl->pipeline, nullptr, nullptr, 1 * GST_SECOND);
        for (auto& st : m_Impl->sinks)
        {
            if (st->appsink)
            {
                gst_object_unref(st->appsink);
                st->appsink = nullptr;
            }
            st->image.reset();
        }
        m_Impl->sinks.clear();
        gst_object_unref(m_Impl->pipeline);
        m_Impl->pipeline = nullptr;
    }
    if (m_Impl->bus)
    {
        gst_object_unref(m_Impl->bus);
        m_Impl->bus = nullptr;
    }
}

bool VideoRuntime::IsRunning() const
{
    return m_Impl && m_Impl->running && m_Impl->pipeline != nullptr;
}

std::string VideoRuntime::DumpPipeline() const
{
    std::lock_guard<std::mutex> lock(m_Impl->mutex);
    return m_Impl->pipelineText;
}

// ----------------------------------------------------------------------------
// 预览纹理与状态查询
// ----------------------------------------------------------------------------
// 汇总各输出端点元数据及在端点锁保护下读取的最新分辨率
std::vector<VideoSinkInfo> VideoRuntime::Sinks() const
{
    std::vector<VideoSinkInfo> out;
    for (const auto& st : m_Impl->sinks)
    {
        VideoSinkInfo info;
        info.name = st->name;
        info.role = st->role;
        info.slot = st->slot;
        {
            std::lock_guard<std::mutex> lock(st->mutex);
            info.width = st->width;
            info.height = st->height;
        }
        out.push_back(info);
    }
    return out;
}

std::vector<std::string> VideoRuntime::StreamNames() const
{
    std::lock_guard<std::mutex> lock(m_Impl->mutex);
    return m_Impl->streamNames;
}

long long VideoRuntime::PreviewFrameCount(const std::string& sinkName) const
{
    for (const auto& st : m_Impl->sinks)
        if (st->name == sinkName)
            return st->frames.load();
    return 0;
}

// 将指定端点的最新 RGBA 帧上传至 GPU 纹理并返回描述符
void* VideoRuntime::PreviewTexture(const std::string& sinkName)
{
    for (auto& st : m_Impl->sinks)
    {
        if (st->name != sinkName)
            continue;
        std::vector<uint8_t> pixels;
        int w = 0, h = 0;
        bool fresh = false;
        {
            // 锁内通过 swap 移出像素缓冲区，缩短锁持有时间避免阻塞采样线程
            std::lock_guard<std::mutex> lock(st->mutex);
            if (!st->hasNew && !st->image)
                return nullptr;
            fresh = st->hasNew;
            st->hasNew = false;
            if (fresh)
            {
                pixels.swap(st->pixels);
                w = st->width;
                h = st->height;
            }
        }
        if (fresh && w > 0 && h > 0)
        {
            // 首次创建或尺寸变化时重建 Walnut::Image 纹理对象
            if (!st->image || st->image->GetWidth() != (uint32_t)w || st->image->GetHeight() != (uint32_t)h)
                st->image = std::make_shared<Walnut::Image>((uint32_t)w, (uint32_t)h, Walnut::ImageFormat::RGBA);
            st->image->SetData(pixels.data());
        }
        return st->image ? st->image->GetDescriptorSet() : nullptr;
    }
    return nullptr;
}

// 按流名称查找关联预览端点并获取其 GPU 纹理与最新宽高
void* VideoRuntime::PreviewTextureForStream(const std::string& streamName, int* outWidth, int* outHeight)
{
    std::string sinkName;
    {
        std::lock_guard<std::mutex> lock(m_Impl->mutex);
        const auto it = m_Impl->streamPreviewSink.find(streamName);
        if (it == m_Impl->streamPreviewSink.end())
            return nullptr;
        sinkName = it->second;
    }
    void* tex = PreviewTexture(sinkName);
    int w = 0, h = 0;
    for (const auto& st : m_Impl->sinks)
        if (st->name == sinkName)
        {
            std::lock_guard<std::mutex> lock(st->mutex);
            w = st->width;
            h = st->height;
            break;
        }
    if (outWidth) *outWidth = w;
    if (outHeight) *outHeight = h;
    return tex;
}

// 轮询 GStreamer 总线中的 ERROR 与 EOS 消息并记录最近错误
void VideoRuntime::Update()
{
    std::lock_guard<std::mutex> lock(m_Impl->mutex);
    if (!m_Impl->bus)
        return;
    while (GstMessage* msg = gst_bus_pop_filtered(m_Impl->bus,
        (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS)))
    {
        if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR)
        {
            GError* e = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_error(msg, &e, &dbg);
            m_Impl->lastError = e ? e->message : "unknown";
            if (e) g_error_free(e);
            if (dbg) g_free(dbg);
        }
        else
        {
            m_Impl->lastError = "EOS";
        }
        gst_message_unref(msg);
    }
}

std::string VideoRuntime::LastError() const
{
    std::lock_guard<std::mutex> lock(m_Impl->mutex);
    return m_Impl->lastError;
}
