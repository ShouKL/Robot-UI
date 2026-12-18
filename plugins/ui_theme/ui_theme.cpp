// ============================================================================
// ui_theme.cpp — 界面风格插件
// ----------------------------------------------------------------------------
// 风格主权在插件：启用时接管 ImGui 样式，宿主只保留一份默认风格。
//
//   · 9 套「原版」主题逐字搬自原 Robot-UI/src/imgui_style.cpp
//   · 15 套新增主题参考常见开源配色（Dracula / Nord / One Dark / Solarized /
//     Gruvbox / Tokyo Night / Catppuccin / Monokai / Ayu / Material /
//     Everforest / Cyberpunk / High Contrast / Glass 玻璃感）
//
// 插件自包含：主题选择存 data/theme.yaml，Spectrum 配色头随插件分发。
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <imgui.h>

#include "vendor/imgui-style/spectrum/imgui_spectrum.h"
#include "rui_plugin.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace {

const RuiHostApi *g_Host = nullptr;

ImGuiStyle g_DefaultStyle;                 // 宿主初始样式（Walnut Default 主题用）
ImGuiStyle g_AppliedStyle;                 // 应用后的快照，用于自愈检测
bool       g_HasSnapshot = false;

// ---------------------------------------------------------------------------
// 路径：<插件目录>/data/theme.yaml
// ---------------------------------------------------------------------------

std::string ModuleDir()
{
    HMODULE mod = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)&ModuleDir, &mod) || !mod)
        return {};

    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(mod, buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH)
        return {};

    std::wstring ws(buf, n);
    const size_t slash = ws.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    ws.resize(slash);

    const int need = WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(),
                                         nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};

    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.c_str(), (int)ws.size(),
                        out.data(), need, nullptr, nullptr);
    return out;
}

std::string PluginRoot()
{
    std::string self = ModuleDir();
    if (self.empty())
        return {};

    const size_t slash = self.find_last_of("\\/");
    if (slash != std::string::npos)
    {
        const std::string leaf = self.substr(slash + 1);
        if (leaf == "Debug" || leaf == "Release" || leaf == "Dist")
            self = self.substr(0, slash);
    }
    return self;
}

std::string SettingsPath()
{
    const std::string root = PluginRoot();
    return root.empty() ? std::string() : root + "\\data\\theme.yaml";
}

void ApplyCurrent();
void SaveSettings();

// ============================================================================
// 原版主题（9 套，逐字搬运）
// ============================================================================

void ApplyWalnutDefault()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    s = g_DefaultStyle;
}

void ApplyCinder()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    mStyle.WindowMinSize = ImVec2(160, 20);
    mStyle.FramePadding = ImVec2(4, 2);
    mStyle.ItemSpacing = ImVec2(6, 2);
    mStyle.ItemInnerSpacing = ImVec2(6, 4);
    mStyle.Alpha = 0.95f;
    mStyle.WindowRounding = 4.0f;
    mStyle.FrameRounding = 2.0f;
    mStyle.IndentSpacing = 6.0f;
    mStyle.ItemInnerSpacing = ImVec2(2, 4);
    mStyle.ColumnsMinSpacing = 50.0f;
    mStyle.GrabMinSize = 14.0f;
    mStyle.GrabRounding = 16.0f;
    mStyle.ScrollbarSize = 12.0f;
    mStyle.ScrollbarRounding = 16.0f;
    mStyle.Colors[ImGuiCol_Text] = ImVec4(0.86f, 0.93f, 0.89f, 0.78f);
    mStyle.Colors[ImGuiCol_TextDisabled] = ImVec4(0.86f, 0.93f, 0.89f, 0.28f);
    mStyle.Colors[ImGuiCol_WindowBg] = ImVec4(0.13f, 0.14f, 0.17f, 1.00f);
    mStyle.Colors[ImGuiCol_Border] = ImVec4(0.31f, 0.31f, 1.00f, 0.00f);
    mStyle.Colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    mStyle.Colors[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    mStyle.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.78f);
    mStyle.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_TitleBg] = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    mStyle.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.20f, 0.22f, 0.27f, 0.75f);
    mStyle.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.20f, 0.22f, 0.27f, 0.47f);
    mStyle.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.09f, 0.15f, 0.16f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.78f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_CheckMark] = ImVec4(0.71f, 0.22f, 0.27f, 1.00f);
    mStyle.Colors[ImGuiCol_SliderGrab] = ImVec4(0.47f, 0.77f, 0.83f, 0.14f);
    mStyle.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_Button] = ImVec4(0.47f, 0.77f, 0.83f, 0.14f);
    mStyle.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.86f);
    mStyle.Colors[ImGuiCol_ButtonActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_Header] = ImVec4(0.92f, 0.18f, 0.29f, 0.76f);
    mStyle.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.86f);
    mStyle.Colors[ImGuiCol_HeaderActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_Separator] = ImVec4(0.14f, 0.16f, 0.19f, 1.00f);
    mStyle.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.78f);
    mStyle.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.47f, 0.77f, 0.83f, 0.04f);
    mStyle.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.92f, 0.18f, 0.29f, 0.78f);
    mStyle.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.86f, 0.93f, 0.89f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.86f, 0.93f, 0.89f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.92f, 0.18f, 0.29f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.92f, 0.18f, 0.29f, 0.43f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(0.20f, 0.22f, 0.27f, 0.9f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.20f, 0.22f, 0.27f, 0.73f);
}

void ApplySpectrum()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    mStyle.GrabRounding = 4.0f;
    ImVec4* colors = mStyle.Colors;
    colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY800); // text on hovered controls is gray900
    colors[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY500);
    colors[ImGuiCol_WindowBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100);
    colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY50); // not sure about this. Note: applies to tooltips too.
    colors[ImGuiCol_Border] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY300);
    colors[ImGuiCol_BorderShadow] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::Static::NONE); // We don't want shadows. Ever.
    colors[ImGuiCol_FrameBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY75); // this isnt right, spectrum does not do this, but it's a good fallback
    colors[ImGuiCol_FrameBgHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY50);
    colors[ImGuiCol_FrameBgActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY200);
    colors[ImGuiCol_TitleBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY300); // those titlebar values are totally made up, spectrum does not have this.
    colors[ImGuiCol_TitleBgActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY200);
    colors[ImGuiCol_TitleBgCollapsed] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_MenuBarBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100);
    colors[ImGuiCol_ScrollbarBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100); // same as regular background
    colors[ImGuiCol_ScrollbarGrab] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY600);
    colors[ImGuiCol_ScrollbarGrabActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_CheckMark] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE500);
    colors[ImGuiCol_SliderGrab] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_SliderGrabActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY800);
    colors[ImGuiCol_Button] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY75); // match default button to Spectrum's 'Action Button'.
    colors[ImGuiCol_ButtonHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY50);
    colors[ImGuiCol_ButtonActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY200);
    colors[ImGuiCol_Header] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE400);
    colors[ImGuiCol_HeaderHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE500);
    colors[ImGuiCol_HeaderActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE600);
    colors[ImGuiCol_Separator] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_SeparatorHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY600);
    colors[ImGuiCol_SeparatorActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_ResizeGrip] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_ResizeGripHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY600);
    colors[ImGuiCol_ResizeGripActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_PlotLines] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE400);
    colors[ImGuiCol_PlotLinesHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE600);
    colors[ImGuiCol_PlotHistogram] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE400);
    colors[ImGuiCol_PlotHistogramHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE600);
    colors[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4((ImGui::Spectrum::BLUE400 & 0x00FFFFFF) | 0x33000000);
    colors[ImGuiCol_DragDropTarget] = ImVec4(1.00f, 1.00f, 0.00f, 0.90f);
    colors[ImGuiCol_NavHighlight] = ImGui::ColorConvertU32ToFloat4((ImGui::Spectrum::GRAY900 & 0x00FFFFFF) | 0x0A000000);
    colors[ImGuiCol_NavWindowingHighlight] = ImVec4(1.00f, 1.00f, 1.00f, 0.70f);
    colors[ImGuiCol_NavWindowingDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
    colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.20f, 0.20f, 0.20f, 0.35f);
}

