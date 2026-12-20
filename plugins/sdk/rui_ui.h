// ============================================================================
// File   : plugins/sdk/rui_ui.h
// Module : Plugin / SDK
// Brief  : 封装基于 ImGui 主题色的插件 UI 配色、度量与排版辅助
// Details:
//   - Color 命名空间封装 ImGui 主题色读取、IsLightTheme 与语义色 Adjust
//   - Metrics 命名空间提供基于字号和样式的 RowHeight、IconSize 与间距度量
//   - 提供 SectionTitle 分节标题与 BeginKvTable/KvRow 键值表格绘制辅助
// ============================================================================
#pragma once

#include <imgui.h>

#include <algorithm>

namespace rui::ui
{

// ----------------------------------------------------------------------------
// 主题自适应色彩工具
// ----------------------------------------------------------------------------
// 基于当前 ImGui 样式色表派生自适应主题颜色与辅助函数
namespace Color
{
inline ImVec4 V4(ImGuiCol idx) { return ImGui::GetStyleColorVec4(idx); }
inline ImU32  U32(ImVec4 c)    { return ImGui::ColorConvertFloat4ToU32(c); }

inline ImU32 Text()      { return U32(V4(ImGuiCol_Text)); }
inline ImU32 TextMuted() { return U32(V4(ImGuiCol_TextDisabled)); }

inline ImU32 Accent()     { return U32(V4(ImGuiCol_CheckMark)); }
inline ImU32 AccentSoft() { return U32(V4(ImGuiCol_HeaderActive)); }
inline ImU32 Highlight()  { return U32(V4(ImGuiCol_ButtonHovered)); }

inline ImU32 WindowBg() { return U32(V4(ImGuiCol_WindowBg)); }
inline ImU32 ChildBg()  { return U32(V4(ImGuiCol_ChildBg)); }
inline ImU32 FrameBg()  { return U32(V4(ImGuiCol_FrameBg)); }
inline ImU32 Border()   { return U32(V4(ImGuiCol_Border)); }
inline ImU32 Separator(){ return U32(V4(ImGuiCol_Separator)); }
inline ImU32 PopupBg()  { return U32(V4(ImGuiCol_PopupBg)); }

// 依据选中与悬停状态返回行背景色，常规状态返回 0
inline ImU32 RowBg(bool hovered, bool selected)
{
    if (selected) return U32(V4(ImGuiCol_HeaderActive));
    if (hovered)  return U32(V4(ImGuiCol_HeaderHovered));
    return 0;
}

// 根据 WindowBg 相对亮度判断当前是否处于浅色主题
inline bool IsLightTheme()
{
    const ImVec4 bg = V4(ImGuiCol_WindowBg);
    // 按 Rec.709 相对亮度公式加权计算窗口背景亮度
    const float luma = 0.2126f * bg.x + 0.7152f * bg.y + 0.0722f * bg.z;
    return luma > 0.5f;
}

// 生成与主题明暗相反的单色半透明遮罩，alpha 取值 0 到 1
inline ImU32 Overlay(float alpha)
{
    const int v = IsLightTheme() ? 0 : 255;
    return IM_COL32(v, v, v, (int)(alpha * 255.0f));
}

// 按当前主题明暗调校基础状态色，提升前景对比可读性
inline ImU32 Adjust(ImU32 base)
{
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(base);

    // 浅色主题等比压暗 RGB，深色主题在非饱和峰值时适度提亮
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

inline ImU32 PanelBg()      { return U32(V4(ImGuiCol_ChildBg)); }

// 以指定透明度 alpha 覆写 WindowBg 通道返回底色
inline ImU32 Backdrop(float alpha)
{
    ImVec4 bg = V4(ImGuiCol_WindowBg);
    bg.w = alpha;
    return U32(bg);
}

}

// ----------------------------------------------------------------------------
// 字号驱动度量与通用布局控件
// ----------------------------------------------------------------------------
// 依据当前 ImGui 字体大小与样式间距换算的动态布局尺寸
namespace Metrics
{
inline float FontSize()  { return ImGui::GetFontSize(); }
inline float RowHeight() { return FontSize() * 2.1f; }
inline float IconSize()  { return FontSize() * 0.95f; }
inline float TileSize()  { return FontSize() * 1.9f; }
inline float PadX()      { return ImGui::GetStyle().WindowPadding.x; }
inline float Gap()       { return ImGui::GetStyle().ItemSpacing.x; }
inline float SmallGap()  { return ImGui::GetStyle().ItemSpacing.y * 0.5f; }
}

// 绘制带可选同行附注文本与底部分隔线的分区标题栏
inline void SectionTitle(const char* title, const char* note = nullptr, bool muted = false)
{
    ImGui::Spacing();
    if (muted)
        ImGui::TextDisabled("%s", title);
    else
        ImGui::TextUnformatted(title);
    if (note && *note)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", note);
    }
    ImGui::Separator();
}

// 开启固定标签列宽、自适应值列宽的两列键值属性表
inline bool BeginKvTable(const char* id, float labelWidth = 108.0f)
{
    // 返回 true 时调用方需配对调用 ImGui::EndTable
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX))
        return false;
    ImGui::TableSetupColumn("k", ImGuiTableColumnFlags_WidthFixed, labelWidth);
    ImGui::TableSetupColumn("v", ImGuiTableColumnFlags_WidthStretch);
    return true;
}

// 向键值表写入一行记录，value 为空时显示短横线并自动换行
inline void KvRow(const char* label, const char* value)
{
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextDisabled("%s", label);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextWrapped("%s", value ? value : "-");
}

}
