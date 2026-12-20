// ============================================================================
// File   : plugins/slam_ins/slam_ins.cpp
// Module : Plugin / Visualization
// Brief  : 实现 SLAM INS 姿态位置通道映射与树形字段浏览器插件
// Details:
//   - 定义 Role 枚举、kRole 表与 Chan 结构体，绑定时间/姿态/位置/速度通道
//   - 通过 OnCatalog/OnSample 维护采样缓存，将映射持久化至 slam_ins_map.txt
//   - 借助 BuildFieldTree 与 DrawChannelBrowser 提供过滤预览及 RUI_CHANNEL 拖拽
// ============================================================================
#include <imgui.h>
#include "im3d.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "rui_plugin.h"
#include "rui_util.h"
#include "rui_channel_tree.h"
#include "../sdk/rui_ui.h"

namespace
{
    namespace ui = rui::ui;

    // ----------------------------------------------------------------------------
    // 通道角色定义与全局状态
    // ----------------------------------------------------------------------------
    // 定义 SLAM/INS 位姿与运动学所需的 14 个标准数据角色索引
    enum Role
    {
        R_TS, R_QW, R_QX, R_QY, R_QZ,
        R_X, R_Y, R_Z,
        R_VX, R_VY, R_VZ,
        R_WX, R_WY, R_WZ,
        R_COUNT
    };

    // 描述单个数据角色的持久化键名、显示标签、物理单位及分组索引
    struct RoleDef
    {
        const char* key;
        const char* label;
        const char* unit;
        int         cat;
    };
    const RoleDef kRole[R_COUNT] = {
        { "timestamp", "Timestamp",    "ms",    0 },
        { "qw", "Quat W",       "",        1 },
        { "qx", "Quat X",       "",        1 },
        { "qy", "Quat Y",       "",        1 },
        { "qz", "Quat Z",       "",        1 },
        { "x",  "Pos X",        "m",       2 },
        { "y",  "Pos Y",        "m",       2 },
        { "z",  "Pos Z",        "m",       2 },
        { "vx", "Vel VX",       "m/s",     3 },
        { "vy", "Vel VY",       "m/s",     3 },
        { "vz", "Vel VZ",       "m/s",     3 },
        { "wx", "AngVel WX",    "rad/s",   4 },
        { "wy", "AngVel WY",    "rad/s",   4 },
        { "wz", "AngVel WZ",    "rad/s",   4 } };
    const char* kCatName[5] = { "Time", "Attitude (Quaternion)", "Position", "Velocity", "Angular Velocity" };
    const int   kCatBegin[5] = { R_TS, R_QW, R_X, R_VX, R_WX };
    const int   kCatEnd[5] = { R_TS + 1, R_QZ + 1, R_Z + 1, R_VZ + 1, R_WZ + 1 };

    // 缓存数据通道的元信息、最新采样数值及其最近更新时间戳
    struct Chan
    {
        RuiChannelMeta meta{};
        bool        has = false;
        double      value = 0.0;
        double      time = 0.0;
    };

    std::map<std::string, Chan> g_Chans;
    std::string g_Bind[R_COUNT];
    int         g_Token[R_COUNT] = {};
    bool        g_HasVal[R_COUNT] = {};
    double      g_Val[R_COUNT] = {};
    double      g_ValTime[R_COUNT] = {};
    float       g_Rate[R_COUNT] = {};
    double      g_PrevT[R_COUNT] = {};
    std::vector<float> g_HX[R_COUNT];
    std::vector<float> g_HY[R_COUNT];
    double      g_T0[R_COUNT] = {};

    std::map<std::string, int> g_PrevTok;

    bool        g_Paused = false;
    bool        g_SideOpen = true;
    bool        g_ShowProto = true;
    bool        g_ShowLogic = true;
    bool        g_CatalogReady = false;
    bool        g_MapLoaded = false;
    int         g_CatalogToken = 0;
    char        g_Filter[128] = {};
    char        g_Status[256] = {};
    std::map<std::string, bool> g_Open;

    using TreeNode = rui::ChannelTreeNode;

    // ----------------------------------------------------------------------------
    // 路径工具与基础辅助
    // ----------------------------------------------------------------------------
    // 获取并确保插件模块同级 data 目录存在，定位失败时回退当前目录
    std::string DataDir()
    {
        // 通过自身函数地址反查模块目录，并用局部静态变量缓存结果
        static const std::string dir = []() -> std::string
        {
            const std::string self = rui::ModuleDir(reinterpret_cast<const void*>(&DataDir));
            if (!self.empty())
            {
                const std::filesystem::path p = rui::Utf8Path(self) / "data";
                std::error_code ec;
                std::filesystem::create_directories(p, ec);
                return rui::PathToUtf8(p);
            }
            return std::string(".");
        }();
        return dir;
    }
    std::string MapFile() { return DataDir() + "/slam_ins_map.txt"; }
    bool g_LoadingMap = false;
    void SaveMap(bool quiet = false);

    bool IsProtocolId(const std::string& id) { return id.find("/protocol/") != std::string::npos; }
    bool IsLogicId(const std::string& id) { return id.find("/graph/") != std::string::npos; }
    std::string LeafOf(const std::string& id) { return rui::ChannelLeafLabel(id); }
    // 按 printf 风格格式化写入底部状态栏提示文本
    void SetStatus(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(g_Status, sizeof(g_Status), fmt, args);
        va_end(args);
    }

    // ----------------------------------------------------------------------------
    // 矢量图标与交互按钮绘制
    // ----------------------------------------------------------------------------
    // 定义插件侧栏与工具栏使用的内置矢量图标标识
    enum Icon
    {
        IC_TREE, IC_FIELD, IC_GRAPH, IC_SEARCH, IC_CHEV_L, IC_CHEV_R,
        IC_SAVE, IC_FOLDER, IC_PLAY, IC_PAUSE, IC_TRASH, IC_TARGET,
        IC_PLUS, IC_MINUS, IC_BOX, IC_BOX_ON, IC_BOX_PART
    };