void ApplyEnemymouse()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    mStyle.Alpha = 1.0;
    /*      mStyle.WindowFillAlphaDefault = 0.83;*/   // done
    mStyle.ChildRounding = 3;
    mStyle.WindowRounding = 3;
    mStyle.GrabRounding = 1;
    mStyle.GrabMinSize = 20;
    mStyle.FrameRounding = 3;
    mStyle.Colors[ImGuiCol_Text] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextDisabled] = ImVec4(0.00f, 0.40f, 0.41f, 1.00f);
    mStyle.Colors[ImGuiCol_WindowBg] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    mStyle.Colors[ImGuiCol_Border] = ImVec4(0.00f, 1.00f, 1.00f, 0.65f);
    mStyle.Colors[ImGuiCol_BorderShadow] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    mStyle.Colors[ImGuiCol_FrameBg] = ImVec4(0.44f, 0.80f, 0.80f, 0.18f);
    mStyle.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.44f, 0.80f, 0.80f, 0.27f);
    mStyle.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.44f, 0.81f, 0.86f, 0.66f);
    mStyle.Colors[ImGuiCol_TitleBg] = ImVec4(0.14f, 0.18f, 0.21f, 0.73f);
    mStyle.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(0.00f, 0.00f, 0.00f, 0.54f);
    mStyle.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.00f, 1.00f, 1.00f, 0.27f);
    mStyle.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.20f);
    mStyle.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.22f, 0.29f, 0.30f, 0.71f);
    mStyle.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.00f, 1.00f, 1.00f, 0.44f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.00f, 1.00f, 1.00f, 0.74f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(0.16f, 0.24f, 0.22f, 0.60f);
    mStyle.Colors[ImGuiCol_CheckMark] = ImVec4(0.00f, 1.00f, 1.00f, 0.68f);
    mStyle.Colors[ImGuiCol_SliderGrab] = ImVec4(0.00f, 1.00f, 1.00f, 0.36f);
    mStyle.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.00f, 1.00f, 1.00f, 0.76f);
    mStyle.Colors[ImGuiCol_Button] = ImVec4(0.00f, 0.65f, 0.65f, 0.46f);
    mStyle.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.01f, 1.00f, 1.00f, 0.43f);
    mStyle.Colors[ImGuiCol_ButtonActive] = ImVec4(0.00f, 1.00f, 1.00f, 0.62f);
    mStyle.Colors[ImGuiCol_Header] = ImVec4(0.00f, 1.00f, 1.00f, 0.33f);
    mStyle.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.00f, 1.00f, 1.00f, 0.42f);
    mStyle.Colors[ImGuiCol_HeaderActive] = ImVec4(0.00f, 1.00f, 1.00f, 0.54f);
    mStyle.Colors[ImGuiCol_Separator] = ImVec4(0.00f, 0.50f, 0.50f, 0.33f);
    mStyle.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.00f, 0.50f, 0.50f, 0.47f);
    mStyle.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.00f, 0.70f, 0.70f, 1.00f);
    mStyle.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.00f, 1.00f, 1.00f, 0.54f);
    mStyle.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.00f, 1.00f, 1.00f, 0.74f);
    mStyle.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    /*  mStyle.Colors[ImGuiCol_CloseButton] = ImVec4(0.00f, 0.78f, 0.78f, 0.35f);
    mStyle.Colors[ImGuiCol_CloseButtonHovered] = ImVec4(0.00f, 0.78f, 0.78f, 0.47f);
    mStyle.Colors[ImGuiCol_CloseButtonActive] = ImVec4(0.00f, 0.78f, 0.78f, 1.00f);*/ // done
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.00f, 1.00f, 1.00f, 0.22f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.04f, 0.10f, 0.09f, 0.51f);
}

void ApplyLedSynthmaster()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    mStyle.WindowPadding = ImVec2(15, 15);
    mStyle.WindowRounding = 5.0f;
    mStyle.FramePadding = ImVec2(5, 5);
    mStyle.FrameRounding = 4.0f;
    mStyle.ItemSpacing = ImVec2(12, 8);
    mStyle.ItemInnerSpacing = ImVec2(8, 6);
    mStyle.IndentSpacing = 25.0f;
    mStyle.ScrollbarSize = 15.0f;
    mStyle.ScrollbarRounding = 9.0f;
    mStyle.GrabMinSize = 5.0f;
    mStyle.GrabRounding = 3.0f;
    mStyle.Colors[ImGuiCol_Text] = ImVec4(0.40f, 0.39f, 0.38f, 1.00f);
    mStyle.Colors[ImGuiCol_TextDisabled] = ImVec4(0.40f, 0.39f, 0.38f, 0.77f);
    mStyle.Colors[ImGuiCol_WindowBg] = ImVec4(0.92f, 0.91f, 0.88f, 0.70f);
    mStyle.Colors[ImGuiCol_ChildBg] = ImVec4(1.00f, 0.98f, 0.95f, 0.58f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(0.92f, 0.91f, 0.88f, 0.92f);
    mStyle.Colors[ImGuiCol_Border] = ImVec4(0.84f, 0.83f, 0.80f, 0.65f);
    mStyle.Colors[ImGuiCol_BorderShadow] = ImVec4(0.92f, 0.91f, 0.88f, 0.00f);
    mStyle.Colors[ImGuiCol_FrameBg] = ImVec4(1.00f, 0.98f, 0.95f, 1.00f);
    mStyle.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.99f, 1.00f, 0.40f, 0.78f);
    mStyle.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TitleBg] = ImVec4(1.00f, 0.98f, 0.95f, 1.00f);
    mStyle.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(1.00f, 0.98f, 0.95f, 0.75f);
    mStyle.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_MenuBarBg] = ImVec4(1.00f, 0.98f, 0.95f, 0.47f);
    mStyle.Colors[ImGuiCol_ScrollbarBg] = ImVec4(1.00f, 0.98f, 0.95f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.00f, 0.00f, 0.00f, 0.21f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.90f, 0.91f, 0.00f, 0.78f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(1.00f, 0.98f, 0.95f, 1.00f);
    mStyle.Colors[ImGuiCol_CheckMark] = ImVec4(0.25f, 1.00f, 0.00f, 0.80f);
    mStyle.Colors[ImGuiCol_SliderGrab] = ImVec4(0.00f, 0.00f, 0.00f, 0.14f);
    mStyle.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_Button] = ImVec4(0.00f, 0.00f, 0.00f, 0.14f);
    mStyle.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.99f, 1.00f, 0.22f, 0.86f);
    mStyle.Colors[ImGuiCol_ButtonActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_Header] = ImVec4(0.25f, 1.00f, 0.00f, 0.76f);
    mStyle.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.25f, 1.00f, 0.00f, 0.86f);
    mStyle.Colors[ImGuiCol_HeaderActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_Separator] = ImVec4(0.00f, 0.00f, 0.00f, 0.32f);
    mStyle.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.25f, 1.00f, 0.00f, 0.78f);
    mStyle.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_ResizeGrip] = ImVec4(0.00f, 0.00f, 0.00f, 0.04f);
    mStyle.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.25f, 1.00f, 0.00f, 0.78f);
    mStyle.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    /*mStyle.Colors[ImGuiCol_CloseButton] = ImVec4(0.40f, 0.39f, 0.38f, 0.16f);
    mStyle.Colors[ImGuiCol_CloseButtonHovered] = ImVec4(0.40f, 0.39f, 0.38f, 0.39f);
    mStyle.Colors[ImGuiCol_CloseButtonActive] = ImVec4(0.40f, 0.39f, 0.38f, 1.00f);*/ // done
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.40f, 0.39f, 0.38f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.40f, 0.39f, 0.38f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.25f, 1.00f, 0.00f, 0.43f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(1.00f, 0.98f, 0.95f, 0.73f);
}

