#pragma once
// ============================================================================
// rui_ui.h — 插件与宿主共用的界面语义色 / 度量（header-only）
// ----------------------------------------------------------------------------
// 只依赖 imgui.h，不依赖任何宿主符号，因此：
//   · 宿主面板直接用它（Robot-UI/src/UiStyle.h 转发到这里）
//   · 插件也可以用它（plugins/<name> 里 #include "../sdk/rui_ui.h"）
//
// 这样「跟随 UI Theme 插件」是默认行为：所有颜色都从 ImGuiStyle 推导，
// 而不是写死 IM_COL32。
//
// 约定：面板与插件里不要再出现 IM_COL32( 字面量，除非是品牌色板（图标底色等）。
// ============================================================================

#include <imgui.h>

#include <algorithm>

namespace rui::ui
{

namespace Color
{
inline ImVec4 V4(ImGuiCol idx) { return ImGui::GetStyleColorVec4(idx); }
inline ImU32  U32(ImVec4 c)    { return ImGui::ColorConvertFloat4ToU32(c); }

// ---- 文字 ----
inline ImU32 Text()      { return U32(V4(ImGuiCol_Text)); }
inline ImU32 TextMuted() { return U32(V4(ImGuiCol_TextDisabled)); }

// ---- 强调 ----
inline ImU32 Accent()     { return U32(V4(ImGuiCol_CheckMark)); }
inline ImU32 AccentSoft() { return U32(V4(ImGuiCol_HeaderActive)); }
inline ImU32 Highlight()  { return U32(V4(ImGuiCol_ButtonHovered)); }

// ---- 容器 ----
inline ImU32 WindowBg() { return U32(V4(ImGuiCol_WindowBg)); }
inline ImU32 ChildBg()  { return U32(V4(ImGuiCol_ChildBg)); }
inline ImU32 FrameBg()  { return U32(V4(ImGuiCol_FrameBg)); }
inline ImU32 Border()   { return U32(V4(ImGuiCol_Border)); }
inline ImU32 Separator(){ return U32(V4(ImGuiCol_Separator)); }
inline ImU32 PopupBg()  { return U32(V4(ImGuiCol_PopupBg)); }

// ---- 列表行 ----
inline ImU32 RowBg(bool hovered, bool selected)
{
    if (selected) return U32(V4(ImGuiCol_HeaderActive));
    if (hovered)  return U32(V4(ImGuiCol_HeaderHovered));
    return 0;
}

// ---- 半透明叠色：深色主题用白、浅色主题用黑 ----
inline bool IsLightTheme()
{
    const ImVec4 bg = V4(ImGuiCol_WindowBg);
    const float luma = 0.2126f * bg.x + 0.7152f * bg.y + 0.0722f * bg.z;
    return luma > 0.5f;
}

inline ImU32 Overlay(float alpha)
{
    const int v = IsLightTheme() ? 0 : 255;
    return IM_COL32(v, v, v, (int)(alpha * 255.0f));
}

// ---- 状态色：按背景亮度自动提亮/压暗，深浅主题都能读 ----
inline ImU32 Adjust(ImU32 base)
{
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(base);

    if (IsLightTheme())
    {
        c.x *= 0.55f; c.y *= 0.55f; c.z *= 0.55f;
    }
    else
    {
        const float m = std::max(std::max(c.x, c.y), c.z);
        if (m > 0.0f && m < 1.0f)
        {
            c.x = std::min(1.0f, c.x * 1.15f + 0.05f);
            c.y = std::min(1.0f, c.y * 1.15f + 0.05f);
            c.z = std::min(1.0f, c.z * 1.15f + 0.05f);
        }
    }
    return U32(c);
}

inline ImU32 Success() { return Adjust(IM_COL32(110, 200, 120, 255)); }
inline ImU32 Danger()  { return Adjust(IM_COL32(230, 110, 100, 255)); }
inline ImU32 Warning() { return Adjust(IM_COL32(200, 160, 90, 255)); }
inline ImU32 Info()    { return Adjust(IM_COL32(90, 170, 240, 255)); }

// ---- 语义色板的 ImVec4 版本（TextColored / PushStyleColor 用） ----
inline ImVec4 TextV4()      { return V4(ImGuiCol_Text); }
inline ImVec4 TextMutedV4() { return V4(ImGuiCol_TextDisabled); }
inline ImVec4 AccentV4()    { return V4(ImGuiCol_CheckMark); }
inline ImVec4 SuccessV4()   { return ImGui::ColorConvertU32ToFloat4(Success()); }
inline ImVec4 DangerV4()    { return ImGui::ColorConvertU32ToFloat4(Danger()); }
inline ImVec4 WarningV4()   { return ImGui::ColorConvertU32ToFloat4(Warning()); }
inline ImVec4 InfoV4()      { return ImGui::ColorConvertU32ToFloat4(Info()); }

inline ImVec4 WindowBgV4()  { return V4(ImGuiCol_WindowBg); }
inline ImVec4 ChildBgV4()   { return V4(ImGuiCol_ChildBg); }
inline ImVec4 FrameBgV4()   { return V4(ImGuiCol_FrameBg); }
inline ImVec4 ButtonV4()    { return V4(ImGuiCol_Button); }
inline ImVec4 HeaderV4()    { return V4(ImGuiCol_Header); }
inline ImVec4 BorderV4()    { return V4(ImGuiCol_Border); }
inline ImVec4 PopupBgV4()   { return V4(ImGuiCol_PopupBg); }

// 不透明容器底色（节点体、画布等）
inline ImU32 PanelBg()      { return U32(V4(ImGuiCol_ChildBg)); }

// 文字背后的小底板（图上的坐标标签）：与背景同色，只调透明度
inline ImU32 Backdrop(float alpha)
{
    ImVec4 bg = V4(ImGuiCol_WindowBg);
    bg.w = alpha;
    return U32(bg);
}

} // namespace Color

namespace Metrics
{
inline float FontSize()  { return ImGui::GetFontSize(); }
inline float RowHeight() { return FontSize() * 2.1f; }
inline float IconSize()  { return FontSize() * 0.95f; }
inline float TileSize()  { return FontSize() * 1.9f; }
inline float PadX()      { return ImGui::GetStyle().WindowPadding.x; }
inline float Gap()       { return ImGui::GetStyle().ItemSpacing.x; }
inline float SmallGap()  { return ImGui::GetStyle().ItemSpacing.y * 0.5f; }
} // namespace Metrics

} // namespace rui::ui
