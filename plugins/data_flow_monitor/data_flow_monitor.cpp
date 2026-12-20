// ============================================================================
// File   : plugins/data_flow_monitor/data_flow_monitor.cpp
// Module : Plugin / Monitor
// Brief  : 实现数据流通道树形浏览、实时曲线绘图、数值监控与通道写入调试插件
// Details:
//   - 维护 Channel、EventRow 与 WriteState，通过 OnCatalog/OnValue 回调同步目录元数据与采样数据
//   - 结合 rui::ChannelTreeNode、ImGui 与 ImPlot 实现通道筛选、降采样 BuildDecimated 绘图及详情视图
//   - 支持按需订阅与写入可写通道，并在 RUI_PLUGIN_SHUTDOWN_BEGIN 中取消全部通道及目录订阅
// ============================================================================
#include <imgui.h>
#include <implot.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "rui_plugin.h"
#include "rui_util.h"
#include "rui_channel_tree.h"

namespace
{
    // ----------------------------------------------------------------------------
    // 数据模型与通道状态定义
    // ----------------------------------------------------------------------------
    // 封装单通道的元信息、订阅状态、最新值及历史绘图缓冲
    struct Channel
    {
        struct EnumOption { int value = 0; std::string label; };
        std::string id;
        std::string group;
        std::string leaf;
        std::string displayLeaf;
        std::string description;
        int         type = RUI_VALUE_F64;
        int         kind = RUI_CHANNEL_GAUGE;
        float       nominalHz = 0.0f;
        bool        analog = false;
        bool        readOnly = true;
        std::string unit;
        bool        hasRange = false;
        double      rangeMin = 0.0, rangeMax = 0.0;
        double      step = 0.0;
        int         decimals = 3;
        std::vector<EnumOption> enums;
        std::string trueLabel, falseLabel;
        std::map<std::string, std::string> attributes;
        bool        numeric = false;
        bool        digital = false;
        bool        text = false;

        bool        subscribed = false;
        int         token = 0;
        bool        hasValue = false;
        float       latest = 0.0f;
        std::string latestText;
        std::vector<uint8_t> latestBytes;
        float       rate = 0.0f;
        float       prevValue = 0.0f;
        double      prevTime = 0.0;
        bool        hasPrev = false;

        std::vector<float> xs;
        std::vector<float> ys;
        float       minV = 0.0f;
        float       maxV = 0.0f;
        double      sum = 0.0;
        size_t      samples = 0;
        double      lastSeen = 0.0;
        bool        stale = false;
    };

    // 表示事件监控列表中单条带时间戳的事件记录
    struct EventRow
    {
        std::string id;
        double      time = 0.0;
        std::string text;
    };

    // 保存可写通道在交互面板中的编辑草稿值与修改标记
    struct WriteState
    {
        double draft = 0.0;
        bool   touched = false;
    };

    // ----------------------------------------------------------------------------
    // 全局状态与视图控制变量
    // ----------------------------------------------------------------------------
    std::map<std::string, Channel> g_Channels;
    std::vector<EventRow>          g_Events;
    std::set<std::string>          g_Pinned;
    std::map<std::string, WriteState> g_WriteState;
    std::string                    g_WriteStatus;
    bool                           g_WriteStatusError = false;
    double                         g_WriteStatusTime = -100.0;
    std::string                    g_Selected;
    int                            g_CatalogToken = 0;

    using TreeNode = rui::ChannelTreeNode;
    using rui::ui::SubIcon;
    using rui::ui::SI_PLUS;
    using rui::ui::SI_MINUS;
    using rui::ui::SI_BOX;
    using rui::ui::SI_BOX_ON;
    using rui::ui::SI_BOX_PART;
    using rui::ui::SI_FIELD;
    using rui::ui::SubIconButton;
    std::set<std::string>          g_GroupSubs;
    std::map<std::string, bool>    g_Open;

    char  g_Filter[128] = {};
    bool  g_Paused = false;
    bool  g_Follow = true;
    bool  g_SideOpen = true;
    int   g_WindowIdx = 1;
    int   g_Layout = 0;
    int   g_Cols = 0;
    float g_LeftWidth = 420.0f;
    float g_ChartRatio = 0.62f;
    float g_WriteRatio = 0.45f;
    double g_TimeBase = -1.0;

    constexpr size_t kHardCap = 6000;
    const double  kWindows[] = { 5.0, 10.0, 30.0, 60.0, 0.0 };
    const char*   kWindowNames[] = { "5 s", "10 s", "30 s", "60 s", "All" };
    constexpr uint32_t kNumericIntervalMs = 50;

    double WindowSeconds() { return kWindows[g_WindowIdx]; }

    // ----------------------------------------------------------------------------
    // 通道过滤、路径解析与格式化
    // ----------------------------------------------------------------------------
    // 按大小写不敏感的子串匹配规则过滤通道 id
    bool MatchFilter(const std::string& id)
    {
        if (!g_Filter[0])
            return true;
        return rui::ToLower(id).find(rui::ToLower(g_Filter)) != std::string::npos;
    }

    // 按前两级斜杠将通道 id 拆分为分组路径与叶子名称
    void SplitId(const std::string& id, std::string& group, std::string& leaf)
    {
        const size_t a = id.find('/');
        if (a == std::string::npos) { group.clear(); leaf = id; return; }
        const size_t b = id.find('/', a + 1);
        if (b == std::string::npos) { group = id; leaf = id; return; }
        group = id.substr(0, b);
        leaf = id.substr(b + 1);
    }

    // 解析 tx 或 rx 协议通道路径为协议名、帧名与字段名
    bool ProtocolDisplay(const std::string& id, std::vector<std::string>& segs, std::string& leaf)
    {
        std::string rest = id;
        // 优先剥离 /tx/ 或 /rx/ 前缀后再按点号拆分三段式协议标识
        size_t pos = id.find("/tx/");
        if (pos == std::string::npos) pos = id.find("/rx/");
        if (pos != std::string::npos)
            rest = id.substr(pos + 4);
        else if (id.find('/') != std::string::npos)
            return false;

        const size_t d1 = rest.find('.');
        if (d1 == std::string::npos) return false;
        const size_t d2 = rest.find('.', d1 + 1);
        if (d2 == std::string::npos) return false;
        const std::string proto = rest.substr(0, d1);
        const std::string frame = rest.substr(d1 + 1, d2 - d1 - 1);
        if (proto.empty() || frame.empty()) return false;
        segs.clear();
        segs.push_back(proto);
        segs.push_back(frame);
        leaf = rest.substr(d2 + 1);
        return !leaf.empty();
    }

    const char* KindMark(int kind)
    {
        switch (kind)
        {
        case RUI_CHANNEL_COUNTER: return "C";
        case RUI_CHANNEL_EVENT:   return "E";
        default:                  return "G";
        }
    }

    const char* KindName(int kind)
    {
        switch (kind)
        {
        case RUI_CHANNEL_COUNTER: return "counter";
        case RUI_CHANNEL_EVENT:   return "event";
        default:                  return "gauge";
        }
    }

    const char* TypeName(int type)
    {
        switch (type)
        {
        case RUI_VALUE_F64:    return "f64";
        case RUI_VALUE_I64:    return "i64";
        case RUI_VALUE_BOOL:   return "bool";
        case RUI_VALUE_STRING: return "string";
        case RUI_VALUE_BYTES:  return "bytes";
        case RUI_VALUE_EVENT:  return "event";
        default:               return "?";
        }
    }