void ApplyDougblinks()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    mStyle.Alpha = 1.0f;
    mStyle.FrameRounding = 3.0f;
    mStyle.Colors[ImGuiCol_Text] = ImVec4(0.00f, 0.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextDisabled] = ImVec4(0.60f, 0.60f, 0.60f, 1.00f);
    mStyle.Colors[ImGuiCol_WindowBg] = ImVec4(0.94f, 0.94f, 0.94f, 0.94f);
    mStyle.Colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.94f);
    mStyle.Colors[ImGuiCol_Border] = ImVec4(0.00f, 0.00f, 0.00f, 0.39f);
    mStyle.Colors[ImGuiCol_BorderShadow] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
    mStyle.Colors[ImGuiCol_FrameBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.94f);
    mStyle.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
    mStyle.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
    mStyle.Colors[ImGuiCol_TitleBg] = ImVec4(0.96f, 0.96f, 0.96f, 1.00f);
    mStyle.Colors[ImGuiCol_TitleBgCollapsed] = ImVec4(1.00f, 1.00f, 1.00f, 0.51f);
    mStyle.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.82f, 0.82f, 0.82f, 1.00f);
    mStyle.Colors[ImGuiCol_MenuBarBg] = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.98f, 0.98f, 0.98f, 0.53f);
    mStyle.Colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.69f, 0.69f, 0.69f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.59f, 0.59f, 0.59f, 1.00f);
    mStyle.Colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.49f, 0.49f, 0.49f, 1.00f);
    mStyle.Colors[ImGuiCol_PopupBg] = ImVec4(0.86f, 0.86f, 0.86f, 0.99f);
    mStyle.Colors[ImGuiCol_CheckMark] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_SliderGrab] = ImVec4(0.24f, 0.52f, 0.88f, 1.00f);
    mStyle.Colors[ImGuiCol_SliderGrabActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_Button] = ImVec4(0.26f, 0.59f, 0.98f, 0.40f);
    mStyle.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_ButtonActive] = ImVec4(0.06f, 0.53f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_Header] = ImVec4(0.26f, 0.59f, 0.98f, 0.31f);
    mStyle.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.80f);
    mStyle.Colors[ImGuiCol_HeaderActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_Separator] = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    mStyle.Colors[ImGuiCol_SeparatorHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.78f);
    mStyle.Colors[ImGuiCol_SeparatorActive] = ImVec4(0.26f, 0.59f, 0.98f, 1.00f);
    mStyle.Colors[ImGuiCol_ResizeGrip] = ImVec4(1.00f, 1.00f, 1.00f, 0.50f);
    mStyle.Colors[ImGuiCol_ResizeGripHovered] = ImVec4(0.26f, 0.59f, 0.98f, 0.67f);
    mStyle.Colors[ImGuiCol_ResizeGripActive] = ImVec4(0.26f, 0.59f, 0.98f, 0.95f);
    /* mStyle.Colors[ImGuiCol_CloseButton] = ImVec4(0.59f, 0.59f, 0.59f, 0.50f);
    mStyle.Colors[ImGuiCol_CloseButtonHovered] = ImVec4(0.98f, 0.39f, 0.36f, 1.00f);
    mStyle.Colors[ImGuiCol_CloseButtonActive] = ImVec4(0.98f, 0.39f, 0.36f, 1.00f);*/  // done
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.26f, 0.59f, 0.98f, 0.35f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.20f, 0.20f, 0.20f, 0.35f);
}

void ApplyClassic()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    ImGui::StyleColorsClassic();
}

void ApplyDark()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    ImGui::StyleColorsDark();
}

void ApplyLight()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;   // 原实现逐字搬过来
    ImGui::StyleColorsLight();
}


// ============================================================================
// 新增主题（参考常见开源配色）
// ----------------------------------------------------------------------------
// 统一走 ApplyPalette：一次给出背景 / 面板 / 输入框 / 文字 / 强调色即可，
// 避免每套主题重复写 20 多条颜色赋值。
// ============================================================================

struct Palette
{
    ImVec4 bg;        // 窗口背景
    ImVec4 child;     // 子窗口
    ImVec4 popup;     // 弹窗
    ImVec4 border;    // 边框
    ImVec4 frame;     // 输入框
    ImVec4 text;      // 正文
    ImVec4 textDim;   // 次要文字
    ImVec4 accent;    // 强调（选中、滑块、勾选）
    ImVec4 accentHot; // 强调悬停
    float  rounding;  // 圆角
};

void ApplyPalette(const Palette &p, bool lightBase = false)
{
    if (lightBase) ImGui::StyleColorsLight();
    else           ImGui::StyleColorsDark();

    ImGuiStyle &s = ImGui::GetStyle();
    ImVec4 *c = s.Colors;

    s.WindowRounding    = p.rounding;
    s.ChildRounding     = p.rounding;
    s.PopupRounding     = p.rounding;
    s.FrameRounding     = p.rounding > 6.0f ? 6.0f : p.rounding;
    s.GrabRounding      = p.rounding > 6.0f ? 6.0f : p.rounding;
    s.TabRounding       = p.rounding;
    s.ScrollbarRounding = p.rounding;
    s.WindowBorderSize  = 1.0f;
    s.FrameBorderSize   = 0.0f;
    s.WindowPadding     = ImVec2(10.0f, 10.0f);
    s.FramePadding      = ImVec2(8.0f, 5.0f);
    s.ItemSpacing       = ImVec2(8.0f, 6.0f);

    c[ImGuiCol_WindowBg]            = p.bg;
    c[ImGuiCol_ChildBg]             = p.child;
    c[ImGuiCol_PopupBg]             = p.popup;
    c[ImGuiCol_Border]              = p.border;
    c[ImGuiCol_BorderShadow]        = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg]             = p.frame;
    c[ImGuiCol_FrameBgHovered]      = p.accentHot;
    c[ImGuiCol_FrameBgActive]       = p.accent;
    c[ImGuiCol_TitleBg]             = p.child;
    c[ImGuiCol_TitleBgActive]       = p.child;
    c[ImGuiCol_TitleBgCollapsed]    = p.child;
    c[ImGuiCol_MenuBarBg]           = p.child;
    c[ImGuiCol_ScrollbarBg]         = p.child;
    c[ImGuiCol_ScrollbarGrab]       = p.border;
    c[ImGuiCol_ScrollbarGrabHovered]= p.accentHot;
    c[ImGuiCol_ScrollbarGrabActive] = p.accent;
    c[ImGuiCol_CheckMark]           = p.accent;
    c[ImGuiCol_SliderGrab]          = p.accent;
    c[ImGuiCol_SliderGrabActive]    = p.accentHot;
    c[ImGuiCol_Button]              = p.frame;
    c[ImGuiCol_ButtonHovered]       = p.accentHot;
    c[ImGuiCol_ButtonActive]        = p.accent;
    c[ImGuiCol_Header]              = p.frame;
    c[ImGuiCol_HeaderHovered]       = p.accentHot;
    c[ImGuiCol_HeaderActive]        = p.accent;
    c[ImGuiCol_Separator]           = p.border;
    c[ImGuiCol_SeparatorHovered]    = p.accentHot;
    c[ImGuiCol_SeparatorActive]     = p.accent;
    c[ImGuiCol_ResizeGrip]          = p.frame;
    c[ImGuiCol_ResizeGripHovered]   = p.accentHot;
    c[ImGuiCol_ResizeGripActive]    = p.accent;
    c[ImGuiCol_Tab]                 = p.child;
    c[ImGuiCol_TabHovered]          = p.accentHot;
    c[ImGuiCol_TabActive]           = p.frame;
    c[ImGuiCol_TabUnfocused]        = p.child;
    c[ImGuiCol_TabUnfocusedActive]  = p.bg;
    c[ImGuiCol_PlotLines]           = p.accent;
    c[ImGuiCol_PlotLinesHovered]    = p.accentHot;
    c[ImGuiCol_PlotHistogram]       = p.accent;
    c[ImGuiCol_PlotHistogramHovered]= p.accentHot;
    c[ImGuiCol_TextSelectedBg]      = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.35f);
    c[ImGuiCol_Text]                = p.text;
    c[ImGuiCol_TextDisabled]        = p.textDim;
    c[ImGuiCol_NavHighlight]        = p.accent;
}

