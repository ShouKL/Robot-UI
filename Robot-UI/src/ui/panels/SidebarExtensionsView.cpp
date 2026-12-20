// ============================================================================
// File   : Robot-UI/src/ui/panels/SidebarExtensionsView.cpp
// Module : UI / Panels
// Brief  : 实现侧边栏扩展插件列表视图的扫描刷新、状态展示与启停交互
// Details:
//   - Sidebar::DrawExtensions 调用 PluginManager 扫描并枚举已安装的插件条目
//   - 绘制图标与状态点，并用 Ellipsize 截断展示插件名称、描述与作者
//   - 支持刷新与启停切换，点击条目记录 m_SelectedExt 并触发 m_OpenDetail
// ============================================================================
#include "ui/panels/SidebarInternal.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "plugin/PluginManager.h"

// ----------------------------------------------------------------------------
// 扩展插件列表视图
// ----------------------------------------------------------------------------
// 渲染侧边栏扩展插件管理面板，支持刷新扫描、启停切换及详情跳转
void Sidebar::DrawExtensions()
{
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", TR("Extensions"));
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 48.0f);
    if (IconButton("##refresh", m_IconRefresh.get(), UI::Metrics::IconSize(), "Refresh",
        UI::Color::TextMuted()))
    {
        if (m_PluginMgr)
            m_PluginMgr->ScanPlugins();
    }
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::Separator();
    if (!m_PluginMgr)
    {
        ImGui::TextDisabled(TR("Plugin manager unavailable"));
        return;
    }
    if (m_PluginMgr->GetPluginCount() == 0)
    {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", TR("No extensions installed."));
        ImGui::Spacing();
        ImGui::TextDisabled("%s", TR("Drop .ruiplug files into the plugins folder."));
        return;
    }
    for (const auto& name : m_PluginMgr->GetPluginNames())
    {
        const PluginInfo* info = m_PluginMgr->GetPluginInfo(name);
        if (!info)
            continue;
        const bool enabled = m_PluginMgr->IsPluginEnabled(name);
        ImGui::PushID(name.c_str());
        const float width = ImGui::GetContentRegionAvail().x;
        const float fontH = UI::Metrics::FontSize();
        const float rowH = UI::Metrics::RowHeight() + fontH * 1.4f;
        const ImVec2 rowMin = ImGui::GetCursorScreenPos();
        // 使用 InvisibleButton 占据行点击热区，右侧预留 26px 给启停按钮防冲突
        const bool clicked = ImGui::InvisibleButton("##row", ImVec2(width - 26.0f, rowH));
        const bool hovered = ImGui::IsItemHovered();
        {
            ImVec2 tmpA, tmpB;
            // 首次绘制时向 uitargets 注册首个扩展行坐标区域供界面引导定位
            if (!uitargets::Get("sidebar.ext.first", tmpA, tmpB))
                uitargets::Set("sidebar.ext.first", rowMin, ImVec2(rowMin.x + width, rowMin.y + rowH));
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hovered || m_SelectedExt == name)
            dl->AddRectFilled(rowMin, ImVec2(rowMin.x + width - 26.0f, rowMin.y + rowH),
                UI::Color::Overlay(hovered ? 0.10f : 0.06f), 4.0f);
        // 通过 ImDrawList 手绘首字母图标块与状态圆点并按剩余宽度截断文本
        const float  tile = UI::Metrics::TileSize();
        const ImVec2 tileMin(rowMin.x + 8.0f, rowMin.y + (rowH - tile) * 0.5f);
        const ImVec2 tileMax(tileMin.x + tile, tileMin.y + tile);
        dl->AddRectFilled(tileMin, tileMax, UI::Color::Overlay(0.10f), 6.0f);
        dl->AddRect(tileMin, tileMax, ImGui::GetColorU32(ImGuiCol_Border), 6.0f);
        char initial[2] = { name.empty() ? '?' : name[0], 0 };
        const ImVec2 initialSize = ImGui::CalcTextSize(initial);
        dl->AddText(ImVec2(tileMin.x + (tile - initialSize.x) * 0.5f,
            tileMin.y + (tile - initialSize.y) * 0.5f),
            UI::Color::TextMuted(), initial);
        dl->AddCircleFilled(ImVec2(tileMax.x - 4.0f, tileMax.y - 4.0f), 3.0f,
            enabled ? UI::Color::Success() : UI::Color::TextMuted());
        const float textX = tileMax.x + 8.0f;
        const float textW = width - (textX - rowMin.x) - 30.0f;
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f));
        ImGui::TextUnformatted(Ellipsize(info->name.c_str(), textW).c_str());
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f + fontH + 2.0f));
        const std::string desc = info->description.empty() ? std::string("-") : info->description;
        ImGui::TextDisabled("%s", Ellipsize(desc, textW).c_str());
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f + (fontH + 2.0f) * 2.0f));
        ImGui::TextDisabled("%s", info->author.empty() ? "-" : info->author.c_str());
        // 仅在悬停或选中时渲染齿轮按钮以切换插件启停，且独立于整行点击判定
        if (hovered || m_SelectedExt == name)
        {
            ImGui::SetCursorScreenPos(ImVec2(rowMin.x + width - 24.0f, rowMin.y + (rowH - 24.0f) * 0.5f));
            if (IconButton("##gear", m_IconGear.get(), UI::Metrics::IconSize(),
                enabled ? "Disable" : "Enable",
                enabled ? UI::Color::TextMuted() : UI::Color::Accent()))
            {
                if (enabled)
                    m_PluginMgr->DisablePlugin(name);
                else
                    m_PluginMgr->EnablePlugin(name);
            }
        }
        // 显式将 ImGui 光标重置到当前行底部，保证自定义绘制后的下一行垂直对齐
        ImGui::SetCursorScreenPos(ImVec2(rowMin.x, rowMin.y + rowH));
        if (clicked)
        {
            m_SelectedExt = name;
            if (m_OpenDetail)
                m_OpenDetail(name);
        }
        ImGui::PopID();
    }
}