    // 使用 ImGui DrawList 在指定中心与尺寸内绘制矢量图标
    void DrawIcon(ImDrawList* dl, Icon k, ImVec2 c, float s, ImU32 col)
    {
        const float x = c.x, y = c.y, r = s * 0.5f;
        switch (k)
        {
        case IC_TREE:
            dl->AddLine(ImVec2(x - r * 0.55f, y - r * 0.8f), ImVec2(x - r * 0.55f, y + r * 0.8f), col, 1.4f);
            for (int i = -1; i <= 1; ++i)
            {
                dl->AddLine(ImVec2(x - r * 0.55f, y + i * r * 0.55f), ImVec2(x - r * 0.06f, y + i * r * 0.55f), col, 1.4f);
                dl->AddCircleFilled(ImVec2(x + r * 0.06f, y + i * r * 0.55f), r * 0.14f, col);
            }
            break;
        case IC_FIELD:
            ui::DrawSubIcon(dl, ui::SI_FIELD, c, s, col);
            break;
        case IC_GRAPH:
        {
            ImVec2 p[4] = { ImVec2(x - r * 0.75f, y + r * 0.55f), ImVec2(x - r * 0.2f, y - r * 0.1f),
                ImVec2(x + r * 0.15f, y + r * 0.3f), ImVec2(x + r * 0.75f, y - r * 0.6f) };
            dl->AddPolyline(p, 4, col, 0, 1.6f);
            break;
        }
        case IC_SEARCH:
            dl->AddCircle(ImVec2(x - r * 0.2f, y - r * 0.2f), r * 0.5f, col, 20, 1.5f);
            dl->AddLine(ImVec2(x + r * 0.15f, y + r * 0.15f), ImVec2(x + r * 0.75f, y + r * 0.75f), col, 1.8f);
            break;
        case IC_CHEV_L:
            dl->AddLine(ImVec2(x + r * 0.3f, y - r * 0.65f), ImVec2(x - r * 0.3f, y), col, 1.7f);
            dl->AddLine(ImVec2(x - r * 0.3f, y), ImVec2(x + r * 0.3f, y + r * 0.65f), col, 1.7f);
            break;
        case IC_CHEV_R:
            dl->AddLine(ImVec2(x - r * 0.3f, y - r * 0.65f), ImVec2(x + r * 0.3f, y), col, 1.7f);
            dl->AddLine(ImVec2(x + r * 0.3f, y), ImVec2(x - r * 0.3f, y + r * 0.65f), col, 1.7f);
            break;
        case IC_SAVE:
            dl->AddRect(ImVec2(x - r * 0.7f, y - r * 0.7f), ImVec2(x + r * 0.7f, y + r * 0.7f), col, 1.2f, 0, 1.4f);
            dl->AddRectFilled(ImVec2(x - r * 0.38f, y - r * 0.7f), ImVec2(x + r * 0.2f, y - r * 0.28f), col);
            dl->AddRect(ImVec2(x - r * 0.4f, y + r * 0.1f), ImVec2(x + r * 0.4f, y + r * 0.7f), col, 0.8f, 0, 1.2f);
            break;
        case IC_FOLDER:
            dl->AddRectFilled(ImVec2(x - r * 0.75f, y - r * 0.5f), ImVec2(x - r * 0.1f, y - r * 0.3f), col, 0.8f);
            dl->AddRect(ImVec2(x - r * 0.75f, y - r * 0.35f), ImVec2(x + r * 0.75f, y + r * 0.6f), col, 1.0f, 0, 1.4f);
            break;
        case IC_PLAY:
            dl->AddTriangleFilled(ImVec2(x - r * 0.5f, y - r * 0.75f), ImVec2(x - r * 0.5f, y + r * 0.75f), ImVec2(x + r * 0.7f, y), col);
            break;
        case IC_PAUSE:
            dl->AddRectFilled(ImVec2(x - r * 0.55f, y - r * 0.7f), ImVec2(x - r * 0.12f, y + r * 0.7f), col, 1.0f);
            dl->AddRectFilled(ImVec2(x + r * 0.12f, y - r * 0.7f), ImVec2(x + r * 0.55f, y + r * 0.7f), col, 1.0f);
            break;
        case IC_TRASH:
            dl->AddLine(ImVec2(x - r * 0.7f, y - r * 0.45f), ImVec2(x + r * 0.7f, y - r * 0.45f), col, 1.6f);
            dl->AddRect(ImVec2(x - r * 0.5f, y - r * 0.45f), ImVec2(x + r * 0.5f, y + r * 0.72f), col, 1.0f, 0, 1.4f);
            dl->AddLine(ImVec2(x - r * 0.28f, y - r * 0.7f), ImVec2(x + r * 0.28f, y - r * 0.7f), col, 1.4f);
            dl->AddLine(ImVec2(x - r * 0.22f, y - r * 0.25f), ImVec2(x - r * 0.22f, y + r * 0.45f), col, 1.1f);
            dl->AddLine(ImVec2(x + r * 0.22f, y - r * 0.25f), ImVec2(x + r * 0.22f, y + r * 0.45f), col, 1.1f);
            break;
        case IC_TARGET:
            dl->AddCircle(c, r * 0.62f, col, 20, 1.5f);
            dl->AddLine(ImVec2(x - r * 0.8f, y), ImVec2(x + r * 0.8f, y), col, 1.2f);
            dl->AddLine(ImVec2(x, y - r * 0.8f), ImVec2(x, y + r * 0.8f), col, 1.2f);
            break;
        case IC_PLUS:     ui::DrawSubIcon(dl, ui::SI_PLUS, c, s, col); break;
        case IC_MINUS:    ui::DrawSubIcon(dl, ui::SI_MINUS, c, s, col); break;
        case IC_BOX:      ui::DrawSubIcon(dl, ui::SI_BOX, c, s, col); break;
        case IC_BOX_ON:   ui::DrawSubIcon(dl, ui::SI_BOX_ON, c, s, col); break;
        case IC_BOX_PART: ui::DrawSubIcon(dl, ui::SI_BOX_PART, c, s, col); break;
        default: break;
        }
    }

