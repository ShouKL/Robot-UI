// ============================================================================
// File   : plugins/perf_monitor/perf_monitor.cpp
// Module : Plugin / Monitor
// Brief  : 实现渲染帧率、帧耗时、绘制批次、窗口数与进程内存的性能监控插件
// Details:
//   - SampleNow 统计 ImGui 帧率、可见窗口数与 ImDrawData 顶点数/列表数，并调用 MemMB 读取工作集内存
//   - 提供 DrawPanel 面板与 DrawOverlay 悬浮条，通过 Load/Save 持久化 perf.yaml 中的开关设置
//   - 在 RUI_PLUGIN_SETUP 中注册 0.5s 周期 OnTick 采样、悬浮层及 Performance 窗口
// ============================================================================
#include "rui_plugin.h"
#include "rui_util.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <windows.h>
#include <psapi.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

// ----------------------------------------------------------------------------
// 配置状态与持久化
// ----------------------------------------------------------------------------
// 保存性能监控浮窗与内存显示的配置状态
struct Settings
{
    bool  overlay = false;
    bool  showMem = true;
};
static Settings g_Set;

// 返回 perf.yaml 配置文件路径，优先使用宿主数据目录
static std::string SettingsPath()
{
    const RuiHostApi *api = rui::Host();
    if (api && api->data_dir && api->data_dir()[0])
        return std::string(api->data_dir()) + "/perf.yaml";
    return "perf.yaml";
}

// 从 perf.yaml 读取浮窗与内存显示开关配置
static void Load()
{
    // 使用 UTF-8 路径封装打开文件，兼容 Windows 宽字符路径
    FILE *f = rui::OpenUtf8File(SettingsPath(), L"rb");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char key[64] = {}, val[128] = {};
        if (std::sscanf(line, "%63[^:]: %127[^\r\n]", key, val) == 2)
        {
            if (std::strcmp(key, "overlay") == 0) g_Set.overlay = std::atoi(val) != 0;
            else if (std::strcmp(key, "show_mem") == 0) g_Set.showMem = std::atoi(val) != 0;
        }
    }
    fclose(f);
}

// 将当前监控配置写回 perf.yaml 配置文件
static void Save()
{
    const std::string sp = SettingsPath();
    const auto p = rui::Utf8Path(sp);
    if (p.has_parent_path())
    {
        // 写入前自动创建缺失父目录并忽略错误，防止路径异常中断
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    FILE *f = rui::OpenUtf8File(sp, L"wb");
    if (!f) return;
    std::fprintf(f, "overlay: %d\n", g_Set.overlay ? 1 : 0);
    std::fprintf(f, "show_mem: %d\n", g_Set.showMem ? 1 : 0);
    fclose(f);
}

// ----------------------------------------------------------------------------
// 性能采样与统计
// ----------------------------------------------------------------------------
// 缓存单次采样得到的帧率、绘制量与内存指标
struct Sample
{
    float fps = 0.0f;
    float ms = 0.0f;
    int   draws = 0;
    int   verts = 0;
    int   windows = 0;
    int   openWindows = 0;
    float memMB = 0.0f;
};
static Sample g_S;

// 通过 Windows PSAPI 查询当前进程工作集内存并换算为 MB
static float MemMB()
{
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return pmc.WorkingSetSize / (1024.0f * 1024.0f);
    return 0.0f;
}

// 采集 ImGui 帧率、窗口数量、绘制批次及进程内存占用
static void SampleNow()
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    ImGuiIO &io = ImGui::GetIO();

    g_S.fps = (io.Framerate > 0.0f) ? io.Framerate : 0.0f;
    g_S.ms  = (g_S.fps > 0.0f) ? (1000.0f / g_S.fps) : 0.0f;

    if (ctx)
    {
        int visible = 0;
        for (ImGuiWindow *w : ctx->Windows)
        {
            // 排除 ImGui 兜底、未激活、内部及过小窗口，仅统计有效可见窗口
            if (!w || w->IsFallbackWindow) continue;
            if (!w->Active) continue;
            if (w->Name && w->Name[0] == '#') continue;
            if (w->Size.x < 32.0f || w->Size.y < 32.0f) continue;
            ++visible;
        }
        g_S.windows = visible;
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
        // 优先读取帧末有效 ImDrawData，否则回退累加活跃窗口绘制列表
        if (ImDrawData *dd = ImGui::GetDrawData(); dd && dd->Valid)
        {
            g_S.verts = dd->TotalVtxCount;
            g_S.draws = dd->CmdListsCount;
        }
        else
        {
            int totalVerts = 0;
            int lists = 0;
            for (ImGuiWindow *w : ctx->Windows)
            {
                if (!w || !w->Active || !w->DrawList) continue;
                totalVerts += w->DrawList->VtxBuffer.Size;
                ++lists;
            }
            g_S.verts = totalVerts;
            g_S.draws = lists;
        }
    }

    if (g_Set.showMem)
        g_S.memMB = MemMB();
}