ImVec4 Rgb(int r, int g, int b, float a = 1.0f)
{
    return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

// ---- 玻璃感（半透明 + 浅色描边 + 大圆角） ----
void ApplyGlass()
{
    Palette p;
    p.bg        = ImVec4(0.09f, 0.10f, 0.13f, 0.55f);
    p.child     = ImVec4(0.13f, 0.15f, 0.19f, 0.35f);
    p.popup     = ImVec4(0.13f, 0.15f, 0.19f, 0.85f);
    p.border    = ImVec4(1.00f, 1.00f, 1.00f, 0.22f);
    p.frame     = ImVec4(1.00f, 1.00f, 1.00f, 0.09f);
    p.text      = ImVec4(0.95f, 0.97f, 1.00f, 1.00f);
    p.textDim   = ImVec4(0.72f, 0.76f, 0.82f, 1.00f);
    p.accent    = ImVec4(0.45f, 0.72f, 1.00f, 0.95f);
    p.accentHot = ImVec4(0.58f, 0.80f, 1.00f, 0.75f);
    p.rounding  = 12.0f;
    ApplyPalette(p);

    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize  = 1.0f;   // 细描边，玻璃质感
    s.Colors[ImGuiCol_TitleBg]       = ImVec4(1, 1, 1, 0.06f);
    s.Colors[ImGuiCol_TitleBgActive] = ImVec4(1, 1, 1, 0.10f);
    s.Colors[ImGuiCol_TabActive]     = ImVec4(1, 1, 1, 0.12f);
}

void ApplyDracula()
{
    Palette p;
    p.bg        = Rgb(40, 42, 54);
    p.child     = Rgb(33, 34, 44);
    p.popup     = Rgb(52, 55, 70);
    p.border    = Rgb(68, 71, 90);
    p.frame     = Rgb(68, 71, 90);
    p.text      = Rgb(248, 248, 242);
    p.textDim   = Rgb(98, 114, 164);
    p.accent    = Rgb(189, 147, 249);
    p.accentHot = Rgb(255, 121, 198);
    p.rounding  = 6.0f;
    ApplyPalette(p);
}

void ApplyNord()
{
    Palette p;
    p.bg        = Rgb(46, 52, 64);
    p.child     = Rgb(59, 66, 82);
    p.popup     = Rgb(67, 76, 94);
    p.border    = Rgb(76, 86, 106);
    p.frame     = Rgb(67, 76, 94);
    p.text      = Rgb(236, 239, 244);
    p.textDim   = Rgb(143, 161, 179);
    p.accent    = Rgb(136, 192, 208);
    p.accentHot = Rgb(129, 161, 193);
    p.rounding  = 5.0f;
    ApplyPalette(p);
}

void ApplyOneDark()
{
    Palette p;
    p.bg        = Rgb(40, 44, 52);
    p.child     = Rgb(33, 37, 43);
    p.popup     = Rgb(46, 51, 60);
    p.border    = Rgb(62, 68, 81);
    p.frame     = Rgb(62, 68, 81);
    p.text      = Rgb(171, 178, 191);
    p.textDim   = Rgb(92, 99, 112);
    p.accent    = Rgb(97, 175, 239);
    p.accentHot = Rgb(198, 120, 221);
    p.rounding  = 6.0f;
    ApplyPalette(p);
}

void ApplySolarizedDark()
{
    Palette p;
    p.bg        = Rgb(0, 43, 54);
    p.child     = Rgb(7, 54, 66);
    p.popup     = Rgb(7, 54, 66);
    p.border    = Rgb(88, 110, 117);
    p.frame     = Rgb(7, 54, 66);
    p.text      = Rgb(147, 161, 161);
    p.textDim   = Rgb(88, 110, 117);
    p.accent    = Rgb(38, 139, 210);
    p.accentHot = Rgb(42, 161, 152);
    p.rounding  = 4.0f;
    ApplyPalette(p);
}

void ApplySolarizedLight()
{
    Palette p;
    p.bg        = Rgb(253, 246, 227);
    p.child     = Rgb(238, 232, 213);
    p.popup     = Rgb(238, 232, 213);
    p.border    = Rgb(147, 161, 161);
    p.frame     = Rgb(238, 232, 213);
    p.text      = Rgb(101, 123, 131);
    p.textDim   = Rgb(147, 161, 161);
    p.accent    = Rgb(38, 139, 210);
    p.accentHot = Rgb(42, 161, 152);
    p.rounding  = 4.0f;
    ApplyPalette(p, true);
}

void ApplyGruvboxDark()
{
    Palette p;
    p.bg        = Rgb(40, 40, 40);
    p.child     = Rgb(50, 48, 47);
    p.popup     = Rgb(60, 56, 54);
    p.border    = Rgb(80, 73, 69);
    p.frame     = Rgb(60, 56, 54);
    p.text      = Rgb(235, 219, 178);
    p.textDim   = Rgb(146, 131, 116);
    p.accent    = Rgb(250, 189, 47);
    p.accentHot = Rgb(254, 128, 25);
    p.rounding  = 3.0f;
    ApplyPalette(p);
}

void ApplyTokyoNight()
{
    Palette p;
    p.bg        = Rgb(26, 27, 38);
    p.child     = Rgb(22, 22, 30);
    p.popup     = Rgb(41, 46, 66);
    p.border    = Rgb(59, 66, 97);
    p.frame     = Rgb(41, 46, 66);
    p.text      = Rgb(192, 202, 245);
    p.textDim   = Rgb(86, 95, 137);
    p.accent    = Rgb(122, 162, 247);
    p.accentHot = Rgb(187, 154, 247);
    p.rounding  = 6.0f;
    ApplyPalette(p);
}

void ApplyCatppuccinMocha()
{
    Palette p;
    p.bg        = Rgb(30, 30, 46);
    p.child     = Rgb(24, 24, 37);
    p.popup     = Rgb(49, 50, 68);
    p.border    = Rgb(69, 71, 90);
    p.frame     = Rgb(49, 50, 68);
    p.text      = Rgb(205, 214, 244);
    p.textDim   = Rgb(127, 132, 156);
    p.accent    = Rgb(203, 166, 247);
    p.accentHot = Rgb(245, 194, 231);
    p.rounding  = 8.0f;
    ApplyPalette(p);
}

void ApplyMonokai()
{
    Palette p;
    p.bg        = Rgb(39, 40, 34);
    p.child     = Rgb(30, 31, 28);
    p.popup     = Rgb(49, 50, 44);
    p.border    = Rgb(73, 72, 62);
    p.frame     = Rgb(49, 50, 44);
    p.text      = Rgb(248, 248, 242);
    p.textDim   = Rgb(117, 113, 94);
    p.accent    = Rgb(166, 226, 46);
    p.accentHot = Rgb(249, 38, 114);
    p.rounding  = 4.0f;
    ApplyPalette(p);
}

void ApplyAyuDark()
{
    Palette p;
    p.bg        = Rgb(11, 14, 20);
    p.child     = Rgb(15, 20, 28);
    p.popup     = Rgb(28, 36, 51);
    p.border    = Rgb(37, 47, 66);
    p.frame     = Rgb(28, 36, 51);
    p.text      = Rgb(191, 189, 182);
    p.textDim   = Rgb(86, 93, 102);
    p.accent    = Rgb(230, 180, 80);
    p.accentHot = Rgb(255, 143, 64);
    p.rounding  = 4.0f;
    ApplyPalette(p);
}

void ApplyMaterialOcean()
{
    Palette p;
    p.bg        = Rgb(15, 17, 26);
    p.child     = Rgb(11, 14, 20);
    p.popup     = Rgb(31, 34, 51);
    p.border    = Rgb(42, 46, 68);
    p.frame     = Rgb(31, 34, 51);
    p.text      = Rgb(166, 172, 205);
    p.textDim   = Rgb(79, 85, 116);
    p.accent    = Rgb(130, 170, 255);
    p.accentHot = Rgb(199, 146, 234);
    p.rounding  = 5.0f;
    ApplyPalette(p);
}

void ApplyEverforest()
{
    Palette p;
    p.bg        = Rgb(43, 51, 57);
    p.child     = Rgb(50, 60, 65);
    p.popup     = Rgb(58, 70, 76);
    p.border    = Rgb(71, 82, 88);
    p.frame     = Rgb(58, 70, 76);
    p.text      = Rgb(211, 198, 170);
    p.textDim   = Rgb(133, 146, 137);
    p.accent    = Rgb(167, 192, 128);
    p.accentHot = Rgb(219, 188, 127);
    p.rounding  = 6.0f;
    ApplyPalette(p);
}

void ApplyCyberpunk()
{
    Palette p;
    p.bg        = Rgb(13, 2, 33);
    p.child     = Rgb(23, 11, 46);
    p.popup     = Rgb(38, 20, 71);
    p.border    = Rgb(56, 30, 114);
    p.frame     = Rgb(38, 20, 71);
    p.text      = Rgb(248, 248, 242);
    p.textDim   = Rgb(122, 90, 176);
    p.accent    = Rgb(255, 46, 151);
    p.accentHot = Rgb(0, 240, 255);
    p.rounding  = 2.0f;
    ApplyPalette(p);
}

void ApplyHighContrast()
{
    Palette p;
    p.bg        = Rgb(0, 0, 0);
    p.child     = Rgb(0, 0, 0);
    p.popup     = Rgb(16, 16, 16);
    p.border    = Rgb(255, 255, 255);
    p.frame     = Rgb(26, 26, 26);
    p.text      = Rgb(255, 255, 255);
    p.textDim   = Rgb(200, 200, 200);
    p.accent    = Rgb(0, 255, 0);
    p.accentHot = Rgb(255, 255, 0);
    p.rounding  = 0.0f;
    ApplyPalette(p);

    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowBorderSize = 2.0f;
    s.FrameBorderSize  = 1.0f;
}

// ============================================================================// 主题表
// ============================================================================

struct Theme
{
    const char *id;
    const char *name;
    const char *kind;      // Original / Open Source / Special
    const char *note;
    void      (*apply)();
};

const Theme kThemes[] = {
    // 原版：逐字移植自宿主旧样式系统
    { "walnut_default", "Walnut Default", "原版", "宿主初始样式",             &ApplyWalnutDefault },
    { "cinder",         "Cinder",         "原版", "暗蓝灰 + 珊瑚红",         &ApplyCinder },
    { "spectrum",       "Adobe Spectrum", "原版", "Adobe 设计系统",          &ApplySpectrum },
    { "enemymouse",     "Enemy Mouse",    "原版", "紫调深色",                &ApplyEnemymouse },
    { "ledsynthmaster", "Led Synthmaster","原版", "LED 控制台",              &ApplyLedSynthmaster },
    { "dougblinks",     "Dougblinks",     "原版", "高对比深色",              &ApplyDougblinks },
    { "classic",        "Classic",        "原版", "ImGui 经典",              &ApplyClassic },
    { "dark",           "Dark",           "原版", "ImGui 深色",              &ApplyDark },
    { "light",          "Light",          "原版", "ImGui 浅色",              &ApplyLight },

    // 开源配色
    { "dracula",        "Dracula",        "开源", "紫粉，官方色板",          &ApplyDracula },
    { "nord",           "Nord",           "开源", "北欧冷蓝灰",              &ApplyNord },
    { "one_dark",       "One Dark Pro",   "开源", "Atom 经典深色",           &ApplyOneDark },
    { "tokyo_night",    "Tokyo Night",    "开源", "深蓝夜色",                &ApplyTokyoNight },
    { "catppuccin",     "Catppuccin",     "开源", "柔和紫，低对比",          &ApplyCatppuccinMocha },
    { "gruvbox",        "Gruvbox",        "开源", "复古暖色",                &ApplyGruvboxDark },
    { "everforest",     "Everforest",     "开源", "森林绿，护眼",            &ApplyEverforest },
    { "ayu",            "Ayu Dark",       "开源", "深底 + 暖橙",             &ApplyAyuDark },
    { "material",       "Material Ocean", "开源", "深海蓝",                  &ApplyMaterialOcean },
    { "monokai",        "Monokai",        "开源", "高饱和绿",                &ApplyMonokai },
    { "solarized_dark", "Solarized Dark", "开源", "Solarized 深色",          &ApplySolarizedDark },
    { "solarized_light","Solarized Light","开源", "Solarized 浅色",          &ApplySolarizedLight },

    // 特殊效果
    { "glass",          "Glass",          "特殊", "半透明 + 描边 + 大圆角",  &ApplyGlass },
    { "cyberpunk",      "Cyberpunk",      "特殊", "霓虹紫 + 品红",           &ApplyCyberpunk },
    { "high_contrast",  "High Contrast",  "特殊", "纯黑 + 荧光绿",           &ApplyHighContrast },
};

constexpr int kThemeCount = (int)(sizeof(kThemes) / sizeof(kThemes[0]));

// ---------------------------------------------------------------------------
// 可调参数：主题只决定配色，字号/间距/圆角由这里的值覆盖
// ---------------------------------------------------------------------------

struct Settings
{
    int   theme    = 0;
    bool  invert   = false;
    float alpha    = 1.00f;   // 透明度
    float scale    = 1.00f;   // 字号整体缩放
    float spacing  = 8.0f;    // 控件间距
    float framePad = 8.0f;    // 输入框内边距
    float winPad   = 10.0f;   // 窗口内边距
    float rounding = 6.0f;    // 圆角
    bool  overrideGeom = true; // 关掉则沿用主题自带几何
    std::string fontPath;     // 字体文件（空 = 系统默认）
    float fontPx = 18.0f;     // 字号（像素）
};

struct FontEntry
{
    std::string path;
    std::string name;
};

std::vector<FontEntry> g_Fonts;
int  g_FontIndex = -1;        // -1 = 系统默认
char g_FontFilter[64] = {};

Settings g_Set;
std::string g_Filter;
char        g_Status[160] = {};

void SetStatus(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_Status, sizeof(g_Status), fmt, args);
    va_end(args);
}