    ImU32 TypeColor(int type, bool digital)
    {
        if (digital)          return IM_COL32(120, 220, 140, 255);
        if (type == RUI_VALUE_STRING || type == RUI_VALUE_BYTES)
            return IM_COL32(200, 180, 120, 255);
        if (type == RUI_VALUE_EVENT)
            return IM_COL32(230, 150, 220, 255);
        return IM_COL32(120, 200, 255, 255);
    }

    // 按数值绝对值量级自适应小数精度并附加单位后缀
    std::string FormatNumber(float v, const std::string& unit)
    {
        char buf[64];
        const float a = std::fabs(v);
        if (a >= 100000.0f)      std::snprintf(buf, sizeof(buf), "%.1f", v);
        else if (a >= 1000.0f)   std::snprintf(buf, sizeof(buf), "%.2f", v);
        else if (a >= 10.0f)     std::snprintf(buf, sizeof(buf), "%.3f", v);
        else                     std::snprintf(buf, sizeof(buf), "%.4f", v);
        if (!unit.empty())
            return std::string(buf) + " " + unit;
        return buf;
    }
    // 依次按枚举映射、布尔标签和带单位数值生成显示文本
    std::string ValueText(const Channel& ch, double v)
    {
        for (const auto& e : ch.enums)
            if ((double)e.value == v) return e.label;
        if (ch.digital)
        {
            if (v != 0.0 && !ch.trueLabel.empty()) return ch.trueLabel;
            if (v == 0.0 && !ch.falseLabel.empty()) return ch.falseLabel;
        }
        return FormatNumber((float)v, ch.unit);
    }

    // ----------------------------------------------------------------------------
    // 历史缓冲与分组订阅辅助
    // ----------------------------------------------------------------------------
    // 依据时间窗口与硬容量上限裁剪通道历史采样序列
    void TrimHistory(Channel& ch)
    {
        if (ch.xs.empty())
            return;
        const double window = WindowSeconds();
        if (window <= 0.0 && ch.xs.size() <= kHardCap)
            return;
        if (window > 0.0)
        {
            // 保留两倍窗口跨度以防止图表平移或缩放时左端数据截断
            const double cutoff = (double)ch.xs.back() - window * 2.0;
            size_t drop = 0;
            while (drop < ch.xs.size() && (double)ch.xs[drop] < cutoff)
                ++drop;
            if (drop > 0)
            {
                ch.xs.erase(ch.xs.begin(), ch.xs.begin() + drop);
                ch.ys.erase(ch.ys.begin(), ch.ys.begin() + drop);
            }
        }
        if (ch.xs.size() > kHardCap)
        {
            const size_t drop = ch.xs.size() - kHardCap;
            ch.xs.erase(ch.xs.begin(), ch.xs.begin() + drop);
            ch.ys.erase(ch.ys.begin(), ch.ys.begin() + drop);
        }
    }

    void SubscribeChannel(Channel& ch);
    void UnsubscribeChannel(Channel& ch);
    void UnsubscribeAllChannels();
    void ClearHistory(Channel& ch);

    // 检查通道 id 是否落在已订阅的分组或协议路径前缀下
    bool UnderSubscribedGroup(const std::string& id)
    {
        std::vector<std::string> segs;
        std::string leaf;
        // 协议格式通道需先转换为斜杠分层路径再比对分组订阅前缀
        if (ProtocolDisplay(id, segs, leaf))
        {
            std::string path;
            for (const auto& s : segs) path = path.empty() ? s : path + "/" + s;
            for (const auto& prefix : g_GroupSubs)
                if (path == prefix || path.rfind(prefix + "/", 0) == 0)
                    return true;
            return false;
        }
        for (const auto& prefix : g_GroupSubs)
        {
            if (id.size() > prefix.size() &&
                id.compare(0, prefix.size(), prefix) == 0 &&
                id[prefix.size()] == '/')
                return true;
        }

        return false;
    }

    // ----------------------------------------------------------------------------
    // 目录与采样数据回调
    // ----------------------------------------------------------------------------
    // 响应通道目录变更事件并维护通道表、订阅与界面状态
    void OnCatalog(const RuiCatalogEvent* event, void*)
    {
        if (!event)
            return;
        const std::string id = event->meta.id;
        if (id.empty())
            return;

        // 注销通道时须先取消订阅再清理置顶、草稿及选中状态
        if (event->action == RUI_CATALOG_REMOVED)
        {
            const auto it = g_Channels.find(id);
            if (it != g_Channels.end())
            {
                UnsubscribeChannel(it->second);
                g_Channels.erase(it);
            }
            g_Pinned.erase(id);
            g_WriteState.erase(id);
            if (g_Selected == id)
                g_Selected.clear();
            return;
        }

        Channel& ch = g_Channels[id];
        const bool isNew = ch.id.empty();
        ch.id = id;
        ch.unit = event->meta.unit;
        ch.description = event->meta.description;
        ch.type = event->meta.type;
        ch.kind = event->meta.kind;
        ch.nominalHz = event->meta.nominal_hz;
        ch.analog = event->meta.analog != 0;
        ch.readOnly = event->meta.read_only != 0;
        ch.step = event->meta.step;
        ch.enums.clear();
        // 解析分号分隔的 value=label 键值对构成枚举选项表
        if (event->meta.enum_labels[0])
        {
            std::string text = event->meta.enum_labels;
            size_t start = 0;
            while (start <= text.size())
            {
                const size_t semi = text.find(';', start);
                const std::string one = text.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
                const size_t eq = one.find('=');
                if (eq != std::string::npos)
                    ch.enums.push_back({ std::atoi(one.substr(0, eq).c_str()), one.substr(eq + 1) });
                if (semi == std::string::npos) break;
                start = semi + 1;
            }
        }
        ch.trueLabel = event->meta.true_label;
        ch.falseLabel = event->meta.false_label;
        ch.decimals = event->meta.decimals;
        ch.attributes.clear();
        if (event->meta.attributes[0])
        {
            std::string text = event->meta.attributes;
            size_t start = 0;
            while (start <= text.size())
            {
                const size_t semi = text.find(';', start);
                const std::string one = text.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
                const size_t eq = one.find('=');
                if (eq != std::string::npos)
                    ch.attributes[one.substr(0, eq)] = one.substr(eq + 1);
                if (semi == std::string::npos) break;
                start = semi + 1;
            }
        }
        ch.hasRange = event->meta.has_range != 0;
        ch.rangeMin = event->meta.range_min;
        ch.rangeMax = event->meta.range_max;
        SplitId(id, ch.group, ch.leaf);
        {
            std::vector<std::string> ds;
            std::string dl;
            if (ProtocolDisplay(id, ds, dl))
                ch.displayLeaf = dl;
        }
        ch.digital = (ch.type == RUI_VALUE_BOOL);
        ch.text = (ch.type == RUI_VALUE_STRING || ch.type == RUI_VALUE_EVENT ||
                   ch.type == RUI_VALUE_BYTES);
        ch.numeric = !ch.text;
        // 新注册通道若命中已订阅分组则自动建立订阅
        if (isNew && UnderSubscribedGroup(id))
            SubscribeChannel(ch);
        if (isNew)
        {
            ch.latestText = "Unsubscribed";
            ch.xs.reserve(256);
            ch.ys.reserve(256);
        }
    }