// ----------------------------------------------------------------------------
// 界面渲染与插件入口
// ----------------------------------------------------------------------------
// 在性能面板中逐行渲染帧率、绘制数据、窗口及内存信息
static void DrawRows()
{
    ImGui::Text("FPS          %.1f", g_S.fps);
    ImGui::Text("Frame        %.2f ms", g_S.ms);
    ImGui::Text("Draw data    %d verts (%d lists)", g_S.verts, g_S.draws);
    ImGui::Text("Windows      %d (draw %d)", g_S.openWindows, g_S.windows);
    if (g_Set.showMem)
        ImGui::Text("Memory       %.1f MB", g_S.memMB);
}

// 在主视口左上角前景绘制半透明性能角标浮窗
static void DrawOverlay(void *)
{
    if (!g_Set.overlay)
        return;

    // 使用前景 DrawList 并锚定主视口坐标，确保浮窗不被其他窗口遮挡
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImVec2 vp = ImGui::GetMainViewport()->Pos;
    const ImVec2 p0(vp.x + 12, vp.y + 12);

    char buf[256];
    if (g_Set.showMem)
        std::snprintf(buf, sizeof(buf), "FPS %.0f | %.1f ms | %.0f MB", g_S.fps, g_S.ms, g_S.memMB);
    else
        std::snprintf(buf, sizeof(buf), "FPS %.0f | %.1f ms", g_S.fps, g_S.ms);
    const ImVec2 sz = ImGui::CalcTextSize(buf);

    dl->AddRectFilled(p0, ImVec2(p0.x + sz.x + 18, p0.y + sz.y + 12),
                      IM_COL32(20, 22, 26, 200), 6.0f);
    dl->AddText(ImVec2(p0.x + 9, p0.y + 6), IM_COL32(140, 230, 160, 255), buf);
}

// 渲染性能监控面板及开关控件，变更后立即持久化
static void DrawPanel(void *, int *)
{
    DrawRows();
    ImGui::Separator();
    if (ImGui::Checkbox("Corner overlay", &g_Set.overlay)) Save();
    if (ImGui::Checkbox("Show memory", &g_Set.showMem))   Save();
}
// 在定时回调中确认处于 ImGui 帧作用域后执行性能采样
static void OnTick(void *, float)
{
    ImGuiContext *ctx = ImGui::GetCurrentContext();
    // 必须确保 ImGui 上下文处于 WithinFrameScope 再采样，防止跨帧状态异常
    if (!ctx || !ctx->WithinFrameScope)
        return;
    SampleNow();
}

// 加载配置并向宿主注册定时采样、前景浮窗与默认尺寸窗口
RUI_PLUGIN_SETUP("Performance", "Robot-UI", "FPS / frame time / draw data / memory monitor", ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();
    Load();

    if (api && api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.5f);
    if (api && api->overlay_add)
        api->overlay_add(&DrawOverlay, nullptr);

    if (api && api->window_add)
        api->window_add("Performance", &DrawPanel, nullptr);
    if (api && api->window_set_size)
        api->window_set_size("Performance", 300.0f, 260.0f);

    RUI_LOG_INFO("[PerfMonitor] ready");
}

RUI_PLUGIN_IMGUI_SUPPORT()
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