bool ThemeMatches(const Theme &t, const char *kind)
{
    if (kind && strcmp(kind, t.kind) != 0)
        return false;

    if (g_Filter.empty())
        return true;

    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };

    const std::string hay = lower(std::string(t.name) + " " + t.kind + " " + t.note + " " + t.id);
    return hay.find(lower(g_Filter)) != std::string::npos;
}

// ---------------------------------------------------------------------------
// 字体：枚举系统字体 + 请求宿主重建图集
// ---------------------------------------------------------------------------

static const char *kFontNames[][2] = {
    { "msyh",    "微软雅黑" },
    { "msyhbd",  "微软雅黑 Bold" },
    { "simhei",  "黑体" },
    { "simsun",  "宋体" },
    { "simkai",  "楷体" },
    { "consola", "Consolas" },
    { "segoeui", "Segoe UI" },
    { "seguiemj","Segoe UI Emoji" },
    { "arial",   "Arial" },
    { "calibri", "Calibri" },
    { "cour",    "Courier New" },
    { "tahoma",  "Tahoma" },
    { "verdana", "Verdana" },
    { "times",   "Times New Roman" },
};

std::string FriendlyFontName(const std::string &stem)
{
    for (const auto &kv : kFontNames)
        if (stem == kv[0])
            return kv[1];
    return stem;
}