    // 解码采样数据并更新实时文本、计数器速率与绘图时序
    void OnValue(const RuiSample* sample, void*)
    {
        if (!sample || !sample->channel)
            return;
        const auto it = g_Channels.find(sample->channel);
        if (it == g_Channels.end())
            return;
        Channel& ch = it->second;
        // 暂停模式下直接忽略到来的采样以冻结界面当前读数
        if (g_Paused)
            return;

        ch.lastSeen = ImGui::GetTime();
        ch.stale = false;

        bool hasValue = false;
        bool isNumericSample = false;
        float value = 0.0f;
        switch (sample->type)
        {
        case RUI_VALUE_F64:
            if (sample->data && sample->size >= sizeof(double))
            {
                value = (float)*(const double*)sample->data;
                hasValue = true;
                isNumericSample = true;
                ch.latestText = ValueText(ch, value);
            }
            break;
        case RUI_VALUE_I64:
            if (sample->data && sample->size >= sizeof(int64_t))
            {
                const int64_t v = *(const int64_t*)sample->data;
                value = (float)v;
                hasValue = true;
                isNumericSample = true;
                ch.latestText = ValueText(ch, (double)v);
            }
            break;
        case RUI_VALUE_BOOL:
            if (sample->data && sample->size >= sizeof(uint8_t))
            {
                const bool b = *(const uint8_t*)sample->data != 0;
                value = b ? 1.0f : 0.0f;
                hasValue = true;
                isNumericSample = true;
                ch.latestText = ValueText(ch, b ? 1.0 : 0.0);
            }
            break;
        case RUI_VALUE_STRING:
            // 字符串预览截取前 96 字节避免超长文本撑开表格布局
            if (sample->data && sample->size > 0)
                ch.latestText.assign((const char*)sample->data,
                    (size_t)std::min<uint32_t>(sample->size, 96));
            else
                ch.latestText.clear();
            hasValue = true;
            break;
        case RUI_VALUE_EVENT:
        {
            EventRow row;
            row.id = sample->channel;
            row.time = ImGui::GetTime();
            if (sample->data && sample->size > 0)
                row.text.assign((const char*)sample->data,
                    (size_t)std::min<uint32_t>(sample->size, 160));
            g_Events.push_back(std::move(row));
            // 事件队列上限 500 条并在溢出时淘汰最旧记录
            if (g_Events.size() > 500)
                g_Events.erase(g_Events.begin());
            ch.latestText = "(event)";
            break;
        }
        case RUI_VALUE_BYTES:
            ch.latestText = "(bytes " + std::to_string(sample->size) + ")";
            if (sample->data && sample->size > 0)
                ch.latestBytes.assign((const uint8_t*)sample->data, (const uint8_t*)sample->data + sample->size);
            else
                ch.latestBytes.clear();
            hasValue = true;
            break;
        default:
            break;
        }

        if (!hasValue)
            return;

        ch.hasValue = true;
        if (!isNumericSample)
        {
            ++ch.samples;
            return;
        }

        ch.latest = value;
        const double now = ImGui::GetTime();
        // 以首个有效样本纳秒时间戳初始化全局时间基准零点
        if (g_TimeBase < 0.0 && sample->timestamp_ns > 0)
            g_TimeBase = (double)sample->timestamp_ns * 1e-9;
        double t = (double)sample->timestamp_ns * 1e-9 - (g_TimeBase > 0.0 ? g_TimeBase : 0.0);
        // 时间戳无效或发生倒退时改用 ImGui 时钟保证时间单调递增
        if (t <= 0.0 || (ch.xs.size() && t <= ch.xs.back()))
            t = now - (g_TimeBase > 0.0 ? g_TimeBase : 0.0);

        float plotValue = value;
        // 计数器通道按非回退采样差值计算每秒速率用于曲线绘制
        if (ch.kind == RUI_CHANNEL_COUNTER)
        {
            if (ch.hasPrev && now > ch.prevTime && value >= ch.prevValue)
                ch.rate = (value - ch.prevValue) / (float)(now - ch.prevTime);
            else
                ch.rate = 0.0f;
            ch.prevValue = value;
            ch.prevTime = now;
            ch.hasPrev = true;
            plotValue = ch.rate;
        }

        ch.xs.push_back((float)t);
        ch.ys.push_back(plotValue);
        if (ch.samples == 0) { ch.minV = ch.maxV = value; }
        else { ch.minV = std::min(ch.minV, value); ch.maxV = std::max(ch.maxV, value); }
        ch.sum += value;
        ++ch.samples;
        TrimHistory(ch);
    }

    // ----------------------------------------------------------------------------
    // 通道订阅与写入管理
    // ----------------------------------------------------------------------------
    // 按通道类型选择采样间隔并向 rui 注册订阅，初始化等待状态
    void SubscribeChannel(Channel& ch)
    {
        if (ch.subscribed)
            return;
        // 事件类通道使用 0ms 间隔实时推送，数值通道按固定周期采样
        const uint32_t interval =
            (ch.kind == RUI_CHANNEL_EVENT || ch.type == RUI_VALUE_EVENT)
            ? 0u : kNumericIntervalMs;
        ch.token = rui::SubscribeChannel(ch.id.c_str(), interval, &OnValue, nullptr);
        ch.subscribed = ch.token > 0;
        if (ch.subscribed)
        {
            ch.hasValue = false;
            ch.latestText = "Waiting";
            ch.lastSeen = 0.0;
            ch.stale = false;
        }
    }

    // 注销 rui 通道订阅句柄并重置本地订阅状态与展示文本
    void UnsubscribeChannel(Channel& ch)
    {
        if (!ch.subscribed)
            return;
        if (ch.token > 0)
            rui::UnsubscribeChannel(ch.token);
        ch.token = 0;
        ch.subscribed = false;
        ch.hasValue = false;
        ch.latestText = "Unsubscribed";
    }

    // 校验可写性与范围约束后写入布尔或双精度值，成功时自动订阅
    bool WriteChannelValue(Channel& ch, double value)
    {
        if (ch.readOnly)
            return false;
        if (ch.hasRange && ch.rangeMin <= ch.rangeMax)
            value = std::clamp(value, ch.rangeMin, ch.rangeMax);
        RuiSample sample = {};
        sample.channel = ch.id.c_str();
        uint8_t boolean = value != 0.0 ? 1 : 0;
        if (ch.digital)
        {
            sample.type = RUI_VALUE_BOOL;
            sample.size = 1;
            sample.data = &boolean;
        }
        else
        {
            sample.type = RUI_VALUE_F64;
            sample.size = (uint32_t)sizeof(double);
            sample.data = &value;
        }
        if (rui::WriteChannel(&sample) != 0)
            return false;
        // 写入成功后若通道尚未订阅则自动开启订阅以接收回显值
        if (!ch.subscribed)
            SubscribeChannel(ch);
        return true;
    }

    void SetWriteStatus(const std::string& text, bool error = false)
    {
        g_WriteStatus = (error ? "Failed: " : "Written: ") + text;
        g_WriteStatusError = error;
        g_WriteStatusTime = ImGui::GetTime();
    }

    int SubscribedWritableCount()
    {
        int count = 0;
        for (const auto& kv : g_Channels)
            if (!kv.second.readOnly && kv.second.subscribed)
                ++count;
        return count;
    }

    void ClearHistory(Channel& ch)
    {
        ch.xs.clear();
        ch.ys.clear();
        ch.samples = 0;
        ch.sum = 0.0;
        ch.minV = ch.maxV = 0.0f;
        ch.hasPrev = false;
    }

