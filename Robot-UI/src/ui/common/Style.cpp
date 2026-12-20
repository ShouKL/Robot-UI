// ============================================================================
// File   : Robot-UI/src/ui/common/Style.cpp
// Module : UI / Common
// Brief  : 实现 UI::ApplyDefaultStyle，配置 Hazel 主题与全局 ImGui 样式参数
// Details:
//   - 调用 Walnut::UI::SetHazelTheme() 初始化基础深色主题配色
//   - 统一设置窗口内边距、控件圆角、元素间距及窗口标题居中对齐
//   - 在启用 ImGuiConfigFlags_ViewportsEnable 时关闭窗口圆角并设背景不透明
// ============================================================================
#include "ui/common/Style.h"
#include "Walnut/ImGui/ImGuiTheme.h"

// ----------------------------------------------------------------------------
// 默认主题样式实现
// ----------------------------------------------------------------------------
namespace UI
{
    // 加载 Hazel 主题并配置全局 ImGui 间距、圆角与标题居中参数
    void ApplyDefaultStyle()
    {
        Walnut::UI::SetHazelTheme();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 6.0f);
        style.ItemSpacing = ImVec2(6.0f, 6.0f);
        style.ChildRounding = 6.0f;
        style.PopupRounding = 6.0f;
        style.FrameRounding = 6.0f;
        style.WindowTitleAlign = ImVec2(0.5f, 0.5f);
        // 启用多视口时关闭窗口圆角并设背景完全不透明以兼容原生平台窗口
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            style.WindowRounding = 0.0f;
            style.Colors[ImGuiCol_WindowBg].w = 1.0f;
        }
    }
}
