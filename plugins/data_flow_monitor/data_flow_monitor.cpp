// ============================================================================
// data_flow_monitor.cpp — 数据流监视（目录推送 + 按需订阅）
// ----------------------------------------------------------------------------
// · 目录：catalog_subscribe 收到 SNAPSHOT/ADDED/REMOVED/UPDATED，只维护树；
// · 值：只有勾选订阅的通道才 channel_subscribe，宿主按“变化 + 最小间隔”回调；
// · 界面：左侧目录/订阅树 + 详情，右侧同步时间轴子图、事件页；
// · 未订阅通道显示“未订阅”，没有值、不会产生任何数据流量。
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

namespace
{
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

    struct EventRow
    {
        std::string id;
        double      time = 0.0;
        std::string text;
    };

    struct WriteState
    {
        double draft = 0.0;
        bool   touched = false;
    };

    std::map<std::string, Channel> g_Channels;
    std::vector<EventRow>          g_Events;
    std::set<std::string>          g_Pinned;
    std::map<std::string, WriteState> g_WriteState;
    std::string                    g_WriteStatus;
    bool                           g_WriteStatusError = false;
    double                         g_WriteStatusTime = -100.0;
    std::string                    g_Selected;
    int                            g_CatalogToken = 0;

    struct TreeNode
    {
        std::string label;
        std::string path;
        std::map<std::string, TreeNode> children;
        std::vector<std::string> channels;
    };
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
    const char*   kWindowNames[] = { "5 秒", "10 秒", "30 秒", "60 秒", "全部" };
    constexpr uint32_t kNumericIntervalMs = 50;