    // ----------------------------------------------------------------------------
    // 历史数据降采样
    // ----------------------------------------------------------------------------
    // 当采样点数超过 1200 时按分桶极值算法对通道历史数据进行降采样
    void BuildDecimated(const Channel& ch, std::vector<float>& dx, std::vector<float>& dy)
    {
        dx.clear();
        dy.clear();
        const size_t n = ch.xs.size();
        const size_t kMaxPoints = 1200;
        if (n <= kMaxPoints)
        {
            dx = ch.xs;
            dy = ch.ys;
            return;
        }
        // 每桶保留极小与极大值并按原始索引先后输出以维持波形包络
        const size_t bucket = std::max<size_t>(1, n / kMaxPoints);
        for (size_t b = 0; b < n; b += bucket)
        {
            const size_t e = std::min(n, b + bucket);
            size_t iMin = b, iMax = b;
            for (size_t i = b + 1; i < e; ++i)
            {
                if (ch.ys[i] < ch.ys[iMin]) iMin = i;
                if (ch.ys[i] > ch.ys[iMax]) iMax = i;
            }
            const size_t first = std::min(iMin, iMax);
            const size_t second = std::max(iMin, iMax);
            dx.push_back(ch.xs[first]);  dy.push_back(ch.ys[first]);
            if (second != first)
            {
                dx.push_back(ch.xs[second]); dy.push_back(ch.ys[second]);
            }
        }
    }

    // ----------------------------------------------------------------------------
    // 工具栏与通道详情渲染
    // ----------------------------------------------------------------------------
    // 绘制监控顶部工具栏，提供侧边栏开关、暂停、清历史与布局切换
    void DrawToolbar()
    {
        if (SubIconButton("##fields", SI_FIELD, "Show / Hide Field Sidebar", g_SideOpen, 22.0f))
            g_SideOpen = !g_SideOpen;
        ImGui::SameLine();
        if (ImGui::Button(g_Paused ? "Resume" : "Pause"))
            g_Paused = !g_Paused;
        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        {
            for (auto& kv : g_Channels)
                ClearHistory(kv.second);
            g_Events.clear();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::Combo("##window", &g_WindowIdx, kWindowNames, IM_ARRAYSIZE(kWindowNames));
        ImGui::SameLine();
        const char* layouts[] = { "Split", "Monitor Only", "Fields Only" };
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##layout", &g_Layout, layouts, IM_ARRAYSIZE(layouts));
        ImGui::SameLine();
        const char* cols[] = { "Auto Cols", "1 Col", "2 Cols", "3 Cols", "4 Cols" };
        ImGui::SetNextItemWidth(100.0f);
        ImGui::Combo("##cols", &g_Cols, cols, IM_ARRAYSIZE(cols));
        ImGui::SameLine();
        ImGui::Checkbox("Follow", &g_Follow);
        ImGui::SameLine();
        if (ImGui::Button("Unsubscribe All"))
            UnsubscribeAllChannels();
    }

    // 绘制当前选中通道的元数据、最新值、统计表与在线写入交互区
    void DrawChannelDetails()
    {
        const auto it = g_Channels.find(g_Selected);
        if (it == g_Channels.end())
        {
            ImGui::TextDisabled("Select a channel to inspect details");
            return;
        }
        const Channel& ch = it->second;

        ImGui::TextDisabled("%s", ch.id.c_str());
        ImGui::TextDisabled("Type %s · Kind %s · Unit %s", TypeName(ch.type), KindName(ch.kind),
            ch.unit.empty() ? "-" : ch.unit.c_str());
        if (ch.analog) { ImGui::SameLine(); ImGui::TextDisabled("· analog"); }
        if (!ch.description.empty())
            ImGui::TextDisabled("%s", ch.description.c_str());
        for (const auto& kv : ch.attributes)
            ImGui::TextDisabled("%s: %s", kv.first.c_str(), kv.second.c_str());
        if (ch.stale)
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "No update for > 2.5s");

        ImGui::Spacing();
        if (!ch.subscribed)
        {
            ImGui::TextDisabled("Unsubscribed (click Subscribe to receive values)");
        }
        else if (!ch.hasValue)
        {
            ImGui::TextDisabled("Subscribed, waiting for data");
        }
        else
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(
                TypeColor(ch.type, ch.digital)));
            ImGui::Text("%s", ch.latestText.c_str());
            // 原始字节载荷最多仅截取前 96 字节转为十六进制显示以防界面卡顿
            if (!ch.latestBytes.empty())
            {
                std::string hex; char b[4];
                for (size_t bi = 0; bi < ch.latestBytes.size() && bi < 96; ++bi) { std::snprintf(b, sizeof(b), "%02X ", ch.latestBytes[bi]); hex += b; }
                ImGui::TextWrapped("%s", hex.c_str());
            }
            if (ch.kind == RUI_CHANNEL_COUNTER)
                ImGui::TextDisabled("Rate %.2f /s", ch.rate);
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        if (ImGui::BeginTable("##stats", 2, ImGuiTableFlags_SizingFixedFit))
        {
            ImGui::TableNextColumn(); ImGui::TextDisabled("Nominal"); ImGui::Text("%.0f Hz", ch.nominalHz);
            ImGui::TableNextColumn(); ImGui::TextDisabled("Samples"); ImGui::Text("%zu", ch.samples);
            ImGui::TableNextColumn(); ImGui::TextDisabled("Min"); ImGui::Text("%.3f", ch.minV);
            ImGui::TableNextColumn(); ImGui::TextDisabled("Max"); ImGui::Text("%.3f", ch.maxV);
            ImGui::TableNextColumn(); ImGui::TextDisabled("Mean");
            ImGui::Text("%.3f", ch.samples ? (float)(ch.sum / (double)ch.samples) : 0.0f);
            ImGui::TableNextColumn(); ImGui::TextDisabled("Subscribed");
            ImGui::Text("%s", ch.subscribed ? "Yes" : "No");
            ImGui::EndTable();
        }

