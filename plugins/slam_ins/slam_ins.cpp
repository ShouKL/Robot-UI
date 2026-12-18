// ============================================================================
// slam_ins.cpp — SLAM 惯导可视化（专业字段映射界面）
// ----------------------------------------------------------------------------
// 设计参考 Foxglove Studio / PlotJuggler：
//   · 左栏「可用字段」：协议帧 / 逻辑变量按组折叠，实时值预览（可开关），
//     字段可拖拽、右键「绑定到…」；
//   · 中栏「字段映射」：按 时间 / 姿态 / 位置 / 速度 / 角速度 分组，
//     每行显示 参数位 / 已绑定帧字段 / 当前值 / 速率 / 解绑，支持拖入绑定；
//   · 右栏「可视化」：人工地平仪（横滚+俯仰）、数值面板、姿态/位置/速度/
//     角速度曲线、XY 轨迹；
//   · 只订阅被绑定的字段（预览开关只订阅 protocol/logic 通道）；
//   · 映射保存到插件数据目录 slam_ins_map.txt。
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
#include "../sdk/rui_ui.h"

namespace
{
    namespace ui = rui::ui;
    enum Role
    {
        R_TS, R_QW, R_QX, R_QY, R_QZ,
        R_X, R_Y, R_Z,
        R_VX, R_VY, R_VZ,
        R_WX, R_WY, R_WZ,
        R_COUNT
    };

    struct RoleDef
    {
        const char* key;
        const char* label;
        const char* unit;
        int         cat;      // 0 时间 1 姿态 2 位置 3 速度 4 角速度
    };
    const RoleDef kRole[R_COUNT] = {
        { "timestamp", "时间戳",     "ms",    0 },
        { "qw", "四元数 W", "",        1 },
        { "qx", "四元数 X", "",        1 },
        { "qy", "四元数 Y", "",        1 },
        { "qz", "四元数 Z", "",        1 },
        { "x",  "位置 X",   "m",       2 },
        { "y",  "位置 Y",   "m",       2 },
        { "z",  "位置 Z",   "m",       2 },
        { "vx", "速度 VX",  "m/s",     3 },
        { "vy", "速度 VY",  "m/s",     3 },
        { "vz", "速度 VZ",  "m/s",     3 },
        { "wx", "角速度 WX", "rad/s",  4 },
        { "wy", "角速度 WY", "rad/s",  4 },
        { "wz", "角速度 WZ", "rad/s",  4 } };
    const char* kCatName[5] = { "时间", "姿态（四元数）", "位置", "速度", "角速度" };
    const int   kCatBegin[5] = { R_TS, R_QW, R_X, R_VX, R_WX };
    const int   kCatEnd[5] = { R_TS + 1, R_QZ + 1, R_Z + 1, R_VZ + 1, R_WZ + 1 };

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


    // 预览：订阅全部 protocol/logic 通道显示实时值（不影响绑定订阅）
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

    struct TreeNode
    {
        std::string label;
        std::string path;
        std::map<std::string, TreeNode> children;
        std::vector<std::string> channels;
    };

    // 缓存目录：插件自身所在的文件夹下 data/（<插件目录>/data）
    void PluginModuleAnchor() {}
    std::string DataDir()
    {
        static const std::string dir = []() -> std::string
        {
#ifdef _WIN32
            HMODULE hm = nullptr;
            if (GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(&PluginModuleAnchor), &hm))
            {
                wchar_t buf[4096];
                const DWORD n = GetModuleFileNameW(hm, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
                if (n > 0)
                {
                    std::filesystem::path p(buf);
                    p = p.parent_path() / "data";
                    std::error_code ec;
                    std::filesystem::create_directories(p, ec);
                    const std::u8string u8 = p.u8string();
                    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
                }
            }
#endif
            return std::string(".");
        }();
        return dir;
    }
    std::string MapFile() { return DataDir() + "/slam_ins_map.txt"; }
    bool g_LoadingMap = false;
    void SaveMap(bool quiet = false);

    std::string Lower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
            [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    }
    bool IsProtocolId(const std::string& id) { return id.find("/protocol/") != std::string::npos; }
    bool IsLogicId(const std::string& id) { return id.find("/graph/") != std::string::npos; }
    std::string LeafOf(const std::string& id)
    {
        const size_t p = id.rfind('/');
        return p == std::string::npos ? id : id.substr(p + 1);
    }
    void SetStatus(const char* fmt, ...)
    {
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(g_Status, sizeof(g_Status), fmt, args);
        va_end(args);
    }

