// ==========================================================================
#include "SidebarInternal.h"
#include "..\core\ManagerBase.h"
#include "..\runtime\Driver.h"
// SidebarExtensions.cpp — 扩展页：已安装插件列表与内联详情
// ==========================================================================
#include "Sidebar.h"
#include "Style.h"
#include "..\core\FileService.h"
#include "..\io\AtomicFile.h"
#include "..\io\FileManager.h"
#include "..\io\SaveService.h"
#include "..\plugin\PluginManager.h"
#include "Icons.h"
#include "..\model\WorkspaceModel.h"
#include "Walnut/Image.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
namespace fs = std::filesystem;

// ==========================================================================
// 扩展：已安装插件列表（图标块 + 名称 / 描述 / 作者·状态 + 齿轮）
// ==========================================================================
void Sidebar::DrawExtensions()
{
    // ---- 标题行：左 EXTENSIONS，右刷新 ----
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
        const bool clicked = ImGui::InvisibleButton("##row", ImVec2(width - 26.0f, rowH));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (hovered || m_SelectedExt == name)
            dl->AddRectFilled(rowMin, ImVec2(rowMin.x + width - 26.0f, rowMin.y + rowH),
                UI::Color::Overlay(hovered ? 0.10f : 0.06f), 4.0f);
        // 图标块：统一中性底，只保留一个语义状态点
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
        // 文本：名称 / 描述 / 作者
        const float textX = tileMax.x + 8.0f;
        const float textW = width - (textX - rowMin.x) - 30.0f;
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f));
        ImGui::TextUnformatted(Ellipsize(info->name.c_str(), textW).c_str());
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f + fontH + 2.0f));
        const std::string desc = info->description.empty() ? std::string("-") : info->description;
        ImGui::TextDisabled("%s", Ellipsize(desc, textW).c_str());
        ImGui::SetCursorScreenPos(ImVec2(textX, rowMin.y + 2.0f + (fontH + 2.0f) * 2.0f));
        ImGui::TextDisabled("%s", info->author.empty() ? "-" : info->author.c_str());
        // 齿轮：hover / 选中时才出现，降低列表噪音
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
        // 光标推到下一行（必须最后做，否则下一行的起始位置会落在齿轮上）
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

