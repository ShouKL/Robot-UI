// ============================================================================
// perf_monitor.cpp — 性能监视插件
// ----------------------------------------------------------------------------
// 显示 FPS、帧时间、Draw call、顶点数、窗口/插件数、进程内存。
// 两种形态：面板窗口 / 屏幕角落浮层。
// ============================================================================

#include "rui_plugin.h"
#include "rui_ui.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <windows.h>
#include <psapi.h>

#include <string>
#include <vector>
#include <cstdio>
#include <algorithm>

// ---------------------------------------------------------------------------
// 设置
// ---------------------------------------------------------------------------
struct Settings
{
    bool  overlay   = false;   // 角落浮层
    bool  showMem   = true;
    float sampleWin = 1.0f;    // 秒（滑动平均）
};
static Settings g_Set;

static const char *SettingsPath()
{
    static std::string path;
    if (path.empty())
    {
        const RuiHostApi *api = rui::Host();
        if (api && api->data_dir && api->data_dir()[0])
            path = std::string(api->data_dir()) + "/perf.yaml";
        else
            path = "perf.yaml";
    }
    return path.c_str();
}

static void Load()
{
    FILE *f = nullptr;
    if (fopen_s(&f, SettingsPath(), "rb") != 0 || !f) return;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char key[64] = {}, val[128] = {};
        if (std::sscanf(line, "%63[^:]: %127[^\n]", key, val) == 2)
        {
            if (std::strcmp(key, "overlay") == 0) g_Set.overlay = std::atoi(val) != 0;
            else if (std::strcmp(key, "show_mem") == 0) g_Set.showMem = std::atoi(val) != 0;
        }
    }
    fclose(f);
}

static void Save()
{
    FILE *f = nullptr;
    if (fopen_s(&f, SettingsPath(), "wb") != 0 || !f) return;
    std::fprintf(f, "overlay: %d\n", g_Set.overlay ? 1 : 0);
    std::fprintf(f, "show_mem: %d\n", g_Set.showMem ? 1 : 0);
    fclose(f);
}

// ---------------------------------------------------------------------------
// 采样
// ---------------------------------------------------------------------------
struct Sample
{
    float fps = 0.0f;
    float ms = 0.0f;
    int   draws = 0;
    int   verts = 0;
    int   windows = 0;
    int   openWindows = 0;
    int   plugins = 0;
    float memMB = 0.0f;
};
static Sample g_S;

static float MemMB()
{
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return pmc.WorkingSetSize / (1024.0f * 1024.0f);
    return 0.0f;
}

static void SampleNow()
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    ImGuiIO &io = ImGui::GetIO();

    g_S.fps = (io.Framerate > 0.0f) ? io.Framerate : 0.0f;
    g_S.ms  = (g_S.fps > 0.0f) ? (1000.0f / g_S.fps) : 0.0f;

    if (ctx)
    {
        // ctx->Windows 是窗口池（已销毁的条目仍在），只数「当前可见」的
        int visible = 0;
        for (ImGuiWindow *w : ctx->Windows)
        {
            if (!w || w->IsFallbackWindow) continue;
            if (!w->Active) continue;          // 本帧没绘制
            if (w->Name && w->Name[0] == '#') continue;
            if (w->Size.x < 32.0f || w->Size.y < 32.0f) continue;
            ++visible;
        }
        g_S.windows = visible;
        // 已打开的插件窗口数（逻辑窗口，不受标签页可见性影响）
        if (const RuiHostApi *a = rui::Host())
        {
            if (a->window_list_open)
            {
                const char *titles[64] = {};
                g_S.openWindows = a->window_list_open(titles, 64);
                if (a->panel_open_count)
                    g_S.openWindows += a->panel_open_count();
            }
        }
        // 顶点/索引统计来自 ImDrawData
        if (ImDrawData *dd = ImGui::GetDrawData())
        {
            g_S.verts = dd->TotalVtxCount;
            g_S.draws = dd->CmdListsCount;
        }
    }



    if (g_Set.showMem)
        g_S.memMB = MemMB();
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------
static void DrawRows()
{
    ImGui::Text("FPS          %.1f", g_S.fps);
    ImGui::Text("Frame        %.2f ms", g_S.ms);
    ImGui::Text("Draw data    %d verts", g_S.verts);
    ImGui::Text("Windows      %d (draw %d)", g_S.openWindows, g_S.windows);
    if (g_Set.showMem)
        ImGui::Text("Memory       %.1f MB", g_S.memMB);
}

static void DrawOverlay(void *)
{
    // 只用缓存值：overlay 在窗口栈之外绘制，不能再调用任何 Begin/查询类 API
    if (!g_Set.overlay)
        return;

    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 vp = ImGui::GetMainViewport()->Pos;
    const ImVec2 p0(vp.x + 12, vp.y + 12);

    char buf[256];
    std::snprintf(buf, sizeof(buf), "FPS %.0f | %.1f ms%s",
                  g_S.fps, g_S.ms, g_Set.showMem ? "" : "");
    const ImVec2 sz = ImGui::CalcTextSize(buf);

    dl->AddRectFilled(p0, ImVec2(p0.x + sz.x + 18, p0.y + sz.y + 12),
                      IM_COL32(20, 22, 26, 200), 6.0f);
    dl->AddText(ImVec2(p0.x + 9, p0.y + 6), IM_COL32(140, 230, 160, 255), buf);
}

static void DrawPanel(void *, int *pOpen)
{
    bool open = pOpen ? (*pOpen != 0) : true;

    const bool began = ImGui::Begin("Performance", &open);

    if (began)
    {
        DrawRows();
        ImGui::Separator();
        if (ImGui::Checkbox("Corner overlay", &g_Set.overlay)) Save();
        if (ImGui::Checkbox("Show memory", &g_Set.showMem))   Save();
    }

    // Begin 返回 false 也必须 End，且只 End 一次
    ImGui::End();

    if (pOpen)
        *pOpen = open ? 1 : 0;
}
// ---------------------------------------------------------------------------
// 入口
// ---------------------------------------------------------------------------
static void OnTick(void *, float)
{
    // tick 在 ImGui 帧之外执行，不能调用任何 ImGui API
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    if (!ctx || !ctx->WithinFrameScope)
        return;
    SampleNow();
}

RUI_PLUGIN_SETUP("Performance", "Robot-UI", "FPS / frame time / draw data / memory monitor", "1.0.0")
{
    const RuiHostApi *api = rui::Host();
    Load();

    if (api && api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.5f);

    if (api && api->window_add)
        api->window_add("Performance", &DrawPanel, nullptr);
    if (api && api->window_set_size)
        api->window_set_size("Performance", 300.0f, 260.0f);

    RUI_LOG_INFO("[PerfMonitor] ready");
}

RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
