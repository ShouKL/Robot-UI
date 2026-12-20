// ============================================================================
// File   : plugins/ui_theme/ui_theme.cpp
// Module : Plugin / Theme
// Brief  : 实现 ImGui 多主题切换、字体扫描与可读性自适应调整插件
// Details:
//   - 定义 Theme、Palette 与 Settings，内置 Cinder、Spectrum、Dracula 等多种主题
//   - 通过 ScanFonts 与 RequestFontApply 扫描字体，用 EnsureReadable 校验对比度
//   - 读写 theme.yaml，经 OnTick 与 StyleChangedExternally 监测外部样式并在卸载恢复
// ============================================================================
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <imgui.h>

#include "vendor/imgui-style/spectrum/imgui_spectrum.h"
#include "rui_plugin.h"
#include "rui_ui.h"
#include "rui_util.h"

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

// ----------------------------------------------------------------------------
// 样式快照与配置文件路径
// ----------------------------------------------------------------------------
ImGuiStyle g_DefaultStyle;
ImGuiStyle g_AppliedStyle;
bool       g_HasSnapshot = false;

// 获取当前插件目录下的 theme.yaml 配置文件路径
std::string SettingsPath()
{
    // 传入自身函数指针以定位插件根目录，空路径时返回空串
    const std::string root = rui::PluginRoot(reinterpret_cast<const void*>(&SettingsPath));
    return root.empty() ? std::string() : root + "\\data\\theme.yaml";
}

void ApplyCurrent();
void SaveSettings();

// ----------------------------------------------------------------------------
// 内置与经典预设主题
// ----------------------------------------------------------------------------
// 将当前 ImGui 样式重置为 g_DefaultStyle 保存的默认外观
void ApplyWalnutDefault()
{
    ImGui::GetStyle() = g_DefaultStyle;
}

// 应用 Cinder 预设的紧凑布局参数与暗色系配色
void ApplyCinder()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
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

// 应用 Spectrum 预设的浅色系颜色表与圆角配置
void ApplySpectrum()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
    mStyle.GrabRounding = 4.0f;
    ImVec4* colors = mStyle.Colors;
    colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY800);
    colors[ImGuiCol_TextDisabled] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY500);
    colors[ImGuiCol_WindowBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100);
    colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
    colors[ImGuiCol_PopupBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY50);
    colors[ImGuiCol_Border] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY300);
    colors[ImGuiCol_BorderShadow] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::Static::NONE);
    colors[ImGuiCol_FrameBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY75);
    colors[ImGuiCol_FrameBgHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY50);
    colors[ImGuiCol_FrameBgActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY200);
    colors[ImGuiCol_TitleBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY300);
    colors[ImGuiCol_TitleBgActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY200);
    colors[ImGuiCol_TitleBgCollapsed] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_MenuBarBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100);
    colors[ImGuiCol_ScrollbarBg] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY100);
    colors[ImGuiCol_ScrollbarGrab] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY400);
    colors[ImGuiCol_ScrollbarGrabHovered] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY600);
    colors[ImGuiCol_ScrollbarGrabActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_CheckMark] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::BLUE500);
    colors[ImGuiCol_SliderGrab] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY700);
    colors[ImGuiCol_SliderGrabActive] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY800);
    colors[ImGuiCol_Button] = ImGui::ColorConvertU32ToFloat4(ImGui::Spectrum::GRAY75);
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

// 应用 Enemymouse 预设的纯黑高对比青色系主题
void ApplyEnemymouse()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
    mStyle.Alpha = 1.0;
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
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.00f, 1.00f, 1.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.00f, 1.00f, 1.00f, 0.22f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.04f, 0.10f, 0.09f, 0.51f);
}

// 应用 LedSynthmaster 预设的米白底亮绿强调主题
void ApplyLedSynthmaster()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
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
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.40f, 0.39f, 0.38f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.40f, 0.39f, 0.38f, 0.63f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(0.25f, 1.00f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.25f, 1.00f, 0.00f, 0.43f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(1.00f, 0.98f, 0.95f, 0.73f);
}

