// ==========================================================================
// Style.cpp — 界面风格与文案翻译（ApplyDefaultStyle / TR）
// ==========================================================================
#include "Style.h"
#include "Walnut/ImGui/ImGuiTheme.h"   // Walnut::UI::SetHazelTheme()
namespace UI
{
    // ==========================================================================
    // 主程序的唯一默认风格
    // ----------------------------------------------------------------------------
    // 与 Walnut 启动时设置的样式一致（ApplicationGUI 里那段），
    // 这样 UI Theme 插件被停用时界面能干净地退回原来的样子。
    // ==========================================================================
    void ApplyDefaultStyle()
    {
        // 配色
        Walnut::UI::SetHazelTheme();
        // 几何
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 6.0f);
        style.ItemSpacing = ImVec2(6.0f, 6.0f);
        style.ChildRounding = 6.0f;
        style.PopupRounding = 6.0f;
        style.FrameRounding = 6.0f;
        style.WindowTitleAlign = ImVec2(0.5f, 0.5f);
        // 多视口时窗口背景必须不透明
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            style.WindowRounding = 0.0f;
            style.Colors[ImGuiCol_WindowBg].w = 1.0f;
        }
    }
} // namespace UI