        if (!ch.readOnly)
        {
            ImGui::TextColored(ImVec4(0.6f, 0.9f, 1.0f, 1.0f), "Writable channel (subscribe to batch-write in Write Bar)");
            WriteState& ws = g_WriteState[ch.id];
            // 仅在用户未修改草稿前同步最新采样值，避免实时刷新覆盖正在输入的内容
            if (!ws.touched && ch.hasValue)
                ws.draft = (double)ch.latest;
            double& w = ws.draft;
            bool edited = false;
            if (!ch.enums.empty())
            {
                std::vector<const char*> names;
                int current = 0;
                for (size_t i = 0; i < ch.enums.size(); ++i)
                {
                    names.push_back(ch.enums[i].label.c_str());
                    if ((double)ch.enums[i].value == w) current = (int)i;
                }
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::Combo("##writeenum", &current, names.data(), (int)names.size()))
                {
                    w = (double)ch.enums[(size_t)current].value;
                    edited = true;
                }
            }
            else if (ch.digital)
            {
                bool b = w != 0.0;
                if (ImGui::Checkbox("##writebool", &b))
                {
                    w = b ? 1.0 : 0.0;
                    edited = true;
                }
            }
            else
            {
                float v = (float)w;
                ImGui::SetNextItemWidth(160.0f);
                if (ImGui::InputFloat("##write", &v, 0.0f, 0.0f, "%.4g"))
                {
                    w = (double)v;
                    edited = true;
                }
                if (ch.hasRange)
                    w = std::max(ch.rangeMin, std::min(ch.rangeMax, w));
            }
            if (edited)
                ws.touched = true;
            ImGui::SameLine();
            if (ImGui::Button("Write"))
            {
                // 详情面板持有的通道为只读引用，触发写入与自动订阅需去除 const 限定
                if (WriteChannelValue(const_cast<Channel&>(ch), w))
                    SetWriteStatus(ch.id);
                else
                    SetWriteStatus(ch.id, true);
            }
            ImGui::SameLine();
            if (ImGui::Button("Read Back"))
            {
                if (ch.hasValue)
                    ws.draft = (double)ch.latest;
                ws.touched = false;
            }
        }
        ImGui::Spacing();
        ImGui::Spacing();
        if (ch.subscribed)
        {
            if (ImGui::Button("Unsubscribe"))
                UnsubscribeChannel(const_cast<Channel&>(ch));
        }
        else if (ImGui::Button("Subscribe"))
        {
            SubscribeChannel(const_cast<Channel&>(ch));
        }
        ImGui::SameLine();
        if (g_Pinned.count(ch.id))
        {
            if (ImGui::Button("Unpin"))
                g_Pinned.erase(ch.id);
        }
        else if (ch.numeric && ImGui::Button("Pin to Chart"))
        {
            if (!ch.subscribed)
                SubscribeChannel(const_cast<Channel&>(ch));
            g_Pinned.insert(ch.id);
        }
        else if (!ch.numeric)
            ImGui::TextDisabled("Non-numeric channels cannot be plotted");
    }

    // ----------------------------------------------------------------------------
    // 通道树查询与批量订阅
    // ----------------------------------------------------------------------------
    // 递归统计指定子树下的有效通道总数及当前已订阅通道数
    void SubtreeMembers(const TreeNode& node, int& total, int& subscribed)
    {
        for (const auto& id : node.channels)
        {
            const auto it = g_Channels.find(id);
            if (it == g_Channels.end())
                continue;
            ++total;
            if (it->second.subscribed)
                ++subscribed;
        }
        for (const auto& kv : node.children)
            SubtreeMembers(kv.second, total, subscribed);
    }

    // 递归判断子树中是否存在匹配全局过滤条件的通道
    bool SubtreeMatches(const TreeNode& node)
    {
        if (!g_Filter[0])
            return true;
        for (const auto& id : node.channels)
            if (MatchFilter(id))
                return true;
        for (const auto& kv : node.children)
            if (SubtreeMatches(kv.second))
                return true;
        return false;
    }

    // 递归订阅子树内的全部通道并将当前节点路径加入组订阅集合
    void SubscribeSubtree(const TreeNode& node)
    {
        if (!node.path.empty())
            g_GroupSubs.insert(node.path);
        for (const auto& id : node.channels)
        {
            const auto it = g_Channels.find(id);
            if (it != g_Channels.end())
                SubscribeChannel(it->second);
        }
        for (const auto& kv : node.children)
            SubscribeSubtree(kv.second);
    }

    // 递归退订子树内全部通道并移除匹配该节点路径前缀的组订阅标记
    void UnsubscribeSubtree(const TreeNode& node)
    {
        if (!node.path.empty())
        {
            // 通过完整匹配或斜杠前缀匹配清理当前节点及所有子节点的组订阅状态
            for (auto it = g_GroupSubs.begin(); it != g_GroupSubs.end();)
            {
                if (*it == node.path ||
                    it->rfind(node.path + "/", 0) == 0)
                    it = g_GroupSubs.erase(it);
                else
                    ++it;
            }
        }
        for (const auto& id : node.channels)
        {
            const auto it = g_Channels.find(id);
            if (it != g_Channels.end())
                UnsubscribeChannel(it->second);
        }
        for (const auto& kv : node.children)
            UnsubscribeSubtree(kv.second);
    }

    std::string LeafLabel(const std::string& id) { return rui::ChannelLeafLabel(id); }

    // 提取全部已注册通道 ID 并委托 rui 构建层级通道树
    std::map<std::string, TreeNode> BuildChannelTree()
    {
        std::vector<std::string> ids;
        ids.reserve(g_Channels.size());
        for (const auto& kv : g_Channels)
            ids.push_back(kv.first);
        return rui::BuildChannelTree(ids);
    }

    void SubscribeAllChannels()
    {
        for (auto& kv : g_Channels)
            SubscribeChannel(kv.second);
    }

    // 退订所有通道并清空图表置顶集合与分组订阅记录
    void UnsubscribeAllChannels()
    {
        for (auto& kv : g_Channels)
            UnsubscribeChannel(kv.second);
        g_Pinned.clear();
        g_GroupSubs.clear();
    }

    // ----------------------------------------------------------------------------
    // 通道树形列表绘制
    // ----------------------------------------------------------------------------
    // 绘制单行通道条目，提供单点订阅、选中、双击置顶与数值预览
    void DrawChannelRow(const std::string& id)
    {
        const auto it = g_Channels.find(id);
        if (it == g_Channels.end())
            return;
        Channel& ch = it->second;
        if (!MatchFilter(id))
            return;

        ImGui::PushID(id.c_str());
        if (ch.subscribed)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.9f, 0.6f, 1.0f));
            if (ImGui::SmallButton("-"))
                UnsubscribeChannel(ch);
            ImGui::PopStyleColor();
        }
        else
        {
            if (ImGui::SmallButton("+"))
                SubscribeChannel(ch);
        }

        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(
            TypeColor(ch.type, ch.digital)), "%s", KindMark(ch.kind));
        ImGui::SameLine();

        const float avail = ImGui::GetContentRegionAvail().x;
        const bool selected = (g_Selected == id);
        // 扣除右侧 130px 数值列宽并保底 80px，避免通道名过长遮挡数值
        if (ImGui::Selectable((ch.displayLeaf.empty() ? LeafLabel(id) : ch.displayLeaf).c_str(), selected,
            ImGuiSelectableFlags_AllowDoubleClick,
            ImVec2(std::max(80.0f, avail - 130.0f), 0.0f)))
        {
            g_Selected = id;
            // 左键双击数值通道时若未订阅则自动订阅并切换图表置顶状态
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && ch.numeric)
            {
                if (!ch.subscribed)
                    SubscribeChannel(ch);
                if (g_Pinned.count(id))
                    g_Pinned.erase(id);
                else
                    g_Pinned.insert(id);
            }
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s\nkind: %s%s%s%s", id.c_str(), KindName(ch.kind),
                ch.description.empty() ? "" : "\ndesc: ", ch.description.c_str(),
                ch.subscribed ? "\nSubscribed" : "\nUnsubscribed");
        }

        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 120.0f);
        if (!ch.subscribed)
            ImGui::TextDisabled("Unsubscribed");
        else if (!ch.hasValue)
            ImGui::TextDisabled("Waiting");
        else if (ch.stale)
            ImGui::TextDisabled("%s", ch.latestText.c_str());
        else if (ch.numeric)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(
                TypeColor(ch.type, ch.digital)), "%s", ch.latestText.c_str());
        else
            ImGui::TextDisabled("%.24s", ch.latestText.c_str());

        ImGui::PopID();
    }

    // 递归渲染通道树分组节点、三态批量订阅按钮及子项列表
    void DrawTreeNode(TreeNode& node, int depth)
    {
        if (!SubtreeMatches(node))
            return;

        int total = 0, subscribed = 0;
        SubtreeMembers(node, total, subscribed);
        const SubIcon gi = (total > 0 && subscribed == total) ? SI_BOX_ON
            : (subscribed > 0 ? SI_BOX_PART : SI_BOX);

        ImGui::PushID(node.path.c_str());
        std::string tip = node.path + "\n" + std::to_string(subscribed) + "/" +
            std::to_string(total) + " subscribed\nClick to subscribe / unsubscribe group";
        if (SubIconButton("##gsub", gi, tip.c_str()))
        {
            if (total > 0 && subscribed == total)
                UnsubscribeSubtree(node);
            else
                SubscribeSubtree(node);
        }
        ImGui::SameLine();

        const bool filtered = g_Filter[0] != 0;
        // 过滤激活期间强制展开匹配节点且不覆盖 g_Open 中的原始折叠状态
        bool open = filtered;
        if (!open)
        {
            const auto it = g_Open.find(node.path);
            open = it != g_Open.end() ? it->second : (depth == 0);
        }
        ImGui::SetNextItemOpen(open, ImGuiCond_Always);
        const bool expanded = ImGui::TreeNodeEx(node.label.c_str(),
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_DefaultOpen);
        if (expanded)
        {
            if (!filtered)
                g_Open[node.path] = true;
            for (auto& kv : node.children)
                DrawTreeNode(kv.second, depth + 1);
            for (const auto& id : node.channels)
                DrawChannelRow(id);
            ImGui::TreePop();
        }
        else if (!filtered)
        {
            g_Open[node.path] = false;
        }
        ImGui::PopID();
    }

    // ----------------------------------------------------------------------------
    // 通道面板与图表绘制
    // ----------------------------------------------------------------------------
    // 绘制左侧通道搜索框、全选控制、目录树及底部通道详情
    void DrawChannelList()
    {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##filter", "Search fields / frames...", g_Filter, sizeof(g_Filter));

        int subscribedTotal = 0;
        for (const auto& kv : g_Channels)
            if (kv.second.subscribed)
                ++subscribedTotal;
        bool allSub = !g_Channels.empty() && subscribedTotal == (int)g_Channels.size();
        if (ImGui::Checkbox("Subscribe All", &allSub))
        {
            if (allSub)
                SubscribeAllChannels();
            else
                UnsubscribeAllChannels();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Subscribe to all channels in catalog (including writable);\nuncheck to unsubscribe all");
        ImGui::SameLine();
        ImGui::TextDisabled("%d/%d subscribed", subscribedTotal, (int)g_Channels.size());
        ImGui::Spacing();

        const float detailsHeight = 160.0f;
        const float listHeight = std::max(80.0f, ImGui::GetContentRegionAvail().y - detailsHeight - 8.0f);
        if (ImGui::BeginChild("##channel_list", ImVec2(0.0f, listHeight), false))
        {
            bool anyMatch = false;
            for (const auto& kv : g_Channels)
            {
                if (MatchFilter(kv.first))
                {
                    anyMatch = true;
                    break;
                }
            }
            if (g_Channels.empty() || !anyMatch)
                ImGui::TextDisabled(g_Filter[0] ? "No matching channels" : "Catalog is empty");
            else
            {
                auto roots = BuildChannelTree();
                for (auto& kv : roots)
                    DrawTreeNode(kv.second, 0);
            }
        }
        ImGui::EndChild();

        ImGui::Spacing();
        if (ImGui::BeginChild("##details", ImVec2(0.0f, detailsHeight), true))
            DrawChannelDetails();
        ImGui::EndChild();
    }

    // 绘制已固定数值通道的 ImPlot 分格实时曲线与开关波形
    void DrawPlots()
    {
        // 依赖宿主注入的 ImPlot 上下文，未就绪时跳过图表绘制
        if (!ImPlot::GetCurrentContext())
        {
            ImGui::TextDisabled("ImPlot context unavailable.");
            return;
        }
        if (g_Pinned.empty())
        {
            ImGui::TextDisabled("No pinned channels yet");
            ImGui::BulletText("Click + on the left to subscribe, double-click a numeric channel to pin");
            ImGui::BulletText("Only subscribed channels receive values from the host");
            return;
        }

        std::vector<std::string> ids(g_Pinned.begin(), g_Pinned.end());
        std::vector<const Channel*> list;
        for (const auto& id : ids)
        {
            const auto it = g_Channels.find(id);
            if (it != g_Channels.end() && it->second.subscribed && it->second.numeric)
                list.push_back(&it->second);
        }
        if (list.empty())
        {
            ImGui::TextDisabled("Pinned channels are not subscribed yet");
            return;
        }

        int cols = g_Cols;
        // 未指定列数时按通道数量平方根向上取整自动排布网格
        if (cols <= 0)
            cols = (int)std::ceil(std::sqrt((double)list.size()));
        cols = std::max(1, cols);
        const int rows = (int)std::ceil((double)list.size() / (double)cols);

        std::string removeId;
        if (ImPlot::BeginSubplots("##subplots", rows, cols, ImVec2(-1, -1),
            ImPlotSubplotFlags_LinkAllX | ImPlotSubplotFlags_NoResize,
            nullptr, nullptr))
        {
            for (size_t idx = 0; idx < list.size(); ++idx)
            {
                const Channel& ch = *list[idx];
                const bool digital = ch.digital;

                char plotId[64];
                std::snprintf(plotId, sizeof(plotId), "##plot_%d", (int)idx);
                if (ImPlot::BeginPlot(plotId, ImVec2(-1, -1),
                    ImPlotFlags_NoLegend | ImPlotFlags_NoTitle | ImPlotFlags_Crosshairs))
                {
                    const bool counter = (ch.kind == RUI_CHANNEL_COUNTER);
                    ImPlot::SetupAxes("Time (s)", counter ? "Rate" : nullptr,
                        ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                    // 启用跟随模式时每帧强制将 X 轴限制在最近时间窗口内
                    if (g_Follow && !ch.xs.empty())
                    {
                        const double x1 = ch.xs.back();
                        const double x0 = WindowSeconds() > 0.0
                            ? x1 - WindowSeconds() : (double)ch.xs.front();
                        ImPlot::SetupAxisLimits(ImAxis_X1, x0, x1 > x0 ? x1 : x0 + 1.0, ImPlotCond_Always);
                    }
                    if (digital)
                        ImPlot::SetupAxisLimits(ImAxis_Y1, -0.2, 1.2, ImPlotCond_Always);

                    std::vector<float> dx, dy;
                    // 先降采样样本点，再按数字开关或模拟量分别绘制柱状与折线
                    BuildDecimated(ch, dx, dy);
                    if (dx.size() >= 2)
                    {
                        if (digital)
                        {
                            ImPlot::SetNextFillStyle(ImVec4(0.35f, 0.85f, 0.55f, 0.8f));
                            ImPlot::PlotBars("##v", dx.data(), dy.data(), (int)dx.size(), 0.8, 0);
                        }
                        else
                        {
                            ImPlot::SetNextLineStyle(ImVec4(0.35f, 0.8f, 1.0f, 1.0f), 1.5f);
                            ImPlot::PlotLine("##v", dx.data(), dy.data(), (int)dx.size());
                        }
                    }

                    const ImVec2 pos = ImPlot::GetPlotPos();
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const std::string label = counter ? ch.leaf + "  (rate/s)" : ch.leaf;
                    dl->AddText(ImVec2(pos.x + 6.0f, pos.y + 4.0f),
                        ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
                    char valueBuf[96];
                    if (counter)
                        std::snprintf(valueBuf, sizeof(valueBuf), "%.2f /s", ch.rate);
                    else
                        std::snprintf(valueBuf, sizeof(valueBuf), "%s", ch.latestText.c_str());
                    dl->AddText(ImVec2(pos.x + 6.0f, pos.y + 20.0f),
                        ImGui::GetColorU32(ImGuiCol_TextDisabled), valueBuf);

                    if (ch.xs.size() < 2)
                    {
                        const ImVec2 p2 = ImPlot::GetPlotSize();
                        const char* hint = "Waiting for samples...";
                        const ImVec2 sz = ImGui::CalcTextSize(hint);
                        dl->AddText(ImVec2(pos.x + p2.x * 0.5f - sz.x * 0.5f,
                            pos.y + p2.y * 0.5f - sz.y * 0.5f),
                            ImGui::GetColorU32(ImGuiCol_TextDisabled), hint);
                    }

                    ImPlot::EndPlot();
                    ImGui::PushID(ch.id.c_str());
                    if (ImGui::BeginPopupContextItem("##plotctx"))
                    {
                        ImGui::TextDisabled("%s", ch.id.c_str());
                        if (ImGui::MenuItem("Unpin"))
                            removeId = ch.id;
                        if (ImGui::MenuItem("Copy Channel ID"))
                            ImGui::SetClipboardText(ch.id.c_str());
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }

            }
            ImPlot::EndSubplots();
            // 在 EndSubplots 结束后再移除取消固定的通道，避免循环内修改集合
            if (!removeId.empty())
                g_Pinned.erase(removeId);
        }
    }

    std::string ChannelLabel(const Channel& ch)
    {
        return ch.displayLeaf.empty() ? LeafLabel(ch.id) : ch.displayLeaf;
    }

    // 绘制已订阅可写通道的参数编辑栏，支持批量与单点写入
    void DrawWriteBar()
    {
        const int count = SubscribedWritableCount();
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button("Write All"))
        {
            int ok = 0, fail = 0;
            for (auto& kv : g_Channels)
            {
                Channel& ch = kv.second;
                if (ch.readOnly || !ch.subscribed)
                    continue;
                WriteState& ws = g_WriteState[ch.id];
                if (!ws.touched && ch.hasValue)
                    ws.draft = (double)ch.latest;
                if (!ch.hasValue && !ws.touched)
                    continue;
                if (WriteChannelValue(ch, ws.draft)) ++ok; else ++fail;
            }
            g_WriteStatus = "Write All: " + std::to_string(ok) + " ok, " + std::to_string(fail) + " failed";
            g_WriteStatusError = fail > 0;
            g_WriteStatusTime = ImGui::GetTime();
        }
        ImGui::SameLine();
        if (ImGui::Button("Read All"))
        {
            for (auto& kv : g_Channels)
            {
                Channel& ch = kv.second;
                if (ch.readOnly || !ch.subscribed)
                    continue;
                WriteState& ws = g_WriteState[ch.id];
                if (ch.hasValue)
                    ws.draft = (double)ch.latest;
                ws.touched = false;
            }
            g_WriteStatus = "Read back all current values";
            g_WriteStatusError = false;
            g_WriteStatusTime = ImGui::GetTime();
        }
        ImGui::EndDisabled();
        if (!g_WriteStatus.empty() && ImGui::GetTime() - g_WriteStatusTime < 4.0)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, g_WriteStatusError
                ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f) : ImVec4(0.45f, 0.9f, 0.6f, 1.0f));
            ImGui::TextWrapped("%s", g_WriteStatus.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Separator();

        if (count == 0)
        {
            ImGui::TextWrapped("Subscribe to writable fields on the left to show them here.");
            return;
        }

        if (ImGui::BeginChild("##write_list", ImVec2(0.0f, 0.0f), false))
        {
            for (auto& kv : g_Channels)
            {
                Channel& ch = kv.second;
                if (ch.readOnly || !ch.subscribed)
                    continue;
                ImGui::PushID(ch.id.c_str());
                const float rowWidth = ImGui::GetContentRegionAvail().x;

                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable(ChannelLabel(ch).c_str(), g_Selected == ch.id))
                    g_Selected = ch.id;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", ch.id.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s", ch.hasValue ? ch.latestText.c_str() : "Waiting");

                WriteState& ws = g_WriteState[ch.id];
                // 仅在用户未手动修改草稿时同步最新读取值，避免覆盖正在编辑的内容
                if (!ws.touched && ch.hasValue)
                    ws.draft = (double)ch.latest;
                bool edited = false;
                const float editWidth = std::max(60.0f, rowWidth - 96.0f);
                // 按枚举列表、数字开关或带范围钳位的浮点数依次分派输入控件
                if (!ch.enums.empty())
                {
                    std::vector<const char*> names;
                    int current = 0;
                    for (size_t i = 0; i < ch.enums.size(); ++i)
                    {
                        names.push_back(ch.enums[i].label.c_str());
                        if ((double)ch.enums[i].value == ws.draft) current = (int)i;
                    }
                    ImGui::SetNextItemWidth(editWidth);
                    if (ImGui::Combo("##writeval", &current, names.data(), (int)names.size()))
                    {
                        ws.draft = (double)ch.enums[(size_t)current].value;
                        edited = true;
                    }
                }
                else if (ch.digital)
                {
                    bool b = ws.draft != 0.0;
                    if (ImGui::Checkbox("##writeval", &b))
                    {
                        ws.draft = b ? 1.0 : 0.0;
                        edited = true;
                    }
                }
                else
                {
                    ImGui::SetNextItemWidth(editWidth);
                    if (ImGui::InputDouble("##writeval", &ws.draft, 0.0, 0.0, "%.6g"))
                        edited = true;
                    if (ch.hasRange && ch.rangeMin <= ch.rangeMax)
                        ws.draft = std::clamp(ws.draft, ch.rangeMin, ch.rangeMax);
                }
                if (edited)
                    ws.touched = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("Write"))
                {
                    if (WriteChannelValue(ch, ws.draft))
                        SetWriteStatus(ch.id);
                    else
                        SetWriteStatus(ch.id, true);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Read"))
                {
                    if (ch.hasValue)
                        ws.draft = (double)ch.latest;
                    ws.touched = false;
                }
                ImGui::Separator();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }

    // 绘制最多保留 500 条的通道事件日志流并提供清空按钮
    void DrawEvents()
    {
        if (ImGui::Button("Clear Events"))
            g_Events.clear();
        ImGui::SameLine();
        ImGui::TextDisabled("%d events (max 500)", (int)g_Events.size());
        ImGui::Separator();
        if (ImGui::BeginChild("##event_list", ImVec2(0.0f, 0.0f), false))
        {
            for (const auto& e : g_Events)
            {
                ImGui::TextDisabled("%.2f", e.time);
                ImGui::SameLine();
                ImGui::TextWrapped("%s", e.id.c_str());
                ImGui::TextWrapped("%s", e.text.c_str());
                ImGui::Separator();
            }
        }
        ImGui::EndChild();
    }

    void DrawPaneTitle(const char* title)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", title);
        ImGui::Separator();
    }

    // 绘制右侧可拖拽调整比例的图表、写入栏与事件三联面板
    void DrawRightPanel()
    {
        const float split = 6.0f;
        const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float usableH = std::max(1.0f, avail.y - split);
        float chartH = usableH * g_ChartRatio;
        const float minPaneH = 60.0f;
        if (usableH > minPaneH * 2.0f)
            chartH = std::clamp(chartH, minPaneH, usableH - minPaneH);
        else
            chartH = usableH * 0.5f;

        // 外层临时清除 ItemSpacing 以消除分割条缝隙，各子面板内部再恢复
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

        ImGui::BeginChild("##pane_chart", ImVec2(0.0f, chartH), true);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        {
            char title[64];
            std::snprintf(title, sizeof(title), "Charts (%d)", (int)g_Pinned.size());
            DrawPaneTitle(title);
            DrawPlots();
        }
        ImGui::PopStyleVar();
        ImGui::EndChild();

        // 通过 InvisibleButton 捕获拖拽增量并限制图表区高度占比在 0.15 到 0.88
        ImGui::InvisibleButton("##split_chart", ImVec2(avail.x, split));
        {
            const ImVec2 a = ImGui::GetItemRectMin();
            const ImVec2 b = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddLine(
                ImVec2(a.x, (a.y + b.y) * 0.5f), ImVec2(b.x, (a.y + b.y) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
            if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (ImGui::IsItemActive())
                g_ChartRatio += ImGui::GetIO().MouseDelta.y / std::max(1.0f, avail.y);
            g_ChartRatio = std::clamp(g_ChartRatio, 0.15f, 0.88f);
        }

        const float bottomH = std::max(1.0f, avail.y - chartH - split);
        ImGui::BeginChild("##pane_bottom", ImVec2(0.0f, bottomH), false);
        {
            const ImVec2 bavail = ImGui::GetContentRegionAvail();
            const float innerH = std::max(1.0f, bavail.y);
            const float usableW = std::max(1.0f, bavail.x - split);
            const float minPaneW = 120.0f;
            float writeW = usableW * g_WriteRatio;
            if (usableW > minPaneW * 2.0f)
                writeW = std::clamp(writeW, minPaneW, usableW - minPaneW);
            else
                writeW = usableW * 0.5f;

            ImGui::BeginChild("##pane_write", ImVec2(writeW, innerH), true);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            {
                char title[64];
                std::snprintf(title, sizeof(title), "Write Bar (%d)", SubscribedWritableCount());
                DrawPaneTitle(title);
                DrawWriteBar();
            }
            ImGui::PopStyleVar();
            ImGui::EndChild();

            ImGui::SameLine(0.0f, 0.0f);
            ImGui::InvisibleButton("##split_write", ImVec2(split, innerH));
            {
                const ImVec2 a = ImGui::GetItemRectMin();
                const ImVec2 b = ImGui::GetItemRectMax();
                ImGui::GetWindowDrawList()->AddLine(
                    ImVec2((a.x + b.x) * 0.5f, a.y), ImVec2((a.x + b.x) * 0.5f, b.y),
                    ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
                if (ImGui::IsItemHovered() || ImGui::IsItemActive())
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                if (ImGui::IsItemActive())
                    g_WriteRatio += ImGui::GetIO().MouseDelta.x / std::max(1.0f, bavail.x);
                g_WriteRatio = std::clamp(g_WriteRatio, 0.15f, 0.85f);
            }

            ImGui::SameLine(0.0f, 0.0f);
            ImGui::BeginChild("##pane_events", ImVec2(0.0f, innerH), true);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
            {
                char title[64];
                std::snprintf(title, sizeof(title), "Events (%d)", (int)g_Events.size());
                DrawPaneTitle(title);
                DrawEvents();
            }
            ImGui::PopStyleVar();
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::PopStyleVar();
    }

    // 绘制左右主面板间的可拖拽垂直分割条并限制左侧栏宽度
    void DrawSplitter()
    {
        ImGui::SameLine();
        ImGui::InvisibleButton("##split", ImVec2(6.0f, -1.0f));
        if (ImGui::IsItemActive())
            g_LeftWidth += ImGui::GetIO().MouseDelta.x;
        g_LeftWidth = std::clamp(g_LeftWidth, 260.0f, 760.0f);
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(min.x + 3.0f, min.y), ImVec2(min.x + 3.0f, max.y),
            ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
    }

    // 绘制底部状态栏，展示通道订阅统计及暂停或实时采集状态
    void DrawStatusBar()
    {
        ImGui::Separator();
        int subscribed = 0, numeric = 0;
        size_t samples = 0;
        for (const auto& kv : g_Channels)
        {
            if (kv.second.numeric) ++numeric;
            if (kv.second.subscribed) ++subscribed;
            samples += kv.second.samples;
        }
        ImGui::TextDisabled("Catalog %d (numeric %d) · Subscribed %d · Pinned %d · Samples %zu · Events %d",
            (int)g_Channels.size(), numeric, subscribed, (int)g_Pinned.size(),
            samples, (int)g_Events.size());
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 340.0f);
        if (g_Paused)
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "Paused");
        else
            ImGui::TextDisabled("Live · Min interval %ums", kNumericIntervalMs);
    }

    // Data Flow Monitor 主窗口绘制入口，协调布局切换、快捷键与超时检测
    void DrawDataFlowWindow(void*, int*)
    {
        const RuiHostApi* api = rui::Host();
        if (!api)
        {
            ImGui::TextDisabled("Host API unavailable.");
            return;
        }
        // 每次绘制均将宿主 ImPlot 上下文设为当前上下文以保证跨模块绘图
        if (api->implot_context)
            ImPlot::SetCurrentContext((ImPlotContext*)api->implot_context);

        static bool sized = false;
        // 仅在首次渲染时调用宿主接口初始化窗口默认尺寸
        if (!sized)
        {
            sized = true;
            if (api->window_set_size)
                api->window_set_size("Data Flow Monitor", 1320.0f, 820.0f);
        }

        // 窗口聚焦且未处于文本输入焦点时，响应空格键切换暂停状态
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::GetIO().WantTextInput &&
            ImGui::IsKeyPressed(ImGuiKey_Space, false))
            g_Paused = !g_Paused;

        const double now = ImGui::GetTime();
        for (auto& kv : g_Channels)
        {
            Channel& ch = kv.second;
            // 已订阅通道超过 2.5 秒无新数据时标记为 stale 陈旧状态
            if (ch.subscribed && ch.lastSeen > 0.0)
                ch.stale = (now - ch.lastSeen) > 2.5;
        }

        DrawToolbar();
        ImGui::Separator();

        const float statusHeight = 24.0f;
        const float bodyHeight = std::max(1.0f, ImGui::GetContentRegionAvail().y - statusHeight);

        if (g_Layout == 1)
        {
            ImGui::BeginChild("##charts_only", ImVec2(0.0f, bodyHeight), false);
            DrawRightPanel();
            ImGui::EndChild();
        }
        else if (g_Layout == 2)
        {
            ImGui::BeginChild("##list_only", ImVec2(0.0f, bodyHeight), false);
            DrawChannelList();
            ImGui::EndChild();
        }
        else
        {
            if (g_SideOpen)
            {
                ImGui::BeginChild("##left", ImVec2(g_LeftWidth, bodyHeight), false);
                DrawChannelList();
                ImGui::EndChild();
                DrawSplitter();
                ImGui::SameLine(0.0f, 0.0f);
            }
            ImGui::BeginChild("##right", ImVec2(0.0f, bodyHeight), false);
            DrawRightPanel();
            ImGui::EndChild();
        }

        // 将绘制光标固定至窗口底部预留区以确保状态栏始终贴底显示
        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - statusHeight);
        DrawStatusBar();
    }
}