void ScanFontDir(const std::string &dir, std::vector<FontEntry> &out)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec))
        return;

    for (const auto &entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
            break;
        if (!entry.is_regular_file(ec))
            continue;

        std::string ext = entry.path().extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (ext != ".ttf" && ext != ".ttc" && ext != ".otf")
            continue;

        FontEntry fe;
        fe.path = entry.path().string();
        fe.name = FriendlyFontName(entry.path().stem().string());
        out.push_back(std::move(fe));
    }
}

void ScanFonts()
{
    if (!g_Fonts.empty())
        return;

    char winDir[MAX_PATH] = {};
    if (GetWindowsDirectoryA(winDir, MAX_PATH))
        ScanFontDir(std::string(winDir) + "\\Fonts", g_Fonts);

    if (const char *local = std::getenv("LOCALAPPDATA"))
        ScanFontDir(std::string(local) + "\\Microsoft\\Windows\\Fonts", g_Fonts);

    std::sort(g_Fonts.begin(), g_Fonts.end(),
              [](const FontEntry &a, const FontEntry &b) { return a.name < b.name; });

    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };

    for (int i = 0; i < (int)g_Fonts.size(); ++i)
        if (lower(g_Fonts[(size_t)i].path) == lower(g_Set.fontPath))
            g_FontIndex = i;
}

void RequestFontApply()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->font_reload)
        return;

    // 有明确索引就用索引；否则沿用已保存的路径（可能是本次未枚举到的字体）
    if (g_FontIndex >= 0 && g_FontIndex < (int)g_Fonts.size())
        g_Set.fontPath = g_Fonts[(size_t)g_FontIndex].path;

    api->font_reload(g_Set.fontPath.c_str(), g_Set.fontPx);
}

// ---------------------------------------------------------------------------
// 应用：复位 → 主题 → 自定义几何 → 反色 → 透明度
// ---------------------------------------------------------------------------

// 相对亮度（WCAG）
float Luma(const ImVec4 &c)
{
    auto f = [](float v) {
        return (v <= 0.03928f) ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * f(c.x) + 0.7152f * f(c.y) + 0.0722f * f(c.z);
}

float Contrast(const ImVec4 &a, const ImVec4 &b)
{
    const float la = Luma(a), lb = Luma(b);
    const float hi = std::max(la, lb), lo = std::min(la, lb);
    return (hi + 0.05f) / (lo + 0.05f);
}

// 可读性守卫：文字与背景对比度不足时，把背景朝远离文字亮度的方向推
void EnsureReadable(ImVec4 &bg, const ImVec4 &fg, float minContrast)
{
    if (Contrast(fg, bg) >= minContrast)
        return;

    const bool darken = (Luma(fg) > 0.4f);   // 文字偏亮 → 背景压暗；反之提亮
    for (int i = 0; i < 24 && Contrast(fg, bg) < minContrast; ++i)
    {
        const float k = darken ? 0.90f : 1.12f;
        bg.x = darken ? bg.x * k : bg.x + (1.0f - bg.x) * 0.08f;
        bg.y = darken ? bg.y * k : bg.y + (1.0f - bg.y) * 0.08f;
        bg.z = darken ? bg.z * k : bg.z + (1.0f - bg.z) * 0.08f;
    }
}

void ApplyCurrent()
{
    ImGuiStyle &s = ImGui::GetStyle();
    s = g_DefaultStyle;

    if (g_Set.theme >= 0 && g_Set.theme < kThemeCount && kThemes[g_Set.theme].apply)
        kThemes[g_Set.theme].apply();

    // 字号缩放（字体图集由宿主持有，这里只做整体缩放）
    ImGui::GetIO().FontGlobalScale = g_Set.scale;

    if (g_Set.overrideGeom)
    {
        s.ItemSpacing     = ImVec2(g_Set.spacing, g_Set.spacing * 0.75f);
        s.FramePadding    = ImVec2(g_Set.framePad, g_Set.framePad * 0.6f);
        s.WindowPadding   = ImVec2(g_Set.winPad, g_Set.winPad);

        const float r = g_Set.rounding;
        s.WindowRounding    = r;
        s.ChildRounding     = r;
        s.PopupRounding     = r;
        s.TabRounding       = r;
        s.ScrollbarRounding = r;
        s.FrameRounding     = r > 6.0f ? 6.0f : r;
        s.GrabRounding      = r > 6.0f ? 6.0f : r;
    }

    if (g_Set.invert)
    {
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
        {
            ImVec4 &col = s.Colors[i];
            float H = 0.0f, S = 0.0f, V = 0.0f;
            ImGui::ColorConvertRGBtoHSV(col.x, col.y, col.z, H, S, V);
            if (S < 0.1f)
                V = 1.0f - V;
            ImGui::ColorConvertHSVtoRGB(H, S, V, col.x, col.y, col.z);

            if (col.w < 1.0f)
                col.w *= g_Set.alpha;
        }
    }
    else
    {
        for (int i = 0; i < ImGuiCol_COUNT; ++i)
        {
            ImVec4 &col = s.Colors[i];
            if (col.w < 1.0f)
            {
                col.x *= g_Set.alpha;
                col.y *= g_Set.alpha;
                col.z *= g_Set.alpha;
                col.w *= g_Set.alpha;
            }
        }
    }

    // 可读性守卫：保证文字在任何主题的背景上都读得清
    {
        const ImVec4 fg = s.Colors[ImGuiCol_Text];
        const ImGuiCol bgs[] = {
            ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg,
            ImGuiCol_FrameBg,  ImGuiCol_Button,  ImGuiCol_Header,
            ImGuiCol_Tab,      ImGuiCol_TabActive, ImGuiCol_TabHovered,
            ImGuiCol_TabUnfocusedActive, ImGuiCol_MenuBarBg, ImGuiCol_TitleBgActive,
        };
        for (ImGuiCol idx : bgs)
            EnsureReadable(s.Colors[idx], fg, 2.6f);
    }

    g_AppliedStyle = s;
    g_HasSnapshot  = true;
}

bool StyleChangedExternally()
{
    if (!g_HasSnapshot)
        return true;

    const ImGuiStyle &s = ImGui::GetStyle();
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
    {
        const ImVec4 &a = s.Colors[i];
        const ImVec4 &b = g_AppliedStyle.Colors[i];
        if (std::fabs(a.x - b.x) > 0.004f || std::fabs(a.y - b.y) > 0.004f ||
            std::fabs(a.z - b.z) > 0.004f || std::fabs(a.w - b.w) > 0.004f)
            return true;
    }

    return std::fabs(s.ItemSpacing.x - g_AppliedStyle.ItemSpacing.x) > 0.5f ||
           std::fabs(s.FrameRounding - g_AppliedStyle.FrameRounding) > 0.5f;
}

void OnTick(void * /*user*/, float /*dt*/)
{
    if (StyleChangedExternally())
        ApplyCurrent();
}

// ---------------------------------------------------------------------------
// 持久化
// ---------------------------------------------------------------------------

void SaveSettings()
{
    const std::string path = SettingsPath();
    if (path.empty())
        return;

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);

    FILE *f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f)
    {
        SetStatus("保存失败");
        return;
    }

    fprintf(f, "# ui_theme — written by the UI Theme plugin\n");
    fprintf(f, "theme: %s\n", kThemes[g_Set.theme].id);
    fprintf(f, "invert: %d\n", g_Set.invert ? 1 : 0);
    fprintf(f, "alpha: %.3f\n", g_Set.alpha);
    fprintf(f, "scale: %.3f\n", g_Set.scale);
    fprintf(f, "spacing: %.1f\n", g_Set.spacing);
    fprintf(f, "frame_pad: %.1f\n", g_Set.framePad);
    fprintf(f, "win_pad: %.1f\n", g_Set.winPad);
    fprintf(f, "rounding: %.1f\n", g_Set.rounding);
    fprintf(f, "override_geom: %d\n", g_Set.overrideGeom ? 1 : 0);
    if (!g_Set.fontPath.empty())
        fprintf(f, "font: %s\n", g_Set.fontPath.c_str());
    fprintf(f, "font_px: %.1f\n", g_Set.fontPx);
    fclose(f);
}