// 应用 Dougblinks 预设的浅灰蓝经典桌面风主题
void ApplyDougblinks()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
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
    mStyle.Colors[ImGuiCol_PlotLines] = ImVec4(0.39f, 0.39f, 0.39f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotLinesHovered] = ImVec4(1.00f, 0.43f, 0.35f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogram] = ImVec4(0.90f, 0.70f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_PlotHistogramHovered] = ImVec4(1.00f, 0.60f, 0.00f, 1.00f);
    mStyle.Colors[ImGuiCol_TextSelectedBg] = ImVec4(0.26f, 0.59f, 0.98f, 0.35f);
    mStyle.Colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.20f, 0.20f, 0.20f, 0.35f);
}

// ----------------------------------------------------------------------------
// ImGui 原生标准主题
// ----------------------------------------------------------------------------
void ApplyClassic()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
    ImGui::StyleColorsClassic();
}

void ApplyDark()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
    ImGui::StyleColorsDark();
}

void ApplyLight()
{
    ImGuiStyle &s = ImGui::GetStyle();
    ImGuiStyle &mStyle = s;
    ImGui::StyleColorsLight();
}

// ----------------------------------------------------------------------------
// 调色板抽象与通用应用器
// ----------------------------------------------------------------------------
// 封装主题的背景、边框、文本、强调色与统一圆角参数
struct Palette
{
    ImVec4 bg;
    ImVec4 child;
    ImVec4 popup;
    ImVec4 border;
    ImVec4 frame;
    ImVec4 text;
    ImVec4 textDim;
    ImVec4 accent;
    ImVec4 accentHot;
    float  rounding;
};

// 根据明暗基底与 Palette 配置批量设置 ImGui 样式
void ApplyPalette(const Palette &p, bool lightBase = false)
{
    // 先重置为原生明暗基线样式，确保未覆写颜色项有默认值
    if (lightBase) ImGui::StyleColorsLight();
    else           ImGui::StyleColorsDark();

    ImGuiStyle &s = ImGui::GetStyle();
    ImVec4 *c = s.Colors;

    s.WindowRounding    = p.rounding;
    s.ChildRounding     = p.rounding;
    s.PopupRounding     = p.rounding;
    // 将控件与滑块圆角上限独立钳制为 6.0f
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

// ----------------------------------------------------------------------------
// 基于调色板的扩展主题
// ----------------------------------------------------------------------------
// 应用半透明玻璃风格暗色主题并额外覆写边框与标题栏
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

    // 开启控件边框并覆写标题栏与激活标签页的半透明底色
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize  = 1.0f;
    s.Colors[ImGuiCol_TitleBg]       = ImVec4(1, 1, 1, 0.06f);
    s.Colors[ImGuiCol_TitleBgActive] = ImVec4(1, 1, 1, 0.10f);
    s.Colors[ImGuiCol_TabActive]     = ImVec4(1, 1, 1, 0.12f);
}

// 构造并应用 Dracula 调色板暗色主题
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

// 构造并应用 Nord 调色板暗色主题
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

// 构造并应用 OneDark 调色板暗色主题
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

// 构造并应用 SolarizedDark 调色板暗色主题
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

    // 高对比度模式额外强制窗口与控件边框线宽以强化边界辨识
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowBorderSize = 2.0f;
    s.FrameBorderSize  = 1.0f;
}

// ----------------------------------------------------------------------------
// 主题元数据与全局配置
// ----------------------------------------------------------------------------
// 描述单个内置或预设主题的标识、分类及应用回调
struct Theme
{
    const char *id;
    const char *name;
    const char *kind;
    const char *note;
    void      (*apply)();
};