    // 渲染带悬停与激活高亮的无边框图标按钮，并附加可选悬浮提示
    bool IconButton(const char* id, Icon icon, const char* tip, bool active = false, float size = 24.0f)
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool hover = ImGui::IsItemHovered();
        if (active)
            dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), ui::Color::AccentSoft(), 4.0f);
        else if (hover)
            dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), ui::Color::Highlight(), 4.0f);
        const ImU32 col = active ? ui::Color::Text()
            : (hover ? ui::Color::Text() : ui::Color::TextMuted());
        DrawIcon(dl, icon, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), 14.0f, col);
        if (tip && hover) ImGui::SetTooltip("%s", tip);
        return pressed;
    }

    // ----------------------------------------------------------------------------
    // 采样回调与历史缓冲管理
    // ----------------------------------------------------------------------------
    // 清空指定角色的历史采样曲线、当前数值及更新频率统计
    void ClearHistory(int r)
    {
        g_HX[r].clear();
        g_HY[r].clear();
        g_HasVal[r] = false;
        g_ValTime[r] = 0.0;
        g_Rate[r] = 0.0f;
        g_PrevT[r] = 0.0;
    }

    // 角色绑定采样回调，解析多类型数值、估算频率并追加时序曲线
    void OnSample(const RuiSample* s, void* user)
    {
        if (!s) return;
        // 将透传 user 指针直接解码为角色枚举索引，避免额外堆分配
        const int r = (int)(intptr_t)user;
        if (r < 0 || r >= R_COUNT) return;
        double v = 0.0;
        if (s->type == RUI_VALUE_F64 && s->data) v = *(const double*)s->data;
        else if (s->type == RUI_VALUE_I64 && s->data) v = (double)*(const int64_t*)s->data;
        else if (s->type == RUI_VALUE_BOOL && s->data) v = *(const uint8_t*)s->data ? 1.0 : 0.0;
        else return;
        const double now = ImGui::GetTime();
        if (s->channel)
        {
            auto itc = g_Chans.find(s->channel);
            if (itc != g_Chans.end())
            {
                itc->second.has = true;
                itc->second.value = v;
                itc->second.time = now;
            }
        }
        // 采用 0.8/0.2 指数滑动平均平滑估算通道瞬时采样频率
        if (g_PrevT[r] > 0.0 && now > g_PrevT[r])
            g_Rate[r] = g_Rate[r] * 0.8f + (float)(1.0 / (now - g_PrevT[r])) * 0.2f;
        g_PrevT[r] = now;
        g_Val[r] = v;
        g_HasVal[r] = true;
        g_ValTime[r] = now;
        if (g_Paused) return;
        const double t = s->timestamp_ns ? (double)s->timestamp_ns * 1e-9 : now;
        if (g_HX[r].empty()) g_T0[r] = t;
        g_HX[r].push_back((float)(t - g_T0[r]));
        g_HY[r].push_back((float)v);
        // 曲线点数超 4000 时一次性裁剪前四分之一旧点，平摊头部擦除开销
        const size_t cap = 4000;
        if (g_HX[r].size() > cap)
        {
            const size_t drop = g_HX[r].size() - cap + cap / 4;
            g_HX[r].erase(g_HX[r].begin(), g_HX[r].begin() + drop);
            g_HY[r].erase(g_HY[r].begin(), g_HY[r].begin() + drop);
        }
    }

    // 预览订阅采样回调，仅刷新对应通道的最新数值而不记录曲线历史
    void OnPreviewSample(const RuiSample* s, void*)
    {
        if (!s || !s->channel) return;
        auto it = g_Chans.find(s->channel);
        if (it == g_Chans.end()) return;
        double v = 0.0;
        if (s->type == RUI_VALUE_F64 && s->data) v = *(const double*)s->data;
        else if (s->type == RUI_VALUE_I64 && s->data) v = (double)*(const int64_t*)s->data;
        else if (s->type == RUI_VALUE_BOOL && s->data) v = *(const uint8_t*)s->data ? 1.0 : 0.0;
        else return;
        it->second.has = true;
        it->second.value = v;
        it->second.time = ImGui::GetTime();
    }

    // ----------------------------------------------------------------------------
    // 预览订阅与角色绑定控制
    // ----------------------------------------------------------------------------
    // 退订所有已开启的预览通道并清空预览句柄映射表
    void StopPreview()
    {
        for (auto& kv : g_PrevTok)
            if (kv.second > 0) rui::UnsubscribeChannel(kv.second);
        g_PrevTok.clear();
    }

    // 批量以 100ms 周期订阅所有未订阅的协议和逻辑通道用于实时预览
    void StartPreview()
    {
        for (const auto& kv : g_Chans)
        {
            if (!IsProtocolId(kv.first) && !IsLogicId(kv.first)) continue;
            if (g_PrevTok.find(kv.first) != g_PrevTok.end()) continue;
            const int tok = rui::SubscribeChannel(kv.first.c_str(), 100, &OnPreviewSample, nullptr);
            if (tok > 0) g_PrevTok[kv.first] = tok;
        }
        SetStatus("Subscribed to %d field(s)", (int)g_PrevTok.size());
    }

    bool IsPreviewSubscribed(const std::string& id) { return g_PrevTok.find(id) != g_PrevTok.end(); }

    bool IsBoundTo(const std::string& id)
    {
        for (int r = 0; r < R_COUNT; ++r)
        {
            const std::string& b = g_Bind[r];
            if (b == id) return true;
        }
        return false;
    }
    // 按开关状态单独订阅或退订指定通道的 100ms 实时预览流
    void SubscribePreview(const std::string& id, bool on)
    {
        auto it = g_PrevTok.find(id);
        if (on)
        {
            if (it != g_PrevTok.end()) return;
            const int tok = rui::SubscribeChannel(id.c_str(), 100, &OnPreviewSample, nullptr);
            if (tok > 0) g_PrevTok[id] = tok;
        }
        else if (it != g_PrevTok.end())
        {
            if (it->second > 0) rui::UnsubscribeChannel(it->second);
            g_PrevTok.erase(it);
        }
    }

    // 解除指定角色的通道绑定并清空历史，非加载态下自动保存映射
    void Unbind(int r)
    {
        if (g_Token[r] > 0) { rui::UnsubscribeChannel(g_Token[r]); g_Token[r] = 0; }
        g_Bind[r].clear();
        ClearHistory(r);
        if (!g_LoadingMap) SaveMap(true);
    }
    // 将角色绑定至指定通道并创建 50ms 采样订阅，非加载态自动持久化
    void Bind(int r, const std::string& id)
    {
        if (r < 0 || r >= R_COUNT) return;
        Unbind(r);
        if (id.empty()) return;
        g_Bind[r] = id;
        ClearHistory(r);
        g_Token[r] = rui::SubscribeChannel(id.c_str(), 50, &OnSample, (void*)(intptr_t)r);
        if (g_Token[r] <= 0) SetStatus("Subscribe failed: %s", id.c_str());
        if (!g_LoadingMap) SaveMap(true);
    }

    // 校验通道 ID 是否满足协议/逻辑类型开关与关键字大小写不敏感过滤
    bool MatchesFilter(const std::string& id)
    {
        if (!IsProtocolId(id) && !IsLogicId(id)) return false;
        if (!g_ShowProto && IsProtocolId(id)) return false;
        if (!g_ShowLogic && IsLogicId(id)) return false;
        if (g_Filter[0] && rui::ToLower(id).find(rui::ToLower(g_Filter)) == std::string::npos) return false;
        return true;
    }

    // ----------------------------------------------------------------------------
    // 映射配置持久化与目录树
    // ----------------------------------------------------------------------------
    // 将全部角色与通道 ID 的映射关系以键值对写入配置文件
    void SaveMap(bool quiet)
    {
        const auto p = rui::Utf8Path(MapFile());
        if (p.has_parent_path())
        {
            std::error_code ec;
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (!f) { SetStatus("Failed to write %s", MapFile().c_str()); return; }
        for (int r = 0; r < R_COUNT; ++r)
            f << kRole[r].key << "=" << g_Bind[r] << "\n";
        if (!quiet) SetStatus("Mapping saved");
    }
    // 从映射文件解析键值对并批量恢复对应角色的通道绑定与订阅
    void LoadMap()
    {
        std::ifstream f(rui::Utf8Path(MapFile()), std::ios::binary);
        if (!f) { SetStatus("No saved mapping found"); return; }
        std::map<std::string, std::string> m;
        std::string line;
        while (std::getline(f, line))
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t p = line.find('=');
            if (p == std::string::npos) continue;
            m[line.substr(0, p)] = line.substr(p + 1);
        }
        int n = 0;
        // 加载期间置位 g_LoadingMap，防止 Bind 内部反复触发文件写回
        g_LoadingMap = true;
        for (int r = 0; r < R_COUNT; ++r)
        {
            const auto it = m.find(kRole[r].key);
            if (it != m.end() && !it->second.empty()) { Bind(r, it->second); ++n; }
        }
        g_LoadingMap = false;
        SetStatus("Loaded mapping (%d fields)", n);
    }

    // 通道目录变更回调，处理通道增删并保留已有通道的实时采样状态
    void OnCatalog(const RuiCatalogEvent* ev, void*)
    {
        if (!ev) return;
        const std::string id = ev->meta.id;
        if (id.empty()) return;
        if (ev->action == RUI_CATALOG_REMOVED)
        {
            g_Chans.erase(id);
            return;
        }
        Chan& c = g_Chans[id];
        // 目录刷新重建元信息时显式保留原有的 has 与 value 采样快照
        const bool had = c.has;
        const double oldVal = c.value;
        c.meta = ev->meta;
        c.has = had;
        c.value = oldVal;
        g_CatalogReady = true;
    }

    double RoleOr(int r, double fallback = 0.0) { return g_HasVal[r] ? g_Val[r] : fallback; }
    bool IsStale(int r)
    {
        return !g_HasVal[r] || (ImGui::GetTime() - g_ValTime[r]) > 1.0;
    }

    // 筛选符合条件的通道并按协议和逻辑两大顶层分类构建通道树
    std::map<std::string, TreeNode> BuildFieldTree()
    {
        std::vector<std::string> ids;
        for (const auto& kv : g_Chans)
            if (MatchesFilter(kv.first))
                ids.push_back(kv.first);
        return rui::BuildChannelTree(
            ids,
            [](const std::string& cat) { return cat == "protocol" || cat == "graph"; },
            [](const std::string& cat) { return cat == "protocol" ? std::string("Protocol") : std::string("Logic"); },
            false);
    }

    // 递归统计通道子树内的字段总数与处于预览订阅状态的字段数
    void CountFieldSubtree(const TreeNode& node, int& total, int& subscribed)
    {
        for (const auto& id : node.channels)
        {
            ++total;
            if (IsPreviewSubscribed(id))
                ++subscribed;
        }
        for (const auto& kv : node.children)
            CountFieldSubtree(kv.second, total, subscribed);
    }
    // 递归为通道子树下的所有字段批量开启或关闭预览订阅
    void SetFieldSubtreePreview(const TreeNode& node, bool on)
    {
        for (const auto& id : node.channels)
            SubscribePreview(id, on);
        for (const auto& kv : node.children)
            SetFieldSubtreePreview(kv.second, on);
    }

    // ----------------------------------------------------------------------------
    // 通道字段行 UI 渲染
    // ----------------------------------------------------------------------------
    // 渲染通道树单行控件，集成预览开关、拖拽绑定、右键菜单与实时数值
    void DrawFieldRow(const std::string& id)
    {
        const auto it = g_Chans.find(id);
        if (it == g_Chans.end())
            return;
        const Chan& ch = it->second;
        // 以完整通道 ID 压入 ImGui ID 栈，防止同名叶节点产生控件冲突
        ImGui::PushID(id.c_str());
        const bool sub = IsPreviewSubscribed(id);
        const bool bound = IsBoundTo(id);
        const Icon si = bound ? IC_BOX_ON : (sub ? IC_MINUS : IC_PLUS);
        if (IconButton("##sub", si,
            bound ? "Bound to mapping; click to toggle preview"
                  : (sub ? "Unsubscribe preview (100 ms)" : "Subscribe field for preview (100 ms)"),
            false, 18.0f))
            SubscribePreview(id, !sub);
        ImGui::SameLine();

        const float right = ImGui::GetWindowContentRegionMax().x - 92.0f;
        const float leafW = std::max(70.0f, right - ImGui::GetCursorPosX());
        ImGui::Selectable(LeafOf(id).c_str(), false, ImGuiSelectableFlags_None, ImVec2(leafW, 0));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\nDrag to a mapping slot, or right-click to bind", id.c_str());
        // 发布 RUI_CHANNEL 载荷拖拽源，支持拖放绑定到映射槽位
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("RUI_CHANNEL", id.c_str(), id.size() + 1);
            ImGui::TextUnformatted(id.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginPopupContextItem("##ctx"))
        {
            if (ch.has)
                ImGui::TextDisabled("Current %.4f", ch.value);
            ImGui::Separator();
            if (ImGui::MenuItem(sub ? "Unsubscribe" : "Subscribe Field"))
                SubscribePreview(id, !sub);
            ImGui::Separator();
            for (int r = 0; r < R_COUNT; ++r)
                if (ImGui::MenuItem((std::string("Bind to: ") + kRole[r].label).c_str()))
                    Bind(r, id);
            ImGui::Separator();
            if (ImGui::MenuItem("Unbind All"))
                for (int r = 0; r < R_COUNT; ++r) Unbind(r);
            ImGui::EndPopup();
        }
        ImGui::SameLine(right);
        if (ch.has)
            ImGui::Text("%.3f", ch.value);
        else
            ImGui::TextDisabled(sub ? "Waiting" : "-");
        ImGui::PopID();
    }

    // 递归绘制字段树节点及子树批量预览切换按钮
    void DrawFieldTreeNode(const TreeNode& node, int depth)
    {
        int total = 0, subscribed = 0;
        CountFieldSubtree(node, total, subscribed);
        const Icon gi = (total > 0 && subscribed == total) ? IC_BOX_ON
            : (subscribed > 0 ? IC_BOX_PART : IC_BOX);
        ImGui::PushID(node.path.c_str());
        std::string tip = node.path + "\n" + std::to_string(subscribed) + "/" +
            std::to_string(total) + " previewing\nClick to toggle group preview";
        if (IconButton("##gsub", gi, tip.c_str(), false, 18.0f))
            SetFieldSubtreePreview(node, subscribed < total);
        ImGui::SameLine();

        // 存在过滤词时强制展开节点，否则沿用 g_Open 或首层默认展开
        bool open = g_Filter[0] != 0;
        if (!open)
        {
            const auto it = g_Open.find(node.path);
            open = it != g_Open.end() ? it->second : depth == 0;
        }
        ImGui::SetNextItemOpen(open, ImGuiCond_Always);
        const bool expanded = ImGui::TreeNodeEx(node.label.c_str(),
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
            ImGuiTreeNodeFlags_DefaultOpen);
        g_Open[node.path] = expanded;
        if (expanded)
        {
            for (const auto& kv : node.children)
                DrawFieldTreeNode(kv.second, depth + 1);
            for (const auto& id : node.channels)
                DrawFieldRow(id);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    // 绘制通道浏览器面板，提供过滤、全量预览订阅与树状浏览
    void DrawChannelBrowser()
    {
        ImGui::Separator();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "Search fields / frames...", g_Filter, sizeof(g_Filter));
        ImGui::Checkbox("Protocol", &g_ShowProto);
        ImGui::SameLine();
        ImGui::Checkbox("Logic", &g_ShowLogic);

        int totalSelectable = 0, previewSubscribed = 0;
        for (const auto& kv : g_Chans)
        {
            if (!IsProtocolId(kv.first) && !IsLogicId(kv.first))
                continue;
            ++totalSelectable;
            if (IsPreviewSubscribed(kv.first))
                ++previewSubscribed;
        }
        bool allSubscribed = totalSelectable > 0 && previewSubscribed == totalSelectable;
        if (ImGui::Checkbox("Subscribe All", &allSubscribed))
        {
            if (allSubscribed) StartPreview();
            else StopPreview();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Subscribe all Protocol / Logic fields for preview;\nclick again to unsubscribe all");
        ImGui::SameLine();
        ImGui::TextDisabled("%d/%d subscribed", previewSubscribed, totalSelectable);
        ImGui::Spacing();

        ImGui::BeginChild("##chanlist", ImVec2(0, 0), false);
        auto roots = BuildFieldTree();
        if (roots.empty())
            ImGui::TextDisabled(g_Filter[0] ? "No matching fields" : "No available fields");
        else
            for (const auto& kv : roots)
                DrawFieldTreeNode(kv.second, 0);
        ImGui::EndChild();
    }

    // 绘制角色字段映射面板，管理拖拽绑定、实时数值与刷新率展示
    void DrawMapping()
    {
        ImGui::Separator();
        if (IconButton("##unbindall", IC_TRASH, "Unbind All"))
        {
            for (int r = 0; r < R_COUNT; ++r) Unbind(r);
            SetStatus("Mapping cleared");
        }
        ImGui::SameLine(0, 4);
        if (IconButton("##save", IC_SAVE, "Save Mapping")) SaveMap();
        ImGui::SameLine(0, 4);
        if (IconButton("##load", IC_FOLDER, "Load Mapping")) LoadMap();
        if (g_Status[0]) ImGui::TextDisabled("%s", g_Status);
        ImGui::Spacing();

        for (int c = 0; c < 5; ++c)
        {
            int bound = 0;
            for (int r = kCatBegin[c]; r < kCatEnd[c]; ++r)
                if (!g_Bind[r].empty()) ++bound;
            ImGui::PushID(c);
            ImGui::TextDisabled("%s  (%d/%d)", kCatName[c], bound, kCatEnd[c] - kCatBegin[c]);
            if (ImGui::BeginTable("##roles", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV))
            {
                ImGui::TableSetupColumn("Parameter", ImGuiTableColumnFlags_WidthFixed, 104.0f);
                ImGui::TableSetupColumn("Bound Field", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 98.0f);
                ImGui::TableSetupColumn("Hz", ImGuiTableColumnFlags_WidthFixed, 44.0f);
                ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 22.0f);
                for (int r = kCatBegin[c]; r < kCatEnd[c]; ++r)
                {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(kRole[r].label);
                    ImGui::TableNextColumn();
                    ImGui::PushID(r);
                    const bool bound = !g_Bind[r].empty();
                    const std::string shown = bound ? g_Bind[r] : std::string("Drop field here...");
                    // 空 Selectable 占位以提供 RUI_CHANNEL 拖拽投放热区
                    if (ImGui::Selectable(shown.c_str(), false, ImGuiSelectableFlags_None, ImVec2(0, 20)))
                    {
                    }
                    if (ImGui::BeginDragDropTarget())
                    {
                        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("RUI_CHANNEL"))
                            Bind(r, std::string((const char*)p->Data));
                        ImGui::EndDragDropTarget();
                    }
                    if (ImGui::IsItemHovered() && bound)
                        ImGui::SetTooltip("Click x on the right to unbind; drag a field from the left onto this row");
                    ImGui::TableNextColumn();
                    if (g_HasVal[r])
                    {
                        const ImVec4 col = IsStale(r) ? ui::Color::WarningV4() : ui::Color::SuccessV4();
                        ImGui::TextColored(col, "%.4f", g_Val[r]);
                    }
                    else ImGui::TextDisabled("—");
                    ImGui::TableNextColumn();
                    if (g_HasVal[r]) ImGui::TextDisabled("%.0f", g_Rate[r]);
                    else ImGui::TextDisabled("—");
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("x")) Unbind(r);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
            ImGui::Spacing();
        }
    }

    // ----------------------------------------------------------------------------
    // 3D 轨迹数据与视角渲染状态
    // ----------------------------------------------------------------------------
    // 单次采样生成的轨迹点，记录时间、位姿、线速度与角速度
    struct TrajPoint
    {
        double t = 0.0;
        double stamp = 0.0;
        float  pos[3] = {};
        float  quat[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
        float  vel[3] = {};
        float  ang[3] = {};
    };
    std::vector<TrajPoint> g_Traj;
    float g_VelMax = 0.1f;

    float g_CamYaw = -42.0f;
    float g_CamPitch = 26.0f;
    float g_CamDist = 3.0f;
    bool  g_CamInit = false;

    // 3D 视口相机正交基、透视投影参数与 ImGui 绘制列表上下文
    struct Scene3D
    {
        float eye[3] = {};
        float fwd[3] = {};
        float right[3] = {};
        float up[3] = {};
        float tanHalf = 0.4663f;
        float aspect = 1.0f;
        ImVec2 vpMin{};
        ImVec2 vpSize{};
        ImDrawList* dl = nullptr;
    };
    Scene3D g_3d;

    // ----------------------------------------------------------------------------
    // 三维向量运算与相机投影
    // ----------------------------------------------------------------------------
    inline float VDot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
    inline void VCross(const float a[3], const float b[3], float o[3])
    {
        o[0] = a[1] * b[2] - a[2] * b[1];
        o[1] = a[2] * b[0] - a[0] * b[2];
        o[2] = a[0] * b[1] - a[1] * b[0];
    }
    inline void VNorm(float v[3])
    {
        const float l = std::sqrt(VDot(v, v));
        if (l > 1e-9f) { v[0] /= l; v[1] /= l; v[2] /= l; }
    }

    // 根据偏航角、俯仰角和视距构建以目标点为中心的正交相机坐标系
    void BuildCamera(const float target[3])
    {
        const float yaw = g_CamYaw * 0.017453292f;
        const float pitch = g_CamPitch * 0.017453292f;
        const float cp = std::cos(pitch), sp = std::sin(pitch);
        g_3d.eye[0] = target[0] + g_CamDist * cp * std::cos(yaw);
        g_3d.eye[1] = target[1] + g_CamDist * cp * std::sin(yaw);
        g_3d.eye[2] = target[2] + g_CamDist * sp;
        float f[3] = { target[0] - g_3d.eye[0], target[1] - g_3d.eye[1], target[2] - g_3d.eye[2] };
        VNorm(f);
        for (int k = 0; k < 3; ++k) g_3d.fwd[k] = f[k];
        // 以世界 Z 轴为上方向叉乘求取右向量并重算相机上向量
        const float wup[3] = { 0.0f, 0.0f, 1.0f };
        VCross(g_3d.fwd, wup, g_3d.right);
        VNorm(g_3d.right);
        VCross(g_3d.right, g_3d.fwd, g_3d.up);
        VNorm(g_3d.up);
        g_3d.tanHalf = 0.4663f;
        g_3d.aspect = g_3d.vpSize.y > 1.0f ? g_3d.vpSize.x / g_3d.vpSize.y : 1.0f;
    }

    // 将世界空间三维点投影转换至相机局部坐标系
    inline void ToView(const float p[3], float v[3])
    {
        const float d[3] = { p[0] - g_3d.eye[0], p[1] - g_3d.eye[1], p[2] - g_3d.eye[2] };
        v[0] = VDot(d, g_3d.right);
        v[1] = VDot(d, g_3d.up);
        v[2] = VDot(d, g_3d.fwd);
    }

    // 按透视参数将相机坐标映射为视口屏幕坐标，过近点直接剔除
    inline bool ViewToScreen(const float v[3], ImVec2& s)
    {
        if (v[2] < 0.05f) return false;
        const float nx = v[0] / (v[2] * g_3d.tanHalf * g_3d.aspect);
        const float ny = v[1] / (v[2] * g_3d.tanHalf);
        s.x = g_3d.vpMin.x + (nx * 0.5f + 0.5f) * g_3d.vpSize.x;
        s.y = g_3d.vpMin.y + (0.5f - ny * 0.5f) * g_3d.vpSize.y;
        return true;
    }

    // 将世界三维点投影至屏幕坐标并可选输出相机前方深度
    bool ProjectPoint(const float p[3], ImVec2& s, float* depth = nullptr)
    {
        float v[3];
        ToView(p, v);
        if (!ViewToScreen(v, s)) return false;
        if (depth) *depth = v[2];
        return true;
    }

    // ----------------------------------------------------------------------------
    // Im3d 图元光栅化桥接
    // ----------------------------------------------------------------------------
    // 将 Im3d 的 RGBA 打包色值转换为 ImGui 的 ABGR 字节序色值
    ImU32 ToImColor(Im3d::Color c)
    {
        const ImU32 v = (ImU32)c;
        const ImU32 r = (v >> 24) & 255, g = (v >> 16) & 255, b = (v >> 8) & 255, a = v & 255;
        return (a << 24) | (b << 16) | (g << 8) | r;
    }

    // 将 Im3d 线段、三角面和点图元裁剪投影并写入 ImGui 绘制列表
    void RenderIm3dDrawList(const Im3d::DrawList& dl)
    {
        if (!g_3d.dl) return;
        ImDrawList* idl = g_3d.dl;
        const Im3d::VertexData* vs = dl.m_vertexData;
        const int n = (int)dl.m_vertexCount;
        const float nearZ = 0.05f;
        if (dl.m_primType == Im3d::DrawPrimitive_Lines)
        {
            for (int i = 0; i + 1 < n; i += 2)
            {
                float a[3] = { vs[i].m_positionSize.x, vs[i].m_positionSize.y, vs[i].m_positionSize.z };
                float b[3] = { vs[i + 1].m_positionSize.x, vs[i + 1].m_positionSize.y, vs[i + 1].m_positionSize.z };
                float va[3], vb[3];
                ToView(a, va);
                ToView(b, vb);
                if (va[2] < nearZ && vb[2] < nearZ) continue;
                // 线段单端位于近裁剪面后方时按深度比例线性插值截断至 nearZ
                if (va[2] < nearZ)
                {
                    const float t = (nearZ - va[2]) / (vb[2] - va[2]);
                    for (int k = 0; k < 3; ++k) va[k] += (vb[k] - va[k]) * t;
                }
                else if (vb[2] < nearZ)
                {
                    const float t = (nearZ - vb[2]) / (va[2] - vb[2]);
                    for (int k = 0; k < 3; ++k) vb[k] += (va[k] - vb[k]) * t;
                }
                ImVec2 sa, sb;
                if (!ViewToScreen(va, sa) || !ViewToScreen(vb, sb)) continue;
                float w = vs[i].m_positionSize.w;
                if (w < 1.0f) w = 1.0f;
                idl->AddLine(sa, sb, ToImColor(vs[i].m_color), w);
            }
        }
        else if (dl.m_primType == Im3d::DrawPrimitive_Triangles)
        {
            for (int i = 0; i + 2 < n; i += 3)
            {
                float a[3] = { vs[i].m_positionSize.x, vs[i].m_positionSize.y, vs[i].m_positionSize.z };
                float b[3] = { vs[i + 1].m_positionSize.x, vs[i + 1].m_positionSize.y, vs[i + 1].m_positionSize.z };
                float c[3] = { vs[i + 2].m_positionSize.x, vs[i + 2].m_positionSize.y, vs[i + 2].m_positionSize.z };
                float va[3], vb[3], vc[3];
                ToView(a, va); ToView(b, vb); ToView(c, vc);
                // 三角形任一顶点低于近裁剪面深度时整片丢弃不做剖分
                if (va[2] < nearZ || vb[2] < nearZ || vc[2] < nearZ) continue;
                ImVec2 sa, sb, sc;
                if (!ViewToScreen(va, sa) || !ViewToScreen(vb, sb) || !ViewToScreen(vc, sc)) continue;
                idl->AddTriangleFilled(sa, sb, sc, ToImColor(vs[i].m_color));
            }
        }
        else if (dl.m_primType == Im3d::DrawPrimitive_Points)
        {
            for (int i = 0; i < n; ++i)
            {
                float a[3] = { vs[i].m_positionSize.x, vs[i].m_positionSize.y, vs[i].m_positionSize.z };
                ImVec2 s;
                if (!ProjectPoint(a, s)) continue;
                float w = vs[i].m_positionSize.w;
                if (w < 1.0f) w = 1.0f;
                idl->AddCircleFilled(s, w * 0.5f, ToImColor(vs[i].m_color), 10);
            }
        }
    }

    // ----------------------------------------------------------------------------
    // 轨迹采样与速度着色辅助
    // ----------------------------------------------------------------------------
    // 按 0.1s 间隔节流采样当前绑定位置姿态，维护速度峰值与队列长度
    void SampleTrajectory()
    {
        if (g_Paused) return;
        static double last = 0.0;
        const double now = ImGui::GetTime();
        if (now - last < 0.1) return;
        if (!g_HasVal[R_X] || !g_HasVal[R_Y] || !g_HasVal[R_Z]) return;
        TrajPoint p;
        p.t = now;
        p.stamp = RoleOr(R_TS);
        p.pos[0] = (float)g_Val[R_X]; p.pos[1] = (float)g_Val[R_Y]; p.pos[2] = (float)g_Val[R_Z];
        p.quat[0] = (float)RoleOr(R_QW, 1.0);
        p.quat[1] = (float)RoleOr(R_QX);
        p.quat[2] = (float)RoleOr(R_QY);
        p.quat[3] = (float)RoleOr(R_QZ);
        p.vel[0] = (float)RoleOr(R_VX); p.vel[1] = (float)RoleOr(R_VY); p.vel[2] = (float)RoleOr(R_VZ);
        p.ang[0] = (float)RoleOr(R_WX); p.ang[1] = (float)RoleOr(R_WY); p.ang[2] = (float)RoleOr(R_WZ);
        g_Traj.push_back(p);
        const float vsp = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] + p.vel[2] * p.vel[2]);
        if (vsp > g_VelMax) g_VelMax = vsp;
        // 轨迹点数超出 6000 上限时批量移除最旧 1000 点防止无限增长
        if (g_Traj.size() > 6000) g_Traj.erase(g_Traj.begin(), g_Traj.begin() + 1000);
        last = now;
    }

    // 使用四元数虚部叉积优化公式将三维向量 v 按姿态 q 旋转
    void RotateByQuat(const float q[4], const float v[3], float o[3])
    {
        const float w = q[0], x = q[1], y = q[2], z = q[3];
        const float tx = 2.0f * (y * v[2] - z * v[1]);
        const float ty = 2.0f * (z * v[0] - x * v[2]);
        const float tz = 2.0f * (x * v[1] - y * v[0]);
        o[0] = v[0] + w * tx + (y * tz - z * ty);
        o[1] = v[1] + w * ty + (z * tx - x * tz);
        o[2] = v[2] + w * tz + (x * ty - y * tx);
    }

    // 按历史最大速度归一化后经 HSV 转 RGB 生成蓝至红热力色
    Im3d::Color SpeedColor(float v)
    {
        float t = g_VelMax > 1e-6f ? v / g_VelMax : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        const float h = (1.0f - t) * 240.0f;
        const float s = 0.85f, val = 1.0f;
        const float c = val * s;
        const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
        const float m = val - c;
        float r = 0.0f, g = 0.0f, b = 0.0f;
        const int hi = ((int)(h / 60.0f)) % 6;
        switch (hi)
        {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
        }
        return Im3d::Color(r + m, g + m, b + m, 1.0f);
    }

    // ----------------------------------------------------------------------------
    // 3D 轨迹视口交互与渲染
    // ----------------------------------------------------------------------------
    // 绘制交互式 3D 轨迹视口，处理轨道相机操控、网格与轨迹提交
    void Draw3DView()
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float w = std::max(160.0f, avail.x);
        const float h = std::max(200.0f, avail.y);
        const ImVec2 vpMin = ImGui::GetCursorScreenPos();
        const ImVec2 vpMax = ImVec2(vpMin.x + w, vpMin.y + h);

        // 使用覆盖视口的 InvisibleButton 捕获拖拽旋转、滚轮缩放与右键复位
        ImGui::InvisibleButton("##view3d", ImVec2(w, h),
            ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        ImGuiIO& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemActive())
        {
            g_CamYaw += io.MouseDelta.x * 0.35f;
            g_CamPitch = std::max(-89.0f, std::min(89.0f, g_CamPitch - io.MouseDelta.y * 0.35f));
        }
        if (hovered && io.MouseWheel != 0.0f)
            g_CamDist = std::max(0.3f, g_CamDist * std::pow(0.88f, io.MouseWheel));
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Right) && hovered)
        {
            g_CamYaw = -42.0f; g_CamPitch = 26.0f; g_CamInit = false;
        }

        float mn[3] = { 1e9f, 1e9f, 1e9f }, mx[3] = { -1e9f, -1e9f, -1e9f };
        for (const auto& p : g_Traj)
            for (int k = 0; k < 3; ++k)
            {
                mn[k] = std::min(mn[k], p.pos[k]);
                mx[k] = std::max(mx[k], p.pos[k]);
            }
        float bmin[3], bmax[3];
        // 按轨迹极值外扩 10% 并保底 0.6 边长防止静止时包围盒退化
        if (!g_Traj.empty())
        {
            for (int k = 0; k < 3; ++k)
            {
                const float ext = mx[k] - mn[k];
                const float margin = std::max(0.05f, ext * 0.10f);
                bmin[k] = mn[k] - margin;
                bmax[k] = mx[k] + margin;
                if (bmax[k] - bmin[k] < 0.6f)
                {
                    const float c = (bmin[k] + bmax[k]) * 0.5f;
                    bmin[k] = c - 0.3f;
                    bmax[k] = c + 0.3f;
                }
            }
        }
        else
        {
            for (int k = 0; k < 3; ++k) { bmin[k] = -1.0f; bmax[k] = 1.0f; }
        }
        float center[3], size[3];
        float maxDim = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            center[k] = (bmin[k] + bmax[k]) * 0.5f;
            size[k] = bmax[k] - bmin[k];
            maxDim = std::max(maxDim, size[k]);
        }
        if (!g_CamInit) { g_CamDist = maxDim * 1.7f; g_CamInit = true; }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        g_3d.vpMin = vpMin;
        g_3d.vpSize = ImVec2(w, h);
        g_3d.dl = dl;
        dl->AddRectFilled(vpMin, vpMax, IM_COL32(10, 13, 18, 255));
        BuildCamera(center);
        // 压入视口裁剪矩形约束投影图元不溢出 3D 面板边界
        dl->PushClipRect(vpMin, vpMax, true);

        // 同步相机视点与投影参数至 Im3d::AppData 并开启本帧录制
        Im3d::AppData& ad = Im3d::GetAppData();
        ad.m_viewportSize = Im3d::Vec2(w, h);
        ad.m_viewOrigin = Im3d::Vec3(g_3d.eye[0], g_3d.eye[1], g_3d.eye[2]);
        ad.m_viewDirection = Im3d::Vec3(g_3d.fwd[0], g_3d.fwd[1], g_3d.fwd[2]);
        ad.m_worldUp = Im3d::Vec3(0.0f, 0.0f, 1.0f);
        ad.m_projScaleY = 2.0f * g_3d.tanHalf;
        ad.m_projOrtho = false;

        Im3d::NewFrame();

        Im3d::SetSize(1.4f);
        Im3d::SetColor(0.38f, 0.48f, 0.62f, 1.0f);
        Im3d::DrawAlignedBox(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmax[0], bmax[1], bmax[2]));

        const Im3d::Color gridCol(0x232c39ff);
        const float step = maxDim / 10.0f;
        const int nx = std::max(2, std::min(20, (int)std::lround(size[0] / step)));
        const int ny = std::max(2, std::min(20, (int)std::lround(size[1] / step)));
        for (int i = 1; i < nx; ++i)
        {
            const float x = bmin[0] + size[0] * (float)i / (float)nx;
            Im3d::DrawLine(Im3d::Vec3(x, bmin[1], bmin[2]), Im3d::Vec3(x, bmax[1], bmin[2]), 1.0f, gridCol);
        }
        for (int i = 1; i < ny; ++i)
        {
            const float y = bmin[1] + size[1] * (float)i / (float)ny;
            Im3d::DrawLine(Im3d::Vec3(bmin[0], y, bmin[2]), Im3d::Vec3(bmax[0], y, bmin[2]), 1.0f, gridCol);
        }

        const float axisLen = maxDim * 0.25f;
        Im3d::SetSize(2.0f);
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0] + axisLen, bmin[1], bmin[2]), 2.0f, Im3d::Color(0.95f, 0.35f, 0.35f, 1.0f));
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0], bmin[1] + axisLen, bmin[2]), 2.0f, Im3d::Color(0.40f, 0.85f, 0.45f, 1.0f));
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0], bmin[1], bmin[2] + axisLen), 2.0f, Im3d::Color(0.40f, 0.60f, 1.00f, 1.0f));

        const int tn = (int)g_Traj.size();
        if (tn > 1)
        {
            Im3d::SetSize(2.5f);
            Im3d::BeginLineStrip();
            for (int i = 0; i < tn; ++i)
            {
                const TrajPoint& p = g_Traj[i];
                const float sp = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] + p.vel[2] * p.vel[2]);
                Im3d::Vertex(Im3d::Vec3(p.pos[0], p.pos[1], p.pos[2]), SpeedColor(sp));
            }
            Im3d::End();
        }
        if (tn > 0)
        {
            // 抽样至多约 200 个轨迹节点绘制散点并额外高亮绿色起点
            const int step = std::max(1, tn / 200);
            for (int i = 0; i < tn; i += step)
            {
                const TrajPoint& p = g_Traj[i];
                const float sp = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] + p.vel[2] * p.vel[2]);
                Im3d::DrawPoint(Im3d::Vec3(p.pos[0], p.pos[1], p.pos[2]), 4.0f, SpeedColor(sp));
            }
            Im3d::DrawPoint(Im3d::Vec3(g_Traj[0].pos[0], g_Traj[0].pos[1], g_Traj[0].pos[2]), 7.0f,
                Im3d::Color(0.45f, 0.95f, 0.50f, 1.0f));
        }

        // 绘制当前位姿立方体，按视图深度降序排序六个面实现画家算法遮挡
        if (tn > 0)
        {
            const float p[3] = { (float)RoleOr(R_X), (float)RoleOr(R_Y), (float)RoleOr(R_Z) };
            const float q[4] = { (float)RoleOr(R_QW, 1.0f), (float)RoleOr(R_QX), (float)RoleOr(R_QY), (float)RoleOr(R_QZ) };
            const float h = 0.20f;
            const float corners[8][3] = {
                { -h, -h, -h }, {  h, -h, -h }, {  h,  h, -h }, { -h,  h, -h },
                { -h, -h,  h }, {  h, -h,  h }, {  h,  h,  h }, { -h,  h,  h } };
            float wc[8][3];
            for (int i = 0; i < 8; ++i)
            {
                float o[3];
                RotateByQuat(q, corners[i], o);
                wc[i][0] = p[0] + o[0]; wc[i][1] = p[1] + o[1]; wc[i][2] = p[2] + o[2];
            }
            struct Face { int a, b, c, d; Im3d::Color col; };
            const Face faces[6] = {
                { 4, 5, 6, 7, Im3d::Color(0.26f, 0.56f, 0.95f, 1.0f) },
                { 0, 1, 2, 3, Im3d::Color(0.14f, 0.26f, 0.48f, 1.0f) },
                { 1, 2, 6, 5, Im3d::Color(0.95f, 0.28f, 0.24f, 1.0f) },
                { 0, 3, 7, 4, Im3d::Color(0.48f, 0.13f, 0.11f, 1.0f) },
                { 3, 2, 6, 7, Im3d::Color(0.28f, 0.85f, 0.36f, 1.0f) },
                { 0, 1, 5, 4, Im3d::Color(0.10f, 0.42f, 0.16f, 1.0f) } };
            float fdepth[6] = {};
            int order[6] = { 0, 1, 2, 3, 4, 5 };
            for (int f = 0; f < 6; ++f)
            {
                float v[3];
                ToView(wc[faces[f].a], v);
                fdepth[f] = v[2];
                for (int k : { faces[f].b, faces[f].c, faces[f].d })
                {
                    ToView(wc[k], v);
                    fdepth[f] += v[2];
                }
            }
            for (int i = 0; i < 5; ++i)
                for (int j = i + 1; j < 6; ++j)
                    if (fdepth[order[j]] > fdepth[order[i]]) std::swap(order[i], order[j]);
            for (int i = 0; i < 6; ++i)
            {
                const Face& f = faces[order[i]];
                Im3d::SetColor(f.col);
                Im3d::DrawQuadFilled(Im3d::Vec3(wc[f.a][0], wc[f.a][1], wc[f.a][2]),
                    Im3d::Vec3(wc[f.b][0], wc[f.b][1], wc[f.b][2]),
                    Im3d::Vec3(wc[f.c][0], wc[f.c][1], wc[f.c][2]),
                    Im3d::Vec3(wc[f.d][0], wc[f.d][1], wc[f.d][2]));
            }
            static const int edges[12][2] = {
                { 0,1 },{ 1,2 },{ 2,3 },{ 3,0 },{ 4,5 },{ 5,6 },{ 6,7 },{ 7,4 },
                { 0,4 },{ 1,5 },{ 2,6 },{ 3,7 } };
            Im3d::SetColor(0.92f, 0.95f, 1.0f, 1.0f);
            for (const auto& e : edges)
                Im3d::DrawLine(Im3d::Vec3(wc[e[0]][0], wc[e[0]][1], wc[e[0]][2]),
                    Im3d::Vec3(wc[e[1]][0], wc[e[1]][1], wc[e[1]][2]), 1.4f, Im3d::Color(0.92f, 0.95f, 1.0f, 1.0f));
        }

        // 结束 Im3d 帧构建并逐个提交生成的 3D 绘制列表
        Im3d::EndFrame();
        const Im3d::DrawList* lists = Im3d::GetDrawLists();
        const Im3d::U32 listCount = Im3d::GetDrawListCount();
        for (Im3d::U32 i = 0; i < listCount; ++i)
            RenderIm3dDrawList(lists[i]);

        // 在视口右侧绘制速度颜色映射图例条及极值刻度标签
        {
            const float bw = 14.0f, bh = 140.0f;
            const ImVec2 p0(vpMax.x - 92.0f, vpMin.y + 28.0f);
            const int steps = 48;
            for (int i = 0; i < steps; ++i)
            {
                const float f = 1.0f - (float)i / (float)(steps - 1);
                const ImU32 u = ToImColor(SpeedColor(f * g_VelMax));
                dl->AddRectFilled(ImVec2(p0.x, p0.y + bh * (float)i / steps),
                    ImVec2(p0.x + bw, p0.y + bh * (float)(i + 1) / steps + 0.5f), u);
            }
            dl->AddRect(p0, ImVec2(p0.x + bw, p0.y + bh), IM_COL32(200, 210, 220, 180));
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.2f", g_VelMax);
            dl->AddText(ImVec2(p0.x + bw + 6, p0.y - 4), IM_COL32(220, 225, 235, 230), buf);
            dl->AddText(ImVec2(p0.x + bw + 6, p0.y + bh - 12), IM_COL32(220, 225, 235, 230), "0.00 m/s");
            dl->AddText(ImVec2(p0.x - 4, p0.y - 20), IM_COL32(200, 210, 220, 230), "Speed");
        }

        // 在 12 像素屏幕半径内拾取最近轨迹点用于高亮与悬停详情展示
        int hoverIdx = -1;
        if (hovered)
        {
            const float mx2 = io.MousePos.x, my2 = io.MousePos.y;
            float best = 12.0f * 12.0f;
            for (int i = 0; i < tn; ++i)
            {
                ImVec2 s;
                if (!ProjectPoint(g_Traj[i].pos, s)) continue;
                const float dx = s.x - mx2, dy = s.y - my2;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best) { best = d2; hoverIdx = i; }
            }
        }
        if (hoverIdx >= 0)
        {
            ImVec2 s;
            if (ProjectPoint(g_Traj[hoverIdx].pos, s))
            {
                dl->AddCircle(s, 7.0f, IM_COL32(255, 220, 90, 255), 16, 2.0f);
                dl->AddCircleFilled(s, 3.0f, IM_COL32(255, 220, 90, 255));
            }
            const TrajPoint& p = g_Traj[hoverIdx];
            const float qw = p.quat[0], qx = p.quat[1], qy = p.quat[2], qz = p.quat[3];
            // 将四元数转换为欧拉角并对 asin 输入限幅以防浮点误差产生 NaN
            const float roll = std::atan2(2.0f * (qw * qx + qy * qz), 1.0f - 2.0f * (qx * qx + qy * qy)) * 57.29578f;
            const float pitch = std::asin(std::max(-1.0f, std::min(1.0f, 2.0f * (qw * qy - qz * qx)))) * 57.29578f;
            const float yaw = std::atan2(2.0f * (qw * qz + qx * qy), 1.0f - 2.0f * (qy * qy + qz * qz)) * 57.29578f;
            ImGui::BeginTooltip();
            ImGui::Text("Point #%d  (%.2f s)", hoverIdx, (float)(p.t - g_Traj[0].t));
            ImGui::Text("Timestamp %.0f ms", p.stamp);
            ImGui::Separator();
            ImGui::Text("Pos    %8.3f  %8.3f  %8.3f  m", p.pos[0], p.pos[1], p.pos[2]);
            ImGui::Text("Att    R %7.2f  P %7.2f  Y %7.2f  deg", roll, pitch, yaw);
            ImGui::Text("Vel    %8.3f  %8.3f  %8.3f  m/s", p.vel[0], p.vel[1], p.vel[2]);
            const float spd = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] + p.vel[2] * p.vel[2]);
            ImGui::Text("Speed  |v| %6.3f  m/s", spd);
            ImGui::Text("AngVel %8.3f  %8.3f  %8.3f  rad/s", p.ang[0], p.ang[1], p.ang[2]);
            ImGui::TextDisabled("q = %.4f %.4f %.4f %.4f", p.quat[0], p.quat[1], p.quat[2], p.quat[3]);
            ImGui::EndTooltip();
        }

        dl->PopClipRect();

        ImGui::SetCursorScreenPos(ImVec2(vpMin.x + 8.0f, vpMin.y + 8.0f));
        ImGui::TextDisabled("Left-drag rotate · Scroll zoom · Right double-click reset view");
        ImGui::SetCursorScreenPos(ImVec2(vpMin.x, vpMax.y));
        if (!g_Traj.empty())
            ImGui::TextDisabled("Bounds %.2f x %.2f x %.2f m · Points %d · Speed 0..%.2f m/s",
                size[0], size[1], size[2], tn, g_VelMax);
        else
            ImGui::TextDisabled("Bind x / y / z to record trajectory; hover points to inspect");
    }

    // ----------------------------------------------------------------------------
    // 主窗口渲染与布局
    // ----------------------------------------------------------------------------
    // 渲染 SLAM INS 主窗口，协调工具栏交互、字段映射面板及 3D 轨迹视图
    void DrawWindow(void*, int*)
    {
        const RuiHostApi* api = rui::Host();
        if (!api) { ImGui::TextDisabled("Host API unavailable."); return; }

        static bool sized = false;
        if (!sized)
        {
            sized = true;
            if (api->window_set_size)
                api->window_set_size("SLAM INS", 1480.0f, 900.0f);
        }
        // 仅在窗口聚焦且未输入文本时响应空格键切换暂停状态
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            g_Paused = !g_Paused;
        // 延迟至通道目录就绪后首次加载持久化的字段映射配置
        if (!g_MapLoaded && g_CatalogReady) { g_MapLoaded = true; LoadMap(); }

        int boundCount = 0;
        for (int r = 0; r < R_COUNT; ++r) if (!g_Bind[r].empty()) ++boundCount;
        if (IconButton("##side", IC_FIELD, "Show / Hide Fields & Mapping", g_SideOpen))
            g_SideOpen = !g_SideOpen;
        ImGui::SameLine(0, 8);
        ImGui::TextColored(ui::Color::AccentV4(), "SLAM");
        ImGui::SameLine(0, 0);
        ImGui::TextDisabled(" · INS");
        ImGui::SameLine(0, 14);
        ImGui::TextColored(boundCount > 0 ? ui::Color::SuccessV4() : ui::Color::TextMutedV4(),
            "%s", boundCount > 0 ? "Mapped" : "Unmapped");
        ImGui::SameLine(0, 12);
        ImGui::TextDisabled("Channels %d · Bound %d/14", (int)g_Chans.size(), boundCount);
        ImGui::SameLine(0, 12);
        if (IconButton("##pause", g_Paused ? IC_PLAY : IC_PAUSE, g_Paused ? "Resume" : "Pause"))
            g_Paused = !g_Paused;
        ImGui::SameLine(0, 2);
        if (IconButton("##clear", IC_TRASH, "Clear Trajectory"))
        {
            for (int r = 0; r < R_COUNT; ++r) { g_HX[r].clear(); g_HY[r].clear(); }
            g_Traj.clear();
            g_VelMax = 0.1f;
        }
        ImGui::SameLine(0, 8);
        ImGui::TextColored(g_Paused ? ui::Color::WarningV4() : ui::Color::SuccessV4(),
            "%s", g_Paused ? "Paused" : "Live");
        ImGui::Separator();

        const float bodyH = ImGui::GetContentRegionAvail().y;
        if (g_SideOpen)
        {
            ImGui::BeginChild("##sidepanel", ImVec2(760.0f, bodyH), true);
            const float innerH = ImGui::GetContentRegionAvail().y;
            ImGui::BeginChild("##browser", ImVec2(320.0f, innerH), false);
            DrawChannelBrowser();
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("##mapping", ImVec2(0, innerH), false);
            DrawMapping();
            ImGui::EndChild();
            ImGui::EndChild();
            ImGui::SameLine();
        }
        ImGui::BeginChild("##viz", ImVec2(0, bodyH), false);
        SampleTrajectory();
        Draw3DView();
        ImGui::EndChild();
    }
}