void LoadSettings()
{
    const std::string path = SettingsPath();
    if (path.empty())
        return;

    FILE *f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f)
        return;

    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        std::string s = line;
        const size_t hash = s.find('#');
        if (hash != std::string::npos)
            s.resize(hash);
        const size_t colon = s.find(':');
        if (colon == std::string::npos)
            continue;

        std::string key = s.substr(0, colon);
        std::string val = s.substr(colon + 1);
        key.erase(0, key.find_first_not_of(" \t\r\n"));
        key.erase(key.find_last_not_of(" \t\r\n") + 1);
        val.erase(0, val.find_first_not_of(" \t\r\n"));
        val.erase(val.find_last_not_of(" \t\r\n") + 1);

        if (key == "theme")
        {
            for (int i = 0; i < kThemeCount; ++i)
                if (val == kThemes[i].id)
                    g_Set.theme = i;
        }
        else if (key == "invert")       g_Set.invert   = (atoi(val.c_str()) != 0);
        else if (key == "alpha")        g_Set.alpha    = std::clamp((float)atof(val.c_str()), 0.1f, 1.0f);
        else if (key == "scale")        g_Set.scale    = std::clamp((float)atof(val.c_str()), 0.7f, 1.8f);
        else if (key == "spacing")      g_Set.spacing  = std::clamp((float)atof(val.c_str()), 2.0f, 24.0f);
        else if (key == "frame_pad")    g_Set.framePad = std::clamp((float)atof(val.c_str()), 2.0f, 20.0f);
        else if (key == "win_pad")      g_Set.winPad   = std::clamp((float)atof(val.c_str()), 2.0f, 28.0f);
        else if (key == "rounding")     g_Set.rounding = std::clamp((float)atof(val.c_str()), 0.0f, 20.0f);
        else if (key == "override_geom") g_Set.overrideGeom = (atoi(val.c_str()) != 0);
        else if (key == "font")         g_Set.fontPath = val;
        else if (key == "font_px")      g_Set.fontPx   = std::clamp((float)atof(val.c_str()), 10.0f, 32.0f);
    }
    fclose(f);
}

// ---------------------------------------------------------------------------
// 面板（两栏：左列表 / 右属性）
// ---------------------------------------------------------------------------

ImVec4 g_Swatch[kThemeCount][4];
bool   g_SwatchReady = false;

void EnsureSwatches()
{
    if (g_SwatchReady)
        return;

    const ImGuiStyle backup = ImGui::GetStyle();
    for (int i = 0; i < kThemeCount; ++i)
    {
        kThemes[i].apply();
        ImGuiStyle &now = ImGui::GetStyle();
        g_Swatch[i][0] = now.Colors[ImGuiCol_WindowBg];
        g_Swatch[i][1] = now.Colors[ImGuiCol_FrameBg];
        g_Swatch[i][2] = now.Colors[ImGuiCol_Button];
        g_Swatch[i][3] = now.Colors[ImGuiCol_CheckMark];
    }
    ImGui::GetStyle() = backup;
    g_SwatchReady = true;
}

void SectionHeader(const char *title)
{
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.72f, 1.0f, 1.0f));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::Separator();
    ImGui::Spacing();
}

// 两列表格：左标签 右控件，避免标签被截断
void PropRow(const char *label, const char *id, float *value, float lo, float hi,
             const char *fmt, bool *changed)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);

    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::SliderFloat(id, value, lo, hi, fmt))
        *changed = true;
}

void DrawThemeRow(int index, int filterKind)
{
    const Theme &t = kThemes[index];

    // filterKind: 0=全部 1=原版 2=开源 3=特殊
    static const char *kKinds[] = { "原版", "开源", "特殊" };
    if (filterKind > 0 && strcmp(t.kind, kKinds[filterKind - 1]) != 0)
        return;

    if (!g_Filter.empty())
    {
        auto lower = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            return s;
        };
        const std::string hay = lower(std::string(t.name) + " " + t.kind + " " + t.note + " " + t.id);
        if (hay.find(lower(g_Filter)) == std::string::npos)
            return;
    }

    const bool selected = (g_Set.theme == index);
    const float rowH = ImGui::GetTextLineHeightWithSpacing() * 2.1f;

    ImGui::PushID(index);

    const ImVec2 rowPos = ImGui::GetCursorScreenPos();
    if (ImGui::Selectable("##row", selected, 0, ImVec2(0.0f, rowH)))
    {
        g_Set.theme = index;
        ApplyCurrent();
        SaveSettings();
        SetStatus("已应用 %s", t.name);
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();

    // 竖排色条
    for (int k = 0; k < 4; ++k)
        dl->AddRectFilled(ImVec2(rowPos.x + 8.0f + k * 8.0f, rowPos.y + 6.0f),
                          ImVec2(rowPos.x + 14.0f + k * 8.0f, rowPos.y + rowH - 6.0f),
                          ImGui::ColorConvertFloat4ToU32(g_Swatch[index][k]), 2.0f);

    dl->AddText(ImVec2(rowPos.x + 48.0f, rowPos.y + 4.0f),
                selected ? IM_COL32(255, 255, 255, 255) : IM_COL32(205, 208, 214, 255),
                t.name);

    char sub[192];
    snprintf(sub, sizeof(sub), "%s · %s", t.kind, t.note);
    dl->AddText(ImVec2(rowPos.x + 48.0f, rowPos.y + 20.0f), IM_COL32(128, 132, 140, 255), sub);

    ImGui::PopID();
}