const Theme kThemes[] = {
    { "walnut_default", "Walnut Default", "Built-in",    "Default host style",            &ApplyWalnutDefault },
    { "cinder",         "Cinder",         "Built-in",    "Dark slate + coral red",        &ApplyCinder },
    { "spectrum",       "Adobe Spectrum", "Built-in",    "Adobe design system",           &ApplySpectrum },
    { "enemymouse",     "Enemy Mouse",    "Built-in",    "Purple-tinted dark",            &ApplyEnemymouse },
    { "ledsynthmaster", "Led Synthmaster","Built-in",    "LED console",                   &ApplyLedSynthmaster },
    { "dougblinks",     "Dougblinks",     "Built-in",    "High-contrast dark",            &ApplyDougblinks },
    { "classic",        "Classic",        "Built-in",    "ImGui classic",                 &ApplyClassic },
    { "dark",           "Dark",           "Built-in",    "ImGui dark",                    &ApplyDark },
    { "light",          "Light",          "Built-in",    "ImGui light",                   &ApplyLight },

    { "dracula",        "Dracula",        "Open Source", "Purple & pink official palette", &ApplyDracula },
    { "nord",           "Nord",           "Open Source", "Arctic cool slate blue",         &ApplyNord },
    { "one_dark",       "One Dark Pro",   "Open Source", "Classic Atom dark",              &ApplyOneDark },
    { "tokyo_night",    "Tokyo Night",    "Open Source", "Deep night blue",                &ApplyTokyoNight },
    { "catppuccin",     "Catppuccin",     "Open Source", "Soft pastel purple, low contrast",&ApplyCatppuccinMocha },
    { "gruvbox",        "Gruvbox",        "Open Source", "Retro warm tones",               &ApplyGruvboxDark },
    { "everforest",     "Everforest",     "Open Source", "Eye-friendly forest green",      &ApplyEverforest },
    { "ayu",            "Ayu Dark",       "Open Source", "Dark base + warm orange",        &ApplyAyuDark },
    { "material",       "Material Ocean", "Open Source", "Deep ocean blue",                &ApplyMaterialOcean },
    { "monokai",        "Monokai",        "Open Source", "Vibrant green & accents",        &ApplyMonokai },
    { "solarized_dark", "Solarized Dark", "Open Source", "Solarized dark",                 &ApplySolarizedDark },
    { "solarized_light","Solarized Light","Open Source", "Solarized light",                &ApplySolarizedLight },

    { "glass",          "Glass",          "Special",     "Translucent + border + large rounding", &ApplyGlass },
    { "cyberpunk",      "Cyberpunk",      "Special",     "Neon purple + magenta",                 &ApplyCyberpunk },
    { "high_contrast",  "High Contrast",  "Special",     "Pure black + neon green",               &ApplyHighContrast },
};

constexpr int kThemeCount = (int)(sizeof(kThemes) / sizeof(kThemes[0]));

// 保存当前主题编号、颜色调节、几何参数及字体配置
struct Settings
{
    int   theme    = 0;
    bool  invert   = false;
    float alpha    = 1.00f;
    float scale    = 1.00f;
    float spacing  = 8.0f;
    float framePad = 8.0f;
    float winPad   = 10.0f;
    float rounding = 6.0f;
    bool  overrideGeom = true;
    std::string fontPath;
    float fontPx = 18.0f;
};

// 记录字体文件的 UTF-8 路径与展示名称
struct FontEntry
{
    std::string path;
    std::string name;
};

std::vector<FontEntry> g_Fonts;
int  g_FontIndex = -1;
char g_FontFilter[64] = {};

Settings g_Set;
std::string g_Filter;
char        g_Status[160] = {};

// 格式化写入全局状态提示字符串
void SetStatus(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_Status, sizeof(g_Status), fmt, args);
    va_end(args);
}

static const char *kFontNames[][2] = {
    { "msyh",    "Microsoft YaHei" },
    { "msyhbd",  "Microsoft YaHei Bold" },
    { "simhei",  "SimHei" },
    { "simsun",  "SimSun" },
    { "simkai",  "KaiTi" },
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

// ----------------------------------------------------------------------------
// 系统字体扫描与加载
// ----------------------------------------------------------------------------
// 将字体文件主名映射为可读展示名称，未命中时回退原文件名
std::string FriendlyFontName(const std::string &stem)
{
    for (const auto &kv : kFontNames)
        if (stem == kv[0])
            return kv[1];
    return stem;
}

// 扫描指定目录中的 ttf/ttc/otf 字体并转换为 UTF-8 条目
void ScanFontDir(const std::filesystem::path &dir, std::vector<FontEntry> &out)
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

        const std::string ext = rui::ToLower(rui::WideToUtf8(entry.path().extension().wstring()));
        if (ext != ".ttf" && ext != ".ttc" && ext != ".otf")
            continue;

        FontEntry fe;
        fe.path = rui::PathToUtf8(entry.path());
        fe.name = FriendlyFontName(rui::WideToUtf8(entry.path().stem().wstring()));
        out.push_back(std::move(fe));
    }
}