    // ---- 图标（VS Code Codicons 风格，ImDrawList 矢量绘制，无需字体/纹理） ----
    enum Icon
    {
        IC_TREE, IC_FIELD, IC_GRAPH, IC_SEARCH, IC_CHEV_L, IC_CHEV_R,
        IC_SAVE, IC_FOLDER, IC_PLAY, IC_PAUSE, IC_TRASH, IC_TARGET,
        IC_PLUS, IC_MINUS, IC_BOX, IC_BOX_ON, IC_BOX_PART
    };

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
            for (int i = -1; i <= 1; ++i)
            {
                dl->AddCircleFilled(ImVec2(x - r * 0.62f, y + i * r * 0.55f), r * 0.13f, col);
                dl->AddLine(ImVec2(x - r * 0.34f, y + i * r * 0.55f), ImVec2(x + r * 0.68f, y + i * r * 0.55f), col, 1.4f);
            }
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
        case IC_PLUS:
            dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
            dl->AddLine(ImVec2(x, y - r * 0.55f), ImVec2(x, y + r * 0.55f), col, 1.8f);
            break;
        case IC_MINUS:
            dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
            break;
        case IC_BOX:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            break;
        case IC_BOX_ON:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            dl->AddLine(ImVec2(x - r * 0.32f, y), ImVec2(x - r * 0.05f, y + r * 0.32f), col, 1.7f);
            dl->AddLine(ImVec2(x - r * 0.05f, y + r * 0.32f), ImVec2(x + r * 0.42f, y - r * 0.32f), col, 1.7f);
            break;
        case IC_BOX_PART:
            dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
            dl->AddLine(ImVec2(x - r * 0.3f, y), ImVec2(x + r * 0.3f, y), col, 1.7f);
            break;
        default: break;
        }
    }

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

    void PanelHeader(const char* title, Icon icon, bool* open)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = 24.0f;
        const float w = ImGui::GetContentRegionAvail().x;
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h),
            ui::Color::U32(ui::Color::HeaderV4()), 3.0f);
        DrawIcon(dl, icon, ImVec2(p.x + 14.0f, p.y + h * 0.5f), 14.0f, ui::Color::TextMuted());
        dl->AddText(ImVec2(p.x + 28.0f, p.y + (h - ImGui::GetTextLineHeight()) * 0.5f),
            ui::Color::Text(), title);
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - h, p.y));
        if (IconButton("##collapse", *open ? IC_CHEV_L : IC_CHEV_R, "收起 / 展开", false, h))
            *open = !*open;
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h + 2.0f));
        ImGui::Dummy(ImVec2(w, 0));
    }
    void ClearHistory(int r)
    {
        g_HX[r].clear();
        g_HY[r].clear();
        g_HasVal[r] = false;
        g_ValTime[r] = 0.0;
        g_Rate[r] = 0.0f;
        g_PrevT[r] = 0.0;
    }

    void OnSample(const RuiSample* s, void* user)
    {
        if (!s) return;
        const int r = (int)(intptr_t)user;
        if (r < 0 || r >= R_COUNT) return;
        double v = 0.0;
        if (s->type == RUI_VALUE_F64 && s->data) v = *(const double*)s->data;
        else if (s->type == RUI_VALUE_I64 && s->data) v = (double)*(const int64_t*)s->data;
        else if (s->type == RUI_VALUE_BOOL && s->data) v = *(const uint8_t*)s->data ? 1.0 : 0.0;
        else return;
        const double now = ImGui::GetTime();
        // 左侧列表的值：被绑定的字段同样是订阅的，也要刷新列表里的当前值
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
        const size_t cap = 4000;
        if (g_HX[r].size() > cap)
        {
            const size_t drop = g_HX[r].size() - cap + cap / 4;
            g_HX[r].erase(g_HX[r].begin(), g_HX[r].begin() + drop);
            g_HY[r].erase(g_HY[r].begin(), g_HY[r].begin() + drop);
        }
    }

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

    void StopPreview()
    {
        for (auto& kv : g_PrevTok)
            if (kv.second > 0) rui::UnsubscribeChannel(kv.second);
        g_PrevTok.clear();
    }

    void StartPreview()
    {
        for (const auto& kv : g_Chans)
        {
            if (!IsProtocolId(kv.first) && !IsLogicId(kv.first)) continue;
            if (g_PrevTok.find(kv.first) != g_PrevTok.end()) continue;
            const int tok = rui::SubscribeChannel(kv.first.c_str(), 100, &OnPreviewSample, nullptr);
            if (tok > 0) g_PrevTok[kv.first] = tok;
        }
        SetStatus("已订阅 %d 个字段", (int)g_PrevTok.size());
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

    void Unbind(int r)
    {
        if (g_Token[r] > 0) { rui::UnsubscribeChannel(g_Token[r]); g_Token[r] = 0; }
        g_Bind[r].clear();
        ClearHistory(r);
        if (!g_LoadingMap) SaveMap(true);
    }
    void Bind(int r, const std::string& id)
    {
        if (r < 0 || r >= R_COUNT) return;
        Unbind(r);
        if (id.empty()) return;
        g_Bind[r] = id;
        ClearHistory(r);
        g_Token[r] = rui::SubscribeChannel(id.c_str(), 50, &OnSample, (void*)(intptr_t)r);
        if (g_Token[r] <= 0) SetStatus("订阅失败: %s", id.c_str());
        if (!g_LoadingMap) SaveMap(true);
    }

    bool MatchesFilter(const std::string& id)
    {
        // 只展示 protocol 字段与 logic 变量；系统/输入类通道不在这里列出
        if (!IsProtocolId(id) && !IsLogicId(id)) return false;
        if (!g_ShowProto && IsProtocolId(id)) return false;
        if (!g_ShowLogic && IsLogicId(id)) return false;
        if (g_Filter[0] && Lower(id).find(Lower(g_Filter)) == std::string::npos) return false;
        return true;
    }

    std::string FindAuto(int r)
    {
        const std::string want = std::string("/") + kRole[r].key;
        for (const auto& kv : g_Chans)
        {
            const std::string& id = kv.first;
            if (!IsProtocolId(id)) continue;
            if (id.size() < want.size() || id.compare(id.size() - want.size(), want.size(), want) != 0) continue;
            const std::string head = id.substr(0, id.size() - want.size());
            if (head.size() >= 5 && head.compare(head.size() - 5, 5, "/INS/") == 0)
                return id;
        }
        return {};
    }
    void AutoBind()
    {
        int n = 0;
        for (int r = 0; r < R_COUNT; ++r)
        {
            const std::string id = FindAuto(r);
            if (!id.empty()) { Bind(r, id); ++n; }
        }
        SetStatus("自动匹配了 %d / %d 个字段", n, (int)R_COUNT);
    }

    void SaveMap(bool quiet)
    {
        std::ofstream f(MapFile(), std::ios::binary | std::ios::trunc);
        if (!f) { SetStatus("无法写入 %s", MapFile().c_str()); return; }
        for (int r = 0; r < R_COUNT; ++r)
            f << kRole[r].key << "=" << g_Bind[r] << "\n";
        if (!quiet) SetStatus("映射已保存");
    }
    void LoadMap()
    {
        std::ifstream f(MapFile(), std::ios::binary);
        if (!f) { SetStatus("没有已保存的映射"); return; }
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
        g_LoadingMap = true;
        for (int r = 0; r < R_COUNT; ++r)
        {
            const auto it = m.find(kRole[r].key);
            if (it != m.end() && !it->second.empty()) { Bind(r, it->second); ++n; }
        }
        g_LoadingMap = false;
        SetStatus("已读取映射（%d 个字段）", n);
    }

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

    // ---- 左栏：可用字段（层级树 / 搜索 / 折叠） ------------------------------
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
    bool IsFieldCategory(const std::string& category)
    {
        return category == "protocol" || category == "graph";
    }
    std::string FieldCategoryName(const std::string& category)
    {
        return category == "protocol" ? "Protocol" : "Logic";
    }
    TreeNode& EnsureFieldNode(std::map<std::string, TreeNode>& siblings,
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
    std::map<std::string, TreeNode> BuildFieldTree()
    {
        std::map<std::string, TreeNode> roots;
        std::set<std::string> systems;
        for (const auto& kv : g_Chans)
        {
            if (!MatchesFilter(kv.first))
                continue;
            const auto segs = SplitChannelPath(kv.first);
            if (segs.size() >= 2 && IsFieldCategory(segs[1]))
                systems.insert(segs[0]);
        }
        const bool categoryFirst = systems.size() <= 1;
        for (const auto& kv : g_Chans)
        {
            const std::string& id = kv.first;
            if (!MatchesFilter(id))
                continue;
            const auto segs = SplitChannelPath(id);
            if (segs.empty())
                continue;

            std::string rootLabel, rootPath;
            size_t restStart = 1;
            if (categoryFirst)
            {
                if (segs.size() >= 2 && IsFieldCategory(segs[1]))
                {
                    rootLabel = FieldCategoryName(segs[1]);
                    rootPath = segs[0] + "/" + segs[1];
                    restStart = 2;
                }
                else
                {
                    rootLabel = IsFieldCategory(segs[0]) ? FieldCategoryName(segs[0]) : segs[0];
                    rootPath = segs[0];
                }
            }
            else
            {
                rootLabel = segs[0];
                rootPath = segs[0];
            }

            TreeNode& root = EnsureFieldNode(roots, rootLabel, rootPath);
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
                if (!categoryFirst && i == 1 && IsFieldCategory(segs[i]))
                    label = FieldCategoryName(segs[i]);
                node = &EnsureFieldNode(node->children, label, path);
            }
            node->channels.push_back(id);
        }
        return roots;
    }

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
    void SetFieldSubtreePreview(const TreeNode& node, bool on)
    {
        for (const auto& id : node.channels)
            SubscribePreview(id, on);
        for (const auto& kv : node.children)
            SetFieldSubtreePreview(kv.second, on);
    }

    void DrawFieldRow(const std::string& id)
    {
        const auto it = g_Chans.find(id);
        if (it == g_Chans.end())
            return;
        const Chan& ch = it->second;
        ImGui::PushID(id.c_str());
        const bool sub = IsPreviewSubscribed(id);
        const bool bound = IsBoundTo(id);
        const Icon si = bound ? IC_BOX_ON : (sub ? IC_MINUS : IC_PLUS);
        if (IconButton("##sub", si,
            bound ? "已绑定到映射；点击加入 / 移出预览"
                  : (sub ? "取消预览订阅（100 ms）" : "订阅该字段用于预览（100 ms）"),
            false, 18.0f))
            SubscribePreview(id, !sub);
        ImGui::SameLine();

        const float right = ImGui::GetWindowContentRegionMax().x - 92.0f;
        const float leafW = std::max(70.0f, right - ImGui::GetCursorPosX());
        ImGui::Selectable(LeafOf(id).c_str(), false, ImGuiSelectableFlags_None, ImVec2(leafW, 0));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s\n拖动到中间参数位，或右键绑定", id.c_str());
        if (ImGui::BeginDragDropSource())
        {
            ImGui::SetDragDropPayload("RUI_CHANNEL", id.c_str(), id.size() + 1);
            ImGui::TextUnformatted(id.c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginPopupContextItem("##ctx"))
        {
            if (ch.has)
                ImGui::TextDisabled("当前值 %.4f", ch.value);
            ImGui::Separator();
            if (ImGui::MenuItem(sub ? "取消订阅" : "订阅该字段"))
                SubscribePreview(id, !sub);
            ImGui::Separator();
            for (int r = 0; r < R_COUNT; ++r)
                if (ImGui::MenuItem((std::string("绑定到: ") + kRole[r].label).c_str()))
                    Bind(r, id);
            ImGui::Separator();
            if (ImGui::MenuItem("全部解绑"))
                for (int r = 0; r < R_COUNT; ++r) Unbind(r);
            ImGui::EndPopup();
        }
        ImGui::SameLine(right);
        if (ch.has)
            ImGui::Text("%.3f", ch.value);
        else
            ImGui::TextDisabled(sub ? "等待" : "—");
        ImGui::PopID();
    }

    void DrawFieldTreeNode(const TreeNode& node, int depth)
    {
        int total = 0, subscribed = 0;
        CountFieldSubtree(node, total, subscribed);
        const Icon gi = (total > 0 && subscribed == total) ? IC_BOX_ON
            : (subscribed > 0 ? IC_BOX_PART : IC_BOX);
        ImGui::PushID(node.path.c_str());
        std::string tip = node.path + "\n" + std::to_string(subscribed) + "/" +
            std::to_string(total) + " 已预览\n点击整组预览订阅 / 取消";
        if (IconButton("##gsub", gi, tip.c_str(), false, 18.0f))
            SetFieldSubtreePreview(node, subscribed < total);
        ImGui::SameLine();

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

    void DrawChannelBrowser()
    {
        ImGui::Separator();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "搜索字段 / 帧名…", g_Filter, sizeof(g_Filter));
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
        if (ImGui::Checkbox("全部订阅", &allSubscribed))
        {
            if (allSubscribed) StartPreview();
            else StopPreview();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("订阅全部 Protocol / Logic 字段用于预览；\n再点一次取消全部预览订阅");
        ImGui::SameLine();
        ImGui::TextDisabled("%d/%d 已订阅", previewSubscribed, totalSelectable);
        ImGui::Spacing();

        ImGui::BeginChild("##chanlist", ImVec2(0, 0), false);
        auto roots = BuildFieldTree();
        if (roots.empty())
            ImGui::TextDisabled(g_Filter[0] ? "没有匹配的字段" : "暂无可选字段");
        else
            for (const auto& kv : roots)
                DrawFieldTreeNode(kv.second, 0);
        ImGui::EndChild();
    }

    // ---- 中栏：字段映射 ----------------------------------------------------
    void DrawMapping()
    {
        ImGui::Separator();
        if (IconButton("##unbindall", IC_TRASH, "全部解绑"))
        {
            for (int r = 0; r < R_COUNT; ++r) Unbind(r);
            SetStatus("映射已清空");
        }
        ImGui::SameLine(0, 4);
        if (IconButton("##save", IC_SAVE, "保存映射")) SaveMap();
        ImGui::SameLine(0, 4);
        if (IconButton("##load", IC_FOLDER, "读取映射")) LoadMap();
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
                ImGui::TableSetupColumn("参数", ImGuiTableColumnFlags_WidthFixed, 104.0f);
                ImGui::TableSetupColumn("绑定字段", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("值", ImGuiTableColumnFlags_WidthFixed, 98.0f);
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
                    const std::string shown = bound ? g_Bind[r] : std::string("拖入字段…");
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
                        ImGui::SetTooltip("点击右侧 × 解绑；可从左侧把字段拖到这一行");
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

    // ---- 右栏：3D 可视化（im3d，唯一一张图） --------------------------------
    struct TrajPoint
    {
        double t = 0.0;        // 本机时间（s）
        double stamp = 0.0;    // INS 时间戳（ms）
        float  pos[3] = {};
        float  quat[4] = { 1.0f, 0.0f, 0.0f, 0.0f };
        float  vel[3] = {};
        float  ang[3] = {};
    };
    std::vector<TrajPoint> g_Traj;
    float g_VelMax = 0.1f;   // 轨迹速度上界（配色用，只增不减，清空时复位）

    float g_CamYaw = -42.0f;    // 度
    float g_CamPitch = 26.0f;   // 度
    float g_CamDist = 3.0f;     // 米
    bool  g_CamInit = false;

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
        const float wup[3] = { 0.0f, 0.0f, 1.0f };
        VCross(g_3d.fwd, wup, g_3d.right);
        VNorm(g_3d.right);
        VCross(g_3d.right, g_3d.fwd, g_3d.up);
        VNorm(g_3d.up);
        g_3d.tanHalf = 0.4663f;                       // fovY ≈ 50°
        g_3d.aspect = g_3d.vpSize.y > 1.0f ? g_3d.vpSize.x / g_3d.vpSize.y : 1.0f;
    }

    inline void ToView(const float p[3], float v[3])
    {
        const float d[3] = { p[0] - g_3d.eye[0], p[1] - g_3d.eye[1], p[2] - g_3d.eye[2] };
        v[0] = VDot(d, g_3d.right);
        v[1] = VDot(d, g_3d.up);
        v[2] = VDot(d, g_3d.fwd);
    }

    inline bool ViewToScreen(const float v[3], ImVec2& s)
    {
        if (v[2] < 0.05f) return false;
        const float nx = v[0] / (v[2] * g_3d.tanHalf * g_3d.aspect);
        const float ny = v[1] / (v[2] * g_3d.tanHalf);
        s.x = g_3d.vpMin.x + (nx * 0.5f + 0.5f) * g_3d.vpSize.x;
        s.y = g_3d.vpMin.y + (0.5f - ny * 0.5f) * g_3d.vpSize.y;
        return true;
    }

    bool ProjectPoint(const float p[3], ImVec2& s, float* depth = nullptr)
    {
        float v[3];
        ToView(p, v);
        if (!ViewToScreen(v, s)) return false;
        if (depth) *depth = v[2];
        return true;
    }

    ImU32 ToImColor(Im3d::Color c)
    {
        const ImU32 v = (ImU32)c;
        const ImU32 r = (v >> 24) & 255, g = (v >> 16) & 255, b = (v >> 8) & 255, a = v & 255;
        return (a << 24) | (b << 16) | (g << 8) | r;
    }

    // im3d 输出（世界坐标顶点）→ ImDrawList，线段按近平面裁剪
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

    void SampleTrajectory()
    {
        if (g_Paused) return;
        static double last = 0.0;
        const double now = ImGui::GetTime();
        if (now - last < 0.1) return;   // 10 Hz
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
        if (g_Traj.size() > 6000) g_Traj.erase(g_Traj.begin(), g_Traj.begin() + 1000);
        last = now;
    }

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

    // 速度配色：蓝（慢）→ 青 → 绿 → 黄 → 红（快）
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

    void Draw3DView()
    {
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float w = std::max(160.0f, avail.x);
        const float h = std::max(200.0f, avail.y);
        const ImVec2 vpMin = ImGui::GetCursorScreenPos();
        const ImVec2 vpMax = ImVec2(vpMin.x + w, vpMin.y + h);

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

        // 自动适配轨迹的长方体包围盒（AABB）：三个方向各自按数据范围 + 10% 边距，
        // 每个方向最小 0.6 m；没有数据时是一个 2×2×2 的参考盒。
        float mn[3] = { 1e9f, 1e9f, 1e9f }, mx[3] = { -1e9f, -1e9f, -1e9f };
        for (const auto& p : g_Traj)
            for (int k = 0; k < 3; ++k)
            {
                mn[k] = std::min(mn[k], p.pos[k]);
                mx[k] = std::max(mx[k], p.pos[k]);
            }
        float bmin[3], bmax[3];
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
        dl->PushClipRect(vpMin, vpMax, true);

        Im3d::AppData& ad = Im3d::GetAppData();
        ad.m_viewportSize = Im3d::Vec2(w, h);
        ad.m_viewOrigin = Im3d::Vec3(g_3d.eye[0], g_3d.eye[1], g_3d.eye[2]);
        ad.m_viewDirection = Im3d::Vec3(g_3d.fwd[0], g_3d.fwd[1], g_3d.fwd[2]);
        ad.m_worldUp = Im3d::Vec3(0.0f, 0.0f, 1.0f);
        ad.m_projScaleY = 2.0f * g_3d.tanHalf;
        ad.m_projOrtho = false;

        Im3d::NewFrame();

        // 长方体线框
        Im3d::SetSize(1.4f);
        Im3d::SetColor(0.38f, 0.48f, 0.62f, 1.0f);
        Im3d::DrawAlignedBox(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmax[0], bmax[1], bmax[2]));

        // 底面网格：按长宽比例分格（每格约 1/10 最大边）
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

        // 世界坐标轴（放在长方体最小角）
        const float axisLen = maxDim * 0.25f;
        Im3d::SetSize(2.0f);
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0] + axisLen, bmin[1], bmin[2]), 2.0f, Im3d::Color(0.95f, 0.35f, 0.35f, 1.0f));
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0], bmin[1] + axisLen, bmin[2]), 2.0f, Im3d::Color(0.40f, 0.85f, 0.45f, 1.0f));
        Im3d::DrawLine(Im3d::Vec3(bmin[0], bmin[1], bmin[2]), Im3d::Vec3(bmin[0], bmin[1], bmin[2] + axisLen), 2.0f, Im3d::Color(0.40f, 0.60f, 1.00f, 1.0f));

        // 轨迹（颜色 = 速度）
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

        // 移动物体：六面不同颜色的立方体（按 INS 位置/四元数位姿摆放）
        if (tn > 0)
        {
            const float p[3] = { (float)RoleOr(R_X), (float)RoleOr(R_Y), (float)RoleOr(R_Z) };
            const float q[4] = { (float)RoleOr(R_QW, 1.0f), (float)RoleOr(R_QX), (float)RoleOr(R_QY), (float)RoleOr(R_QZ) };
            const float h = 0.20f;   // 0.4 m 立方体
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
                { 4, 5, 6, 7, Im3d::Color(0.26f, 0.56f, 0.95f, 1.0f) },  // +Z 顶：蓝
                { 0, 1, 2, 3, Im3d::Color(0.14f, 0.26f, 0.48f, 1.0f) },  // -Z 底：深蓝
                { 1, 2, 6, 5, Im3d::Color(0.95f, 0.28f, 0.24f, 1.0f) },  // +X：红
                { 0, 3, 7, 4, Im3d::Color(0.48f, 0.13f, 0.11f, 1.0f) },  // -X：深红
                { 3, 2, 6, 7, Im3d::Color(0.28f, 0.85f, 0.36f, 1.0f) },  // +Y 机头：绿
                { 0, 1, 5, 4, Im3d::Color(0.10f, 0.42f, 0.16f, 1.0f) } };// -Y：深绿
            // 按深度排序（远的先画），避免面互相覆盖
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
            // 白色细边，勾出立方体轮廓
            static const int edges[12][2] = {
                { 0,1 },{ 1,2 },{ 2,3 },{ 3,0 },{ 4,5 },{ 5,6 },{ 6,7 },{ 7,4 },
                { 0,4 },{ 1,5 },{ 2,6 },{ 3,7 } };
            Im3d::SetColor(0.92f, 0.95f, 1.0f, 1.0f);
            for (const auto& e : edges)
                Im3d::DrawLine(Im3d::Vec3(wc[e[0]][0], wc[e[0]][1], wc[e[0]][2]),
                    Im3d::Vec3(wc[e[1]][0], wc[e[1]][1], wc[e[1]][2]), 1.4f, Im3d::Color(0.92f, 0.95f, 1.0f, 1.0f));
        }

        Im3d::EndFrame();
        const Im3d::DrawList* lists = Im3d::GetDrawLists();
        const Im3d::U32 listCount = Im3d::GetDrawListCount();
        for (Im3d::U32 i = 0; i < listCount; ++i)
            RenderIm3dDrawList(lists[i]);

        // 速度色标（右上角）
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
            dl->AddText(ImVec2(p0.x - 4, p0.y - 20), IM_COL32(200, 210, 220, 230), "速度");
        }

        // 鼠标悬浮轨迹点 → 显示该点信息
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
            const float roll = std::atan2(2.0f * (qw * qx + qy * qz), 1.0f - 2.0f * (qx * qx + qy * qy)) * 57.29578f;
            const float pitch = std::asin(std::max(-1.0f, std::min(1.0f, 2.0f * (qw * qy - qz * qx)))) * 57.29578f;
            const float yaw = std::atan2(2.0f * (qw * qz + qx * qy), 1.0f - 2.0f * (qy * qy + qz * qz)) * 57.29578f;
            ImGui::BeginTooltip();
            ImGui::Text("轨迹点 #%d  (%.2f s)", hoverIdx, (float)(p.t - g_Traj[0].t));
            ImGui::Text("时间戳 %.0f ms", p.stamp);
            ImGui::Separator();
            ImGui::Text("位置   %8.3f  %8.3f  %8.3f  m", p.pos[0], p.pos[1], p.pos[2]);
            ImGui::Text("姿态   R %7.2f  P %7.2f  Y %7.2f  deg", roll, pitch, yaw);
            ImGui::Text("速度   %8.3f  %8.3f  %8.3f  m/s", p.vel[0], p.vel[1], p.vel[2]);
            const float spd = std::sqrt(p.vel[0] * p.vel[0] + p.vel[1] * p.vel[1] + p.vel[2] * p.vel[2]);
            ImGui::Text("速度 |v|   %6.3f  m/s", spd);
            ImGui::Text("角速度 %8.3f  %8.3f  %8.3f  rad/s", p.ang[0], p.ang[1], p.ang[2]);
            ImGui::TextDisabled("q = %.4f %.4f %.4f %.4f", p.quat[0], p.quat[1], p.quat[2], p.quat[3]);
            ImGui::EndTooltip();
        }

        dl->PopClipRect();

        // 操作提示
        ImGui::SetCursorScreenPos(ImVec2(vpMin.x + 8.0f, vpMin.y + 8.0f));
        ImGui::TextDisabled("左键拖拽旋转 · 滚轮缩放 · 右键双击复位视图");
        ImGui::SetCursorScreenPos(ImVec2(vpMin.x, vpMax.y));
        if (!g_Traj.empty())
            ImGui::TextDisabled("范围 %.2f × %.2f × %.2f m · 轨迹点 %d · 速度 0..%.2f m/s",
                size[0], size[1], size[2], tn, g_VelMax);
        else
            ImGui::TextDisabled("绑定 x / y / z 后记录轨迹；鼠标悬浮轨迹点可查看该点信息");
    }
    void DrawWindow(void*, int*)
    {
        const RuiHostApi* api = rui::Host();
        if (!api) { ImGui::TextDisabled("Host API unavailable."); return; }

        static bool sized = false;
        if (!sized)
        {
            sized = true;
            if (api->window_set_size)
                api->window_set_size("SLAM 惯导", 1480.0f, 900.0f);
        }
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
            !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Space, false))
            g_Paused = !g_Paused;
        if (!g_MapLoaded && g_CatalogReady) { g_MapLoaded = true; LoadMap(); }

        // 顶部工具条（VS Code 风格）
        int boundCount = 0;
        for (int r = 0; r < R_COUNT; ++r) if (!g_Bind[r].empty()) ++boundCount;
        if (IconButton("##side", IC_FIELD, "显示 / 隐藏 字段与映射", g_SideOpen))
            g_SideOpen = !g_SideOpen;
        ImGui::SameLine(0, 8);
        ImGui::TextColored(ui::Color::AccentV4(), "SLAM");
        ImGui::SameLine(0, 0);
        ImGui::TextDisabled(" · 惯导");
        ImGui::SameLine(0, 14);
        ImGui::TextColored(boundCount > 0 ? ui::Color::SuccessV4() : ui::Color::TextMutedV4(),
            "%s", boundCount > 0 ? "● 已映射" : "○ 未映射");
        ImGui::SameLine(0, 12);
        ImGui::TextDisabled("通道 %d · 绑定 %d/14", (int)g_Chans.size(), boundCount);
        ImGui::SameLine(0, 12);
        if (IconButton("##pause", g_Paused ? IC_PLAY : IC_PAUSE, g_Paused ? "继续" : "暂停"))
            g_Paused = !g_Paused;
        ImGui::SameLine(0, 2);
        if (IconButton("##clear", IC_TRASH, "清空轨迹"))
        {
            for (int r = 0; r < R_COUNT; ++r) { g_HX[r].clear(); g_HY[r].clear(); }
            g_Traj.clear();
            g_VelMax = 0.1f;
        }
        ImGui::SameLine(0, 8);
        ImGui::TextColored(g_Paused ? ui::Color::WarningV4() : ui::Color::SuccessV4(),
            "%s", g_Paused ? "已暂停" : "实时");
        ImGui::Separator();

        const float bodyH = ImGui::GetContentRegionAvail().y;
        // 一层折叠：可用字段 + 字段映射合并成一个面板，整块收起/展开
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
} // namespace

RUI_PLUGIN_SETUP("SLAM 惯导",
    "Robot-UI",
    "SLAM INS visualization with drag-and-drop protocol/logic field mapping",
    ROBOTUI_PLUGIN_HOST_VERSION)
{
    if (const RuiHostApi* api = rui::Host())
    {
        g_CatalogToken = rui::CatalogSubscribe(&OnCatalog, nullptr);
        api->window_add("SLAM 惯导", &DrawWindow, nullptr);
        RUI_LOG_INFO("SLAM INS plugin initialized");
    }
    else RUI_LOG_ERROR("HostApi not provided");
}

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