    double WindowSeconds() { return kWindows[g_WindowIdx]; }

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    }

    bool MatchFilter(const std::string& id)
    {
        if (!g_Filter[0])
            return true;
        return Lower(id).find(Lower(g_Filter)) != std::string::npos;
    }

    void SplitId(const std::string& id, std::string& group, std::string& leaf)
    {
        const size_t a = id.find('/');
        if (a == std::string::npos) { group.clear(); leaf = id; return; }
        const size_t b = id.find('/', a + 1);
        if (b == std::string::npos) { group = id; leaf = id; return; }
        group = id.substr(0, b);
        leaf = id.substr(b + 1);
    }

    bool ProtocolDisplay(const std::string& id, std::vector<std::string>& segs, std::string& leaf)
    {
        std::string rest = id;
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


    void TrimHistory(Channel& ch)
    {
        const double window = WindowSeconds();
        if (window <= 0.0 && ch.xs.size() <= kHardCap)
            return;
        if (window > 0.0)
        {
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

    // ---- 订阅 ----
    void SubscribeChannel(Channel& ch);
    void UnsubscribeChannel(Channel& ch);
    void ClearHistory(Channel& ch);

    bool UnderSubscribedGroup(const std::string& id)
    {
        std::vector<std::string> segs;
        std::string leaf;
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

    // ---- 目录回调 ----
    void OnCatalog(const RuiCatalogEvent* event, void*)
    {
        if (!event)
            return;
        const std::string id = event->meta.id;
        if (id.empty())
            return;

        if (event->action == RUI_CATALOG_REMOVED)
        {
            g_Channels.erase(id);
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
        if (isNew && UnderSubscribedGroup(id))
            SubscribeChannel(ch);
        if (isNew)
        {
            ch.latestText = "未订阅";
            ch.xs.reserve(256);
            ch.ys.reserve(256);
        }
    }

    // ---- 值回调 ----
    void OnValue(const RuiSample* sample, void*)
    {
        if (!sample || !sample->channel)
            return;
        const auto it = g_Channels.find(sample->channel);
        if (it == g_Channels.end())
            return;
        Channel& ch = it->second;
        if (g_Paused)
            return;

        ch.lastSeen = ImGui::GetTime();
        ch.stale = false;

        bool hasValue = false;
        float value = 0.0f;
        switch (sample->type)
        {
        case RUI_VALUE_F64:
            if (sample->size >= sizeof(double))
            {
                value = (float)*(const double*)sample->data;
                hasValue = true;
                ch.latestText = ValueText(ch, value);
            }
            break;
        case RUI_VALUE_I64:
            if (sample->size >= sizeof(int64_t))
            {
                const int64_t v = *(const int64_t*)sample->data;
                value = (float)v;
                hasValue = true;
                ch.latestText = ValueText(ch, (double)v);
            }
            break;
        case RUI_VALUE_BOOL:
            if (sample->size >= sizeof(uint8_t))
            {
                const bool b = *(const uint8_t*)sample->data != 0;
                value = b ? 1.0f : 0.0f;
                hasValue = true;
                ch.latestText = ValueText(ch, b ? 1.0 : 0.0);
            }
            break;
        case RUI_VALUE_STRING:
            ch.latestText.assign((const char*)sample->data,
                (size_t)std::min<uint32_t>(sample->size, 96));
            hasValue = true;
            break;
        case RUI_VALUE_EVENT:
        {
            EventRow row;
            row.id = sample->channel;
            row.time = ImGui::GetTime();
            row.text.assign((const char*)sample->data,
                (size_t)std::min<uint32_t>(sample->size, 160));
            g_Events.push_back(std::move(row));
            if (g_Events.size() > 500)
                g_Events.erase(g_Events.begin());
            ch.latestText = "(event)";
            break;
        }
        case RUI_VALUE_BYTES:
            ch.latestText = "(bytes " + std::to_string(sample->size) + ")";
            ch.latestBytes.assign((const uint8_t*)sample->data, (const uint8_t*)sample->data + sample->size);
            hasValue = true;
            break;
        default:
            break;
        }

        if (!hasValue)
            return;

        ch.hasValue = true;
        ch.latest = value;
        const double now = ImGui::GetTime();
        if (g_TimeBase < 0.0 && sample->timestamp_ns > 0)
            g_TimeBase = (double)sample->timestamp_ns * 1e-9;
        double t = (double)sample->timestamp_ns * 1e-9 - (g_TimeBase > 0.0 ? g_TimeBase : 0.0);
        if (t <= 0.0 || (ch.xs.size() && t <= ch.xs.back()))
            t = now - (g_TimeBase > 0.0 ? g_TimeBase : 0.0);

        float plotValue = value;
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

    // ---- 订阅 ----
    void SubscribeChannel(Channel& ch)
    {
        if (ch.subscribed)
            return;
        const uint32_t interval =
            (ch.kind == RUI_CHANNEL_EVENT || ch.type == RUI_VALUE_EVENT)
            ? 0u : kNumericIntervalMs;
        ch.token = rui::SubscribeChannel(ch.id.c_str(), interval, &OnValue, nullptr);
        ch.subscribed = ch.token > 0;
        if (ch.subscribed)
        {
            ch.hasValue = false;
            ch.latestText = "等待数据";
            ch.lastSeen = 0.0;
            ch.stale = false;
        }
    }

    void UnsubscribeChannel(Channel& ch)
    {
        if (!ch.subscribed)
            return;
        if (ch.token > 0)
            rui::UnsubscribeChannel(ch.token);
        ch.token = 0;
        ch.subscribed = false;
        ch.hasValue = false;
        ch.latestText = "未订阅";
    }

    bool WriteChannelValue(Channel& ch, double value)
    {
        if (ch.readOnly)
            return false;
        if (ch.hasRange)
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
        if (!ch.subscribed)
            SubscribeChannel(ch);
        return true;
    }

    void SetWriteStatus(const std::string& text, bool error = false)
    {
        g_WriteStatus = (error ? "失败: " : "已写入: ") + text;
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

    // ---- 绘制辅助 ----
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

    // ---- INS 风格的小图标（订阅框、加号、减号） ----
    enum SubIcon { SI_PLUS, SI_MINUS, SI_BOX, SI_BOX_ON, SI_BOX_PART, SI_FIELD };

    void DrawSubIcon(ImDrawList* dl, SubIcon k, ImVec2 c, float s, ImU32 col)
    {
        const float x = c.x, y = c.y, r = s * 0.5f;
        switch (k)
        {
        case SI_PLUS:
            dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
            dl->AddLine(ImVec2(x, y - r * 0.55f), ImVec2(x, y + r * 0.55f), col, 1.8f);
            break;
        case SI_MINUS:
            dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
            break;
        case SI_BOX:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            break;
        case SI_BOX_ON:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            dl->AddLine(ImVec2(x - r * 0.32f, y), ImVec2(x - r * 0.05f, y + r * 0.32f), col, 1.7f);
            dl->AddLine(ImVec2(x - r * 0.05f, y + r * 0.32f), ImVec2(x + r * 0.42f, y - r * 0.32f), col, 1.7f);
            break;
        case SI_BOX_PART:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            dl->AddLine(ImVec2(x - r * 0.3f, y), ImVec2(x + r * 0.3f, y), col, 1.7f);
            break;
        case SI_FIELD:
            for (int i = -1; i <= 1; ++i)
            {
                dl->AddCircleFilled(ImVec2(x - r * 0.62f, y + i * r * 0.55f), r * 0.13f, col);
                dl->AddLine(ImVec2(x - r * 0.34f, y + i * r * 0.55f), ImVec2(x + r * 0.68f, y + i * r * 0.55f), col, 1.4f);
            }
            break;
        }
    }

    bool SubIconButton(const char* id, SubIcon icon, const char* tip, bool active = false, float size = 18.0f)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool hover = ImGui::IsItemHovered();
        if (active)
            dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), IM_COL32(56, 116, 204, 255), 4.0f);
        else if (hover)
            dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), IM_COL32(255, 255, 255, 26), 4.0f);
        const ImU32 col = active ? IM_COL32(255, 255, 255, 255)
            : (hover ? IM_COL32(225, 235, 245, 255) : IM_COL32(160, 172, 188, 255));
        DrawSubIcon(dl, icon, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), 14.0f, col);
        if (tip && hover)
            ImGui::SetTooltip("%s", tip);
        return pressed;
    }

    void DrawToolbar()
    {
        if (SubIconButton("##fields", SI_FIELD, "显示 / 隐藏 字段栏（折叠）", g_SideOpen, 22.0f))
            g_SideOpen = !g_SideOpen;
        ImGui::SameLine();
        if (ImGui::Button(g_Paused ? "继续" : "暂停"))
            g_Paused = !g_Paused;
        ImGui::SameLine();
        if (ImGui::Button("清空"))
        {
            for (auto& kv : g_Channels)
                ClearHistory(kv.second);
            g_Events.clear();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::Combo("##window", &g_WindowIdx, kWindowNames, IM_ARRAYSIZE(kWindowNames));
        ImGui::SameLine();
        const char* layouts[] = { "分栏", "只看监视区", "只看字段栏" };
        ImGui::SetNextItemWidth(120.0f);
        ImGui::Combo("##layout", &g_Layout, layouts, IM_ARRAYSIZE(layouts));
        ImGui::SameLine();
        const char* cols[] = { "自动列", "1 列", "2 列", "3 列", "4 列" };
        ImGui::SetNextItemWidth(100.0f);
        ImGui::Combo("##cols", &g_Cols, cols, IM_ARRAYSIZE(cols));
        ImGui::SameLine();
        ImGui::Checkbox("跟随", &g_Follow);
        ImGui::SameLine();
        if (ImGui::Button("全部取消订阅"))
        {
            for (auto& kv : g_Channels)
                UnsubscribeChannel(kv.second);
            g_Pinned.clear();
            g_GroupSubs.clear();
        }
    }

    void DrawChannelDetails()
    {
        const auto it = g_Channels.find(g_Selected);
        if (it == g_Channels.end())
        {
            ImGui::TextDisabled("选中一个通道查看详情");
            return;
        }
        const Channel& ch = it->second;

        ImGui::TextDisabled("%s", ch.id.c_str());
        ImGui::TextDisabled("类型 %s · kind %s · 单位 %s", TypeName(ch.type), KindName(ch.kind),
            ch.unit.empty() ? "-" : ch.unit.c_str());
        if (ch.analog) { ImGui::SameLine(); ImGui::TextDisabled("· analog"); }
        if (!ch.description.empty())
            ImGui::TextDisabled("%s", ch.description.c_str());
        for (const auto& kv : ch.attributes)
            ImGui::TextDisabled("%s: %s", kv.first.c_str(), kv.second.c_str());
        if (ch.stale)
            ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "超过 2.5s 没有更新");

        ImGui::Spacing();
        if (!ch.subscribed)
        {
            ImGui::TextDisabled("未订阅（点击“订阅”后才会有值）");
        }
        else if (!ch.hasValue)
        {
            ImGui::TextDisabled("已订阅，等待数据");
        }
        else
        {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(
                TypeColor(ch.type, ch.digital)));
            ImGui::Text("%s", ch.latestText.c_str());
            if (!ch.latestBytes.empty())
            {
                std::string hex; char b[4];
                for (size_t bi = 0; bi < ch.latestBytes.size() && bi < 96; ++bi) { std::snprintf(b, sizeof(b), "%02X ", ch.latestBytes[bi]); hex += b; }
                ImGui::TextWrapped("%s", hex.c_str());
            }
            if (ch.kind == RUI_CHANNEL_COUNTER)
                ImGui::TextDisabled("速率 %.2f /s", ch.rate);
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        if (ImGui::BeginTable("##stats", 2, ImGuiTableFlags_SizingFixedFit))
        {
            ImGui::TableNextColumn(); ImGui::TextDisabled("标称"); ImGui::Text("%.0f Hz", ch.nominalHz);
            ImGui::TableNextColumn(); ImGui::TextDisabled("样本"); ImGui::Text("%zu", ch.samples);
            ImGui::TableNextColumn(); ImGui::TextDisabled("最小"); ImGui::Text("%.3f", ch.minV);
            ImGui::TableNextColumn(); ImGui::TextDisabled("最大"); ImGui::Text("%.3f", ch.maxV);
            ImGui::TableNextColumn(); ImGui::TextDisabled("均值");
            ImGui::Text("%.3f", ch.samples ? (float)(ch.sum / (double)ch.samples) : 0.0f);
            ImGui::TableNextColumn(); ImGui::TextDisabled("订阅");
            ImGui::Text("%s", ch.subscribed ? "是" : "否");
            ImGui::EndTable();
        }

        if (!ch.readOnly)
        {
            ImGui::TextColored(ImVec4(0.6f, 0.9f, 1.0f, 1.0f), "可写通道（订阅后在“写入栏”中批量写入）");
            WriteState& ws = g_WriteState[ch.id];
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
            if (ImGui::Button("写入"))
            {
                if (WriteChannelValue(const_cast<Channel&>(ch), w))
                    SetWriteStatus(ch.id);
                else
                    SetWriteStatus(ch.id, true);
            }
            ImGui::SameLine();
            if (ImGui::Button("读回"))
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
            if (ImGui::Button("取消订阅"))
                UnsubscribeChannel(const_cast<Channel&>(ch));
        }
        else if (ImGui::Button("订阅"))
        {
            SubscribeChannel(const_cast<Channel&>(ch));
        }
        ImGui::SameLine();
        if (g_Pinned.count(ch.id))
        {
            if (ImGui::Button("取消固定"))
                g_Pinned.erase(ch.id);
        }
        else if (ch.numeric && ImGui::Button("固定到图表"))
        {
            if (!ch.subscribed)
                SubscribeChannel(const_cast<Channel&>(ch));
            g_Pinned.insert(ch.id);
        }
        else if (!ch.numeric)
            ImGui::TextDisabled("非数值通道不进入图表");
    }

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

    void UnsubscribeSubtree(const TreeNode& node)
    {
        if (!node.path.empty())
        {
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

    std::string LeafLabel(const std::string& id)
    {
        const size_t pos = id.find_last_of('/');
        return pos == std::string::npos ? id : id.substr(pos + 1);
    }

    std::string CategoryName(const std::string& category)
    {
        if (category == "protocol") return "Protocol";
        if (category == "graph")    return "Logic";
        if (category == "input")    return "Input";
        if (category == "link")     return "Link";
        if (category == "stream")   return "Stream";
        if (category == "video")    return "Video";
        if (category == "perf")     return "Perf";
        if (category == "robot")    return "Robot";
        if (category == "plugin")   return "Plugin";
        if (category.empty())       return "其他";
        std::string name = category;
        name[0] = (char)std::toupper((unsigned char)name[0]);
        return name;
    }

    bool IsKnownCategoryName(const std::string& category)
    {
        return category == "protocol" || category == "graph" ||
            category == "input" || category == "link" ||
            category == "stream" || category == "video" ||
            category == "perf" || category == "robot" ||
            category == "plugin";
    }

    std::vector<std::string> SplitChannelPath(const std::string& id)
    {
        std::vector<std::string> segments;
        size_t start = 0;
        while (start <= id.size())
        {
            const size_t slash = id.find('/', start);
            const size_t end = slash == std::string::npos ? id.size() : slash;
            segments.push_back(id.substr(start, end - start));
            if (slash == std::string::npos)
                break;
            start = slash + 1;
        }
        return segments;
    }

    TreeNode& EnsureChildNode(std::map<std::string, TreeNode>& siblings,
        const std::string& label, const std::string& path)
    {
        auto it = siblings.find(path);
        if (it == siblings.end())
        {
            TreeNode node;
            node.label = label;
            node.path = path;
            it = siblings.emplace(path, std::move(node)).first;
        }
        return it->second;
    }

    // 目录树：按 "/" 逐级展开。通常只有一个系统根，此时第一层直接显示
    // Protocol / Input / Link…；如果同时存在多个系统，则第一层显示系统名。
    std::map<std::string, TreeNode> BuildChannelTree()
    {
        std::map<std::string, TreeNode> roots;
        std::set<std::string> systems;
        for (const auto& kv : g_Channels)
        {
            const auto segs = SplitChannelPath(kv.first);
            if (segs.size() >= 2 && segs[0] != "plugin" &&
                IsKnownCategoryName(segs[1]))
                systems.insert(segs[0]);
        }
        const bool categoryFirst = systems.size() <= 1;

        for (const auto& kv : g_Channels)
        {
            const std::string& id = kv.first;
            const auto segs = SplitChannelPath(id);
            if (segs.empty())
                continue;

            std::string rootLabel;
            std::string rootPath;
            size_t restStart = 1;
            if (categoryFirst)
            {
                if (segs[0] == "plugin")
                {
                    rootLabel = "Plugin";
                    rootPath = "plugin";
                    restStart = 1;
                }
                else if (segs.size() >= 2 && IsKnownCategoryName(segs[1]))
                {
                    rootLabel = CategoryName(segs[1]);
                    rootPath = segs[0] + "/" + segs[1];
                    restStart = 2;
                }
                else
                {
                    rootLabel = IsKnownCategoryName(segs[0])
                        ? CategoryName(segs[0]) : segs[0];
                    rootPath = segs[0];
                    restStart = 1;
                }
            }
            else
            {
                rootLabel = segs[0] == "plugin" ? "Plugin" : segs[0];
                rootPath = segs[0];
                restStart = 1;
            }

            TreeNode& root = EnsureChildNode(roots, rootLabel, rootPath);
            if (segs.size() <= restStart)
            {
                root.channels.push_back(id);
                continue;
            }

            TreeNode* node = &root;
            std::string path = rootPath;
            for (size_t i = restStart; i + 1 < segs.size(); ++i)
            {
                path += "/" + segs[i];
                std::string label = segs[i];
                if (!categoryFirst && i == 1 && IsKnownCategoryName(segs[i]))
                    label = CategoryName(segs[i]);
                node = &EnsureChildNode(node->children, label, path);
            }
            node->channels.push_back(id);
        }
        return roots;
    }

    void SubscribeAllChannels()
    {
        for (auto& kv : g_Channels)
            SubscribeChannel(kv.second);
    }

    void UnsubscribeAllChannels()
    {
        for (auto& kv : g_Channels)
            UnsubscribeChannel(kv.second);
        g_Pinned.clear();
        g_GroupSubs.clear();
    }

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
        if (ImGui::Selectable((ch.displayLeaf.empty() ? LeafLabel(id) : ch.displayLeaf).c_str(), selected,
            ImGuiSelectableFlags_AllowDoubleClick,
            ImVec2(std::max(80.0f, avail - 130.0f), 0.0f)))
        {
            g_Selected = id;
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
                ch.subscribed ? "\n已订阅" : "\n未订阅");
        }

        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 120.0f);
        if (!ch.subscribed)
            ImGui::TextDisabled("未订阅");
        else if (!ch.hasValue)
            ImGui::TextDisabled("等待数据");
        else if (ch.stale)
            ImGui::TextDisabled("%s", ch.latestText.c_str());
        else if (ch.numeric)
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(
                TypeColor(ch.type, ch.digital)), "%s", ch.latestText.c_str());
        else
            ImGui::TextDisabled("%.24s", ch.latestText.c_str());

        ImGui::PopID();
    }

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
            std::to_string(total) + " 已订阅\n点击整组订阅/取消";
        if (SubIconButton("##gsub", gi, tip.c_str()))
        {
            if (total > 0 && subscribed == total)
                UnsubscribeSubtree(node);
            else
                SubscribeSubtree(node);
        }
        ImGui::SameLine();

        const bool filtered = g_Filter[0] != 0;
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
            g_Open[node.path] = true;
            for (auto& kv : node.children)
                DrawTreeNode(kv.second, depth + 1);
            for (const auto& id : node.channels)
                DrawChannelRow(id);
            ImGui::TreePop();
        }
        else
        {
            g_Open[node.path] = false;
        }
        ImGui::PopID();
    }

    void DrawChannelList()
    {
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##filter", "搜索字段 / 帧名…", g_Filter, sizeof(g_Filter));

        int subscribedTotal = 0;
        for (const auto& kv : g_Channels)
            if (kv.second.subscribed)
                ++subscribedTotal;
        bool allSub = !g_Channels.empty() && subscribedTotal == (int)g_Channels.size();
        if (ImGui::Checkbox("全部订阅", &allSub))
        {
            if (allSub)
                SubscribeAllChannels();
            else
                UnsubscribeAllChannels();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("订阅目录中的全部通道（包括可写通道）；\n取消勾选会取消全部订阅");
        ImGui::SameLine();
        ImGui::TextDisabled("%d/%d 已订阅", subscribedTotal, (int)g_Channels.size());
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
                ImGui::TextDisabled(g_Filter[0] ? "没有匹配的通道" : "目录为空");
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

    void DrawPlots()
    {
        if (g_Pinned.empty())
        {
            ImGui::TextDisabled("还没有固定通道");
            ImGui::BulletText("在左侧点 + 订阅，双击数值通道即可固定");
            ImGui::BulletText("只有订阅的通道才会从宿主接收值");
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
            ImGui::TextDisabled("固定通道尚未订阅，请先订阅");
            return;
        }

        int cols = g_Cols;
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
                    ImPlot::SetupAxes("时间 (s)", counter ? "速率" : nullptr,
                        ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
                    if (g_Follow && !ch.xs.empty())
                    {
                        const double x1 = ch.xs.back();
                        const double x0 = WindowSeconds() > 0.0
                            ? x1 - WindowSeconds() : (double)ch.xs.front();
                        ImPlot::SetupAxisLimits(ImAxis_X1, x0, x1, ImPlotCond_Always);
                    }
                    if (digital)
                        ImPlot::SetupAxisLimits(ImAxis_Y1, -0.2, 1.2, ImPlotCond_Always);

                    std::vector<float> dx, dy;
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
                        const char* hint = "等待采样...";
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
                        if (ImGui::MenuItem("取消固定"))
                            removeId = ch.id;
                        if (ImGui::MenuItem("复制通道 id"))
                            ImGui::SetClipboardText(ch.id.c_str());
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }

            }
            ImPlot::EndSubplots();
            if (!removeId.empty())
                g_Pinned.erase(removeId);
        }
    }

    std::string ChannelLabel(const Channel& ch)
    {
        return ch.displayLeaf.empty() ? LeafLabel(ch.id) : ch.displayLeaf;
    }

    void DrawWriteBar()
    {
        const int count = SubscribedWritableCount();
        ImGui::BeginDisabled(count == 0);
        if (ImGui::Button("全部写入"))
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
            g_WriteStatus = "全部写入：成功 " + std::to_string(ok) + "，失败 " + std::to_string(fail);
            g_WriteStatusError = fail > 0;
            g_WriteStatusTime = ImGui::GetTime();
        }
        ImGui::SameLine();
        if (ImGui::Button("全部读回"))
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
            g_WriteStatus = "已全部读回当前值";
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
            ImGui::TextWrapped("在左侧订阅可写字段后，这里会出现写入栏。");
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
                ImGui::TextDisabled("%s", ch.hasValue ? ch.latestText.c_str() : "等待");

                WriteState& ws = g_WriteState[ch.id];
                if (!ws.touched && ch.hasValue)
                    ws.draft = (double)ch.latest;
                bool edited = false;
                const float editWidth = std::max(60.0f, rowWidth - 96.0f);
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
                    if (ch.hasRange)
                        ws.draft = std::clamp(ws.draft, ch.rangeMin, ch.rangeMax);
                }
                if (edited)
                    ws.touched = true;
                ImGui::SameLine();
                if (ImGui::SmallButton("写入"))
                {
                    if (WriteChannelValue(ch, ws.draft))
                        SetWriteStatus(ch.id);
                    else
                        SetWriteStatus(ch.id, true);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("读回"))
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

    void DrawEvents()
    {
        if (ImGui::Button("清空事件"))
            g_Events.clear();
        ImGui::SameLine();
        ImGui::TextDisabled("%d 条（最多 500）", (int)g_Events.size());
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

    // 右侧不再用互斥页签：图表 / 写入栏 / 事件 三块同时显示，
    // 横向和纵向两条分隔条都可以拖动调整大小。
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

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

        ImGui::BeginChild("##pane_chart", ImVec2(0.0f, chartH), true);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
        {
            char title[64];
            std::snprintf(title, sizeof(title), "图表 (%d)", (int)g_Pinned.size());
            DrawPaneTitle(title);
            DrawPlots();
        }
        ImGui::PopStyleVar();
        ImGui::EndChild();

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
                std::snprintf(title, sizeof(title), "写入栏 (%d)", SubscribedWritableCount());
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
                std::snprintf(title, sizeof(title), "事件 (%d)", (int)g_Events.size());
                DrawPaneTitle(title);
                DrawEvents();
            }
            ImGui::PopStyleVar();
            ImGui::EndChild();
        }
        ImGui::EndChild();

        ImGui::PopStyleVar();
    }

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
        ImGui::TextDisabled("目录 %d（数值 %d） · 订阅 %d · 固定 %d · 样本 %zu · 事件 %d",
            (int)g_Channels.size(), numeric, subscribed, (int)g_Pinned.size(),
            samples, (int)g_Events.size());
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 340.0f);
        if (g_Paused)
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f), "已暂停");
        else
            ImGui::TextDisabled("实时 · 最小间隔 %ums", kNumericIntervalMs);
    }

    void DrawDataFlowWindow(void*, int*)
    {
        const RuiHostApi* api = rui::Host();
        if (!api)
        {
            ImGui::TextDisabled("Host API unavailable.");
            return;
        }
        if (api->implot_context)
            ImPlot::SetCurrentContext((ImPlotContext*)api->implot_context);

        static bool sized = false;
        if (!sized)
        {
            sized = true;
            if (api->window_set_size)
                api->window_set_size("数据流监视", 1320.0f, 820.0f);
        }

        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::GetIO().WantTextInput &&
            ImGui::IsKeyPressed(ImGuiKey_Space, false))
            g_Paused = !g_Paused;

        const double now = ImGui::GetTime();
        for (auto& kv : g_Channels)
        {
            Channel& ch = kv.second;
            if (ch.subscribed && ch.lastSeen > 0.0)
                ch.stale = (now - ch.lastSeen) > 2.5;
        }

        DrawToolbar();
        ImGui::Separator();

        const float statusHeight = 24.0f;
        const float bodyHeight = ImGui::GetContentRegionAvail().y - statusHeight;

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

        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - statusHeight);
        DrawStatusBar();
    }
} // namespace

RUI_PLUGIN_SETUP("数据流监视",
    "Robot-UI",
    "Catalog + on-demand subscription monitor",
    ROBOTUI_PLUGIN_HOST_VERSION)
{
    if (const RuiHostApi* api = rui::Host())
    {
        g_CatalogToken = rui::CatalogSubscribe(&OnCatalog, nullptr);
        api->window_add("数据流监视", &DrawDataFlowWindow, nullptr);
    }
    else
    {
        RUI_LOG_ERROR("HostApi not provided");
    }
}

RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    for (auto& kv : g_Channels)
        if (kv.second.token > 0)
            rui::UnsubscribeChannel(kv.second.token);
    if (g_CatalogToken > 0)
        rui::CatalogUnsubscribe(g_CatalogToken);
}

RUI_PLUGIN_ID_SYMBOL("com.robotui.dataflow")
RUI_PLUGIN_CHANNELS_SYMBOL("read:*,write:*")
RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