// 枚举系统与用户字体目录并排序，同时匹配当前配置的字体索引
void ScanFonts()
{
    // 仅在首次扫描列表为空时执行枚举，避免重复遍历系统字体目录
    if (!g_Fonts.empty())
        return;

    wchar_t winDir[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (n > 0 && n < MAX_PATH)
        ScanFontDir(std::filesystem::path(winDir) / L"Fonts", g_Fonts);

    wchar_t *localBuf = nullptr;
    size_t localLen = 0;
    // 使用 _wdupenv_s 安全读取环境变量并在使用后释放缓冲区
    if (_wdupenv_s(&localBuf, &localLen, L"LOCALAPPDATA") == 0 && localBuf)
    {
        if (localBuf[0])
            ScanFontDir(std::filesystem::path(localBuf) / L"Microsoft" / L"Windows" / L"Fonts", g_Fonts);
        free(localBuf);
    }

    std::sort(g_Fonts.begin(), g_Fonts.end(),
              [](const FontEntry &a, const FontEntry &b) { return a.name < b.name; });

    const std::string targetLower = rui::ToLower(g_Set.fontPath);
    for (int i = 0; i < (int)g_Fonts.size(); ++i)
        if (rui::ToLower(g_Fonts[(size_t)i].path) == targetLower)
            g_FontIndex = i;
}

// 通过宿主接口请求重载当前选中的字体文件与字号
void RequestFontApply()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->font_reload)
        return;

    if (g_FontIndex >= 0 && g_FontIndex < (int)g_Fonts.size())
        g_Set.fontPath = g_Fonts[(size_t)g_FontIndex].path;

    api->font_reload(g_Set.fontPath.c_str(), g_Set.fontPx);
}

// ----------------------------------------------------------------------------
// 颜色对比度计算与主题应用
// ----------------------------------------------------------------------------
// 计算颜色经分段伽马校正后的相对亮度值
float Luma(const ImVec4 &c)
{
    auto f = [](float v) {
        return (v <= 0.03928f) ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * f(c.x) + 0.7152f * f(c.y) + 0.0722f * f(c.z);
}

// 计算两颜色相对亮度的对比度比值
float Contrast(const ImVec4 &a, const ImVec4 &b)
{
    const float la = Luma(a), lb = Luma(b);
    const float hi = std::max(la, lb), lo = std::min(la, lb);
    return (hi + 0.05f) / (lo + 0.05f);
}

// 迭代调暗或提亮背景色直至与前景文字满足最小对比度
void EnsureReadable(ImVec4 &bg, const ImVec4 &fg, float minContrast)
{
    if (Contrast(fg, bg) >= minContrast)
        return;

    // 前景色较亮时压暗背景，反之提亮背景，最多迭代 24 次兜底
    const bool darken = (Luma(fg) > 0.4f);
    for (int i = 0; i < 24 && Contrast(fg, bg) < minContrast; ++i)
    {
        const float k = darken ? 0.90f : 1.12f;
        bg.x = darken ? bg.x * k : bg.x + (1.0f - bg.x) * 0.08f;
        bg.y = darken ? bg.y * k : bg.y + (1.0f - bg.y) * 0.08f;
        bg.z = darken ? bg.z * k : bg.z + (1.0f - bg.z) * 0.08f;
    }
}

// 基于当前配置重建 ImGui 样式、几何尺寸、反色与可读性并缓存快照
void ApplyCurrent()
{
    ImGuiStyle &s = ImGui::GetStyle();
    // 先恢复默认样式再叠加主题回调，防止跨主题切换时残留旧样式属性
    s = g_DefaultStyle;

    if (g_Set.theme >= 0 && g_Set.theme < kThemeCount && kThemes[g_Set.theme].apply)
        kThemes[g_Set.theme].apply();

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
        // 限制控件与滑块圆角上限为 6.0f 以保持紧凑控件外观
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
            // 仅对低饱和度灰度通道执行明度反转，保留原有彩色色相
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
                col.w *= g_Set.alpha;
        }
    }

    {
        const ImVec4 fg = s.Colors[ImGuiCol_Text];
        const ImGuiCol bgs[] = {
            ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_PopupBg,
            ImGuiCol_FrameBg,  ImGuiCol_Button,  ImGuiCol_Header,
            ImGuiCol_Tab,      ImGuiCol_TabActive, ImGuiCol_TabHovered,
            ImGuiCol_TabUnfocusedActive, ImGuiCol_MenuBarBg, ImGuiCol_TitleBgActive,
        };
        // 强制修正主要背景色与文本色的对比度不低于 2.6，保证界面可读
        for (ImGuiCol idx : bgs)
            EnsureReadable(s.Colors[idx], fg, 2.6f);
    }

    g_AppliedStyle = s;
    g_HasSnapshot  = true;
}