// ----------------------------------------------------------------------------
// 插件生命周期与导出符号
// ----------------------------------------------------------------------------
// 插件启动入口，订阅通道目录并向宿主注册监控主窗口
RUI_PLUGIN_SETUP("Data Flow Monitor",
    "Robot-UI",
    "Catalog + on-demand subscription monitor",
    ROBOTUI_PLUGIN_HOST_VERSION)
{
    if (const RuiHostApi* api = rui::Host())
    {
        g_CatalogToken = rui::CatalogSubscribe(&OnCatalog, nullptr);
        if (api->window_add)
            api->window_add("Data Flow Monitor", &DrawDataFlowWindow, nullptr);
    }
    else
    {
        RUI_LOG_ERROR("HostApi not provided");
    }
}

// 插件关闭入口，清理全部通道订阅与目录监听句柄
RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    // 先退订各通道再清空映射，最后注销目录订阅防止回调悬空
    for (auto& kv : g_Channels)
        if (kv.second.token > 0)
            rui::UnsubscribeChannel(kv.second.token);
    g_Channels.clear();
    if (g_CatalogToken > 0)
    {
        rui::CatalogUnsubscribe(g_CatalogToken);
        g_CatalogToken = 0;
    }
}

RUI_PLUGIN_ID_SYMBOL("com.robotui.dataflow")
RUI_PLUGIN_CHANNELS_SYMBOL("read:*,write:*")
RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