// ----------------------------------------------------------------------------
// 插件生命周期与导出符号
// ----------------------------------------------------------------------------
// 插件初始化入口，订阅通道目录并向宿主注册 SLAM INS 窗口
RUI_PLUGIN_SETUP("SLAM INS",
    "Robot-UI",
    "SLAM INS visualization with drag-and-drop protocol/logic field mapping",
    ROBOTUI_PLUGIN_HOST_VERSION)
{
    if (const RuiHostApi* api = rui::Host())
    {
        g_CatalogToken = rui::CatalogSubscribe(&OnCatalog, nullptr);
        api->window_add("SLAM INS", &DrawWindow, nullptr);
        RUI_LOG_INFO("SLAM INS plugin initialized");
    }
    else RUI_LOG_ERROR("HostApi not provided");
}

// 插件卸载入口，先停止预览再逐一退订通道与目录监听
RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    StopPreview();
    for (int r = 0; r < R_COUNT; ++r)
        if (g_Token[r] > 0) rui::UnsubscribeChannel(g_Token[r]);
    if (g_CatalogToken > 0) rui::CatalogUnsubscribe(g_CatalogToken);
}

RUI_PLUGIN_ID_SYMBOL("com.robotui.slam_ins")
RUI_PLUGIN_CHANNELS_SYMBOL("read:*")
RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