// 检测当前 ImGuiStyle 是否被外部修改或尚未建立样式快照
bool StyleChangedExternally()
{
    if (!g_HasSnapshot)
        return true;

    const ImGuiStyle &s = ImGui::GetStyle();
    for (int i = 0; i < ImGuiCol_COUNT; ++i)
    {
        const ImVec4 &a = s.Colors[i];
        const ImVec4 &b = g_AppliedStyle.Colors[i];
        // 颜色分量容差设为 0.004f 以忽略浮点及色域转换误差
        if (std::fabs(a.x - b.x) > 0.004f || std::fabs(a.y - b.y) > 0.004f ||
            std::fabs(a.z - b.z) > 0.004f || std::fabs(a.w - b.w) > 0.004f)
            return true;
    }

    return std::fabs(s.ItemSpacing.x - g_AppliedStyle.ItemSpacing.x) > 0.5f ||
           std::fabs(s.FrameRounding - g_AppliedStyle.FrameRounding) > 0.5f;
}

// 周期性检查样式是否偏离当前快照并在需要时重新应用
void OnTick(void *  , float  )
{
    if (StyleChangedExternally())
        ApplyCurrent();
}

// ----------------------------------------------------------------------------
// 配置持久化读写
// ----------------------------------------------------------------------------
// 确保配置目录存在并将当前主题与字体参数以键值对写入磁盘
void SaveSettings()
{
    const std::string path = SettingsPath();
    if (path.empty())
        return;

    const std::filesystem::path fpath = rui::Utf8Path(path);
    std::error_code ec;
    std::filesystem::create_directories(fpath.parent_path(), ec);

    // 使用 OpenUtf8File 处理含非 ASCII 字符的配置文件路径
    FILE *f = rui::OpenUtf8File(path, L"wb");
    if (!f)
    {
        SetStatus("Save failed");
        return;
    }

    const int themeIdx = std::clamp(g_Set.theme, 0, kThemeCount - 1);
    fprintf(f, "# ui_theme — written by the UI Theme plugin\n");
    fprintf(f, "theme: %s\n", kThemes[themeIdx].id);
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

// 从 UTF-8 配置路径打开文件以加载持久化设置
void LoadSettings()
{
    const std::string path = SettingsPath();
    if (path.empty())
        return;

    FILE *f = rui::OpenUtf8File(path, L"rb");
    if (!f)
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

        const std::string key = rui::Trim(s.substr(0, colon));
        const std::string val = rui::Trim(s.substr(colon + 1));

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

// ----------------------------------------------------------------------------
// 主题色板缓存与界面绘制
// ----------------------------------------------------------------------------
ImVec4 g_Swatch[kThemeCount][4];
bool   g_SwatchReady = false;

// 惰性生成所有主题的四色预览色板并缓存到全局数组
void EnsureSwatches()
{
    if (g_SwatchReady)
        return;

    // 应用主题会覆盖全局 ImGuiStyle，须先备份并在结束后还原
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
    ImGui::PushStyleColor(ImGuiCol_Text, rui::ui::Color::InfoV4());
    rui::ui::SectionTitle(title);
    ImGui::PopStyleColor();
    ImGui::Spacing();
}

// 在双列表格中绘制浮点滑块行并在数值变化时标记变更状态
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

// 按分类与关键词过滤后绘制单个主题行及四色预览色块
void DrawThemeRow(int index, int filterKind)
{
    const Theme &t = kThemes[index];

    static const char *kKinds[] = { "Built-in", "Open Source", "Special" };
    if (filterKind > 0 && strcmp(t.kind, kKinds[filterKind - 1]) != 0)
        return;

    if (!g_Filter.empty())
    {
        const std::string hay = rui::ToLower(std::string(t.name) + " " + t.kind + " " + t.note + " " + t.id);
        if (hay.find(rui::ToLower(g_Filter)) == std::string::npos)
            return;
    }

    const bool selected = (g_Set.theme == index);
    const float rowH = ImGui::GetTextLineHeightWithSpacing() * 2.1f;

    ImGui::PushID(index);

    // 先记录光标屏幕坐标再创建 Selectable，供 ImDrawList 叠加绘制
    const ImVec2 rowPos = ImGui::GetCursorScreenPos();
    if (ImGui::Selectable("##row", selected, 0, ImVec2(0.0f, rowH)))
    {
        g_Set.theme = index;
        ApplyCurrent();
        SaveSettings();
        SetStatus("Applied %s", t.name);
    }

    ImDrawList *dl = ImGui::GetWindowDrawList();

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

// 绘制主题插件主窗口，包含左侧筛选列表、右侧详情与底部按钮
void DrawThemeWindow(void *  , int *  )
{
    EnsureSwatches();

    // 使用负高度 -footerH 为底部分隔线与操作按钮预留空间
    const float footerH = ImGui::GetFrameHeightWithSpacing() + 6.0f;
    const float sideW   = 290.0f;

    if (ImGui::BeginChild("##side", ImVec2(sideW, -footerH), true))
    {
        ImGui::SetNextItemWidth(-1.0f);
        char filter[128];
        strncpy_s(filter, g_Filter.c_str(), sizeof(filter) - 1);
        if (ImGui::InputTextWithHint("##filter", "Search themes...", filter, sizeof(filter)))
            g_Filter = filter;

        ImGui::Spacing();

        static int s_Kind = 0;
        static const char *kTabs[] = { "All", "Built-in", "Open Source", "Special" };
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

    if (ImGui::BeginChild("##detail", ImVec2(0, -footerH), true))
    {
        const Theme &t = kThemes[g_Set.theme];
        bool changed = false;

        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
        ImGui::TextUnformatted(t.name);
        ImGui::PopStyleColor();
        ImGui::TextDisabled("%s · %s", t.kind, t.note);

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

            SectionHeader("Appearance");
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Invert");
            ImGui::TableSetColumnIndex(1);
            if (ImGui::Checkbox("##invert", &g_Set.invert))
                changed = true;

            PropRow("Opacity", "##alpha", &g_Set.alpha, 0.3f, 1.0f, "%.2f", &changed);

            SectionHeader("Typography");

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Font");
            ImGui::TableSetColumnIndex(1);

            {
                const char *cur = (g_FontIndex >= 0 && g_FontIndex < (int)g_Fonts.size())
                                ? g_Fonts[(size_t)g_FontIndex].name.c_str()
                                : "System Default";
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::BeginCombo("##font", cur))
                {
                    if (ImGui::InputTextWithHint("##fontfilter", "Filter fonts...", g_FontFilter, sizeof(g_FontFilter)))
                    {
                    }

                    if (ImGui::Selectable("System Default", g_FontIndex < 0))
                    {
                        g_FontIndex = -1;
                        g_Set.fontPath.clear();
                        RequestFontApply();
                        SaveSettings();
                        SetStatus("Font: System Default");
                    }

                    const std::string needle = rui::ToLower(g_FontFilter);

                    if (ImGui::BeginChild("##fontlist", ImVec2(0, 220.0f)))
                    {
                        for (int i = 0; i < (int)g_Fonts.size(); ++i)
                        {
                            const std::string hay = rui::ToLower(g_Fonts[(size_t)i].name);
                            if (!needle.empty() && hay.find(needle) == std::string::npos)
                                continue;

                            ImGui::PushID(i);
                            if (ImGui::Selectable(g_Fonts[(size_t)i].name.c_str(), g_FontIndex == i))
                            {
                                g_FontIndex = i;
                                RequestFontApply();
                                SaveSettings();
                                SetStatus("Font: %s", g_Fonts[(size_t)i].name.c_str());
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
            ImGui::TextUnformatted("Font Size");
            ImGui::TableSetColumnIndex(1);
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::SliderFloat("##fontpx", &g_Set.fontPx, 12.0f, 30.0f, "%.0f px"))
            {
                RequestFontApply();
            }
            // 仅在滑块结束编辑后保存配置，避免拖动期间逐帧触发磁盘写入
            if (ImGui::IsItemDeactivatedAfterEdit())
                SaveSettings();

            PropRow("Scale", "##scale", &g_Set.scale, 0.7f, 1.6f, "%.2fx", &changed);

            SectionHeader("Spacing");
            PropRow("Item Spacing", "##spacing", &g_Set.spacing, 2.0f, 20.0f, "%.0f px", &changed);
            PropRow("Frame Padding", "##framepad", &g_Set.framePad, 2.0f, 16.0f, "%.0f px", &changed);
            PropRow("Window Padding", "##winpad", &g_Set.winPad, 2.0f, 24.0f, "%.0f px", &changed);

            SectionHeader("Shape");
            PropRow("Rounding", "##rounding", &g_Set.rounding, 0.0f, 16.0f, "%.0f px", &changed);

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Override Theme");
            ImGui::TableSetColumnIndex(1);
            if (ImGui::Checkbox("##override", &g_Set.overrideGeom))
                changed = true;

            ImGui::EndTable();
        }

        if (changed)
            ApplyCurrent();
    }
    ImGui::EndChild();

    ImGui::Separator();
    if (ImGui::Button("Apply", ImVec2(90, 0)))
    {
        ApplyCurrent();
        SetStatus("Applied %s", kThemes[g_Set.theme].name);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save", ImVec2(90, 0)))
    {
        SaveSettings();
        SetStatus("Saved to theme.yaml");
    }
    ImGui::SameLine();
    if (ImGui::Button("Reset", ImVec2(90, 0)))
    {
        g_Set = Settings{};
        g_FontIndex = -1;
        ApplyCurrent();
        RequestFontApply();
        SaveSettings();
        SetStatus("Restored defaults");
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", g_Status);
}

}

// ----------------------------------------------------------------------------
// 插件生命周期与宿主注册
// ----------------------------------------------------------------------------
// 初始化插件，加载配置、扫描字体并向宿主注册界面与定时回调
RUI_PLUGIN_SETUP("UI Theme",
                 "Robot-UI",
                 "UI Theme plugin: 24 themes (9 built-in / 12 open-source / 3 special), "
                 "with customizable font size, scale, spacing, padding, rounding, invert, and opacity.\n"
                 "\n"
                 "The plugin owns the UI style while enabled; disabling it restores the host default style.\n"
                 "Settings are saved to data/theme.yaml in the plugin directory.",
                 ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return;

    // 在应用主题前备份宿主初始 ImGuiStyle，供卸载或停用时恢复
    g_DefaultStyle = ImGui::GetStyle();

    LoadSettings();
    ScanFonts();
    ApplyCurrent();

    // 仅在字体路径或字号偏离默认 16px 时触发字体重载
    if (!g_Set.fontPath.empty() || std::fabs(g_Set.fontPx - 16.0f) > 0.1f)
        RequestFontApply();

    if (api->window_add)
        api->window_add("UI Theme", &DrawThemeWindow, nullptr);

    if (api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.25f);
}

// 停用插件时重置字体缩放、按需恢复默认字体并清除状态快照
RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    ImGui::GetIO().FontGlobalScale = 1.0f;
    if (!g_Set.fontPath.empty() || std::fabs(g_Set.fontPx - 16.0f) > 0.1f)
    {
        if (const RuiHostApi *api = rui::Host(); api && api->font_reload)
            api->font_reload("", 16.0f);
    }
    g_HasSnapshot = false;
}

RUI_PLUGIN_IMGUI_SUPPORT()

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD | RUI_PLUGIN_FLAG_OWNS_STYLE)