void DrawThemeWindow(void * /*user*/, int * /*open*/)
{
    EnsureSwatches();

    const float footerH = ImGui::GetFrameHeightWithSpacing() + 6.0f;
    const float sideW   = 290.0f;

    // ===================== 左：主题列表 =====================
    if (ImGui::BeginChild("##side", ImVec2(sideW, -footerH), true))
    {
        ImGui::SetNextItemWidth(-1.0f);
        char filter[128];
        strncpy_s(filter, g_Filter.c_str(), sizeof(filter) - 1);
        if (ImGui::InputTextWithHint("##filter", "搜索主题", filter, sizeof(filter)))
            g_Filter = filter;

        ImGui::Spacing();

        static int s_Kind = 0;
        static const char *kTabs[] = { "全部", "原版", "开源", "特殊" };
        for (int i = 0; i < 4; ++i)
        {
            if (i) ImGui::SameLine();
            const bool on = (s_Kind == i);
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
            if (ImGui::Button(kTabs[i]))
                s_Kind = i;
            if (on) ImGui::PopStyleColor();
        }

        ImGui::Spacing();

        if (ImGui::BeginChild("##list", ImVec2(0, 0), false))
            for (int i = 0; i < kThemeCount; ++i)
                DrawThemeRow(i, s_Kind);
        ImGui::EndChild();
    }
    ImGui::EndChild();

    ImGui::SameLine();

    // ===================== 右：属性 =====================
    if (ImGui::BeginChild("##detail", ImVec2(0, -footerH), true))
    {
        const Theme &t = kThemes[g_Set.theme];
        bool changed = false;

        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        ImGui::TextUnformatted(t.name);
        ImGui::PopStyleColor();
        ImGui::TextDisabled("%s · %s", t.kind, t.note);

        // 大色板
        for (int k = 0; k < 4; ++k)
        {
            if (k) ImGui::SameLine();
            ImGui::PushID(k);
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.35f, 0.35f, 0.38f, 1.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
            ImGui::ColorButton("##sw", g_Swatch[g_Set.theme][k],
                               ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoInputs,
                               ImVec2(42, 20));
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::PopID();
        }

        if (ImGui::BeginTable("##props", 2, ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, 108.0f);
            ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);

            SectionHeader("外观");
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("反色");
            ImGui::TableSetColumnIndex(1);
            if (ImGui::Checkbox("##invert", &g_Set.invert))
                changed = true;

            PropRow("透明度", "##alpha", &g_Set.alpha, 0.3f, 1.0f, "%.2f", &changed);

            SectionHeader("字体");

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("字族");
            ImGui::TableSetColumnIndex(1);

            {
                const char *cur = (g_FontIndex >= 0 && g_FontIndex < (int)g_Fonts.size())
                                ? g_Fonts[(size_t)g_FontIndex].name.c_str()
                                : "系统默认";
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##font", cur))
                {
                    if (ImGui::InputTextWithHint("##fontfilter", "筛选字体", g_FontFilter, sizeof(g_FontFilter)))
                    {
                        // 输入即过滤，无需额外状态
                    }

                    if (ImGui::Selectable("系统默认", g_FontIndex < 0))
                    {
                        g_FontIndex = -1;
                        RequestFontApply();
                        SaveSettings();
                    }

                    std::string needle = g_FontFilter;
                    std::transform(needle.begin(), needle.end(), needle.begin(),
                                   [](unsigned char c) { return (char)std::tolower(c); });

                    if (ImGui::BeginChild("##fontlist", ImVec2(0, 220.0f)))
                    {
                        for (int i = 0; i < (int)g_Fonts.size(); ++i)
                        {
                            std::string hay = g_Fonts[(size_t)i].name;
                            std::transform(hay.begin(), hay.end(), hay.begin(),
                                           [](unsigned char c) { return (char)std::tolower(c); });
                            if (!needle.empty() && hay.find(needle) == std::string::npos)
                                continue;

                            ImGui::PushID(i);
                            if (ImGui::Selectable(g_Fonts[(size_t)i].name.c_str(), g_FontIndex == i))
                            {
                                g_FontIndex = i;
                                RequestFontApply();
                                SaveSettings();
                                SetStatus("字体：%s", g_Fonts[(size_t)i].name.c_str());
                            }
                            ImGui::PopID();
                        }
                    }
                    ImGui::EndChild();
                    ImGui::EndCombo();
                }
            }

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("字号");
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderFloat("##fontpx", &g_Set.fontPx, 12.0f, 30.0f, "%.0f px"))
            {
                // 拖动时实时预览（宿主按帧排队，取消拖动时落盘）
                RequestFontApply();
            }
            if (ImGui::IsItemDeactivatedAfterEdit())
                SaveSettings();

            PropRow("缩放补偿", "##scale", &g_Set.scale, 0.7f, 1.6f, "%.2f×", &changed);

            SectionHeader("间距");
            PropRow("控件间距", "##spacing", &g_Set.spacing, 2.0f, 20.0f, "%.0f px", &changed);
            PropRow("输入内边距", "##framepad", &g_Set.framePad, 2.0f, 16.0f, "%.0f px", &changed);
            PropRow("窗口内边距", "##winpad", &g_Set.winPad, 2.0f, 24.0f, "%.0f px", &changed);

            SectionHeader("形状");
            PropRow("圆角", "##rounding", &g_Set.rounding, 0.0f, 16.0f, "%.0f px", &changed);

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("覆盖主题");
            ImGui::TableSetColumnIndex(1);
            if (ImGui::Checkbox("##override", &g_Set.overrideGeom))
                changed = true;

            ImGui::EndTable();
        }

        if (changed)
        {
            ApplyCurrent();
            g_SwatchReady = false;   // 主题未变，但保险起见重算
            EnsureSwatches();
        }
    }
    ImGui::EndChild();

    // ===================== 底部操作条 =====================
    ImGui::Separator();
    if (ImGui::Button("应用", ImVec2(90, 0)))
    {
        ApplyCurrent();
        SetStatus("已应用 %s", kThemes[g_Set.theme].name);
    }
    ImGui::SameLine();
    if (ImGui::Button("保存", ImVec2(90, 0)))
    {
        SaveSettings();
        SetStatus("已保存到 theme.yaml");
    }
    ImGui::SameLine();
    if (ImGui::Button("重置", ImVec2(90, 0)))
    {
        g_Set = Settings{};
        ApplyCurrent();
        SaveSettings();
        SetStatus("已恢复默认");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", g_Status);
}

} // namespace

RUI_PLUGIN_SETUP("UI Theme",
                 "Robot-UI",
                 "界面风格插件：24 套主题（原版 9 / 开源配色 12 / 特殊效果 3），"
                 "可调字号缩放、控件间距、内边距、圆角、反色与透明度。\n"
                 "\n"
                 "风格主权在插件：启用时接管界面样式，停用后宿主退回自己的默认风格。\n"
                 "配置保存在插件目录的 data/theme.yaml。",
                 ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return;

    g_Host = api;
    g_DefaultStyle = ImGui::GetStyle();

    LoadSettings();
    ScanFonts();
    ApplyCurrent();

    // 应用上次选择的字体（宿主在下一帧重建图集）。
    // 注意：只有明确保存过字体路径才请求，避免误用列表第 0 项。
    if (!g_Set.fontPath.empty())
    {
        if (g_FontIndex < 0)
        {
            const RuiHostApi *a = rui::Host();
            if (a && a->font_reload)
                a->font_reload(g_Set.fontPath.c_str(), g_Set.fontPx);
        }
        else
        {
            RequestFontApply();
        }
    }

    if (api->window_add)
        api->window_add("UI Theme", &DrawThemeWindow, nullptr);

    if (api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.25f);
}

RUI_PLUGIN_IMGUI_SUPPORT()

// 可安全卸载 + 接管界面风格
RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD | RUI_PLUGIN_FLAG_OWNS_STYLE)
