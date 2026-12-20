// ============================================================================
// File   : Robot-UI/src/ui/panels/PluginDetailPanel.cpp
// Module : UI / Panels
// Brief  : 实现插件详情面板渲染，支持插件启停、重载、窗口开关及元信息展示
// Details:
//   - 实现 ExtensionDetailPanel::Open 与 Draw，查询 PluginManager 中的信息与状态
//   - 提供启用/禁用、ScanPlugins 全局重载及插件关联窗口复选框控制
//   - 展示状态报错、ROBOTUI_VERSION 版本兼容警告及版本号、体积、路径等安装信息
// ============================================================================
#include "ui/panels/PluginDetailPanel.h"
#include "ui/common/Style.h"
#include "core/Core.h"
#include "plugin/PluginManager.h"
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <filesystem>
#include "core/Version.h"

// ----------------------------------------------------------------------------
// 内部状态映射与排版辅助函数
// ----------------------------------------------------------------------------
namespace {
    // 将 PluginState 枚举映射为本地化状态文本
    const char* StateText(PluginState state)
    {
        switch (state)
        {
        case PluginState::Active:    return TR("Running");
        case PluginState::Loaded:    return TR("Disabled");
        case PluginState::NotLoaded: return TR("Not loaded");
        default:                     return TR("Error");
        }
    }
    // 根据 PluginState 返回对应的主题语义颜色
    ImU32 StateColor(PluginState state)
    {
        switch (state)
        {
        case PluginState::Active:    return UI::Color::Success();
        case PluginState::Error:     return UI::Color::Danger();
        case PluginState::NotLoaded: return UI::Color::Warning();
        default:                     return UI::Color::TextMuted();
        }
    }
    // 通过 FNV-1a 哈希为插件名生成稳定的磁贴背景色
    ImU32 TileColor(const std::string& name)
    {
        static const ImU32 palette[] = {
            UI::Color::Adjust(IM_COL32(0x2A, 0x6F, 0xB5, 255)), UI::Color::Adjust(IM_COL32(0x6A, 0x4C, 0xB0, 255)),
            UI::Color::Adjust(IM_COL32(0x2E, 0x7D, 0x5B, 255)), UI::Color::Adjust(IM_COL32(0xB0, 0x6A, 0x2A, 255)),
            UI::Color::Adjust(IM_COL32(0xB0, 0x3A, 0x4A, 255)), UI::Color::Adjust(IM_COL32(0x3A, 0x8C, 0xB0, 255)),
        };
        unsigned hash = 2166136261u;
        for (unsigned char c : name)
            hash = (hash ^ c) * 16777619u;
        constexpr unsigned kPaletteCount = 6;
// hash 已对 kPaletteCount 取模不会越界，抑制静态分析警告
#pragma warning(suppress: 6385)
        return palette[hash % kPaletteCount];
    }
    // 渲染单组键值对文本，空值时以短横线占位
    void KeyValue(const char* key, const std::string& value)
    {
        ImGui::TextDisabled("%s", key);
        ImGui::TextWrapped("%s", value.empty() ? "-" : value.c_str());
        ImGui::Spacing();
    }
    void SectionTitle(const char* text) { UI::SectionTitle(text); }
}
void ExtensionDetailPanel::Open(const std::string& name)
{
    m_Name = name;
}

// ----------------------------------------------------------------------------
// 详情面板核心渲染实现
// ----------------------------------------------------------------------------
// 渲染插件详情窗口，包含启停控制、窗口开关及双栏元信息
void ExtensionDetailPanel::Draw(bool* pOpen)
{
    if (m_Name.empty() || !m_PluginMgr)
        return;
    ImGui::SetNextWindowSize(ImVec2(780.0f, 560.0f), ImGuiCond_FirstUseEver);
    char title[256];
    // 使用 ###ext_detail 固定窗口 ID，避免切换插件时重置布局
    snprintf(title, sizeof(title), "%s — %s###ext_detail", TR("Extension"), m_Name.c_str());
    if (!ImGui::Begin(title, pOpen))
    {
        ImGui::End();
        return;
    }
    const PluginInfo* info = m_PluginMgr->GetPluginInfo(m_Name);
    if (!info)
    {
        ImGui::TextDisabled("%s", TR("Plugin not found."));
        ImGui::End();
        return;
    }
    PluginState state = m_PluginMgr->GetPluginState(m_Name);
    const float tile = 84.0f;
    const ImVec2 t0 = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(t0, ImVec2(t0.x + tile, t0.y + tile), TileColor(m_Name), 10.0f);
    const char initial[2] = { (char)std::toupper((unsigned char)m_Name[0]), 0 };
    ImFont* font = ImGui::GetFont();
    const float bigSize = ImGui::GetFontSize() * 2.4f;
    const ImVec2 bigText = font->CalcTextSizeA(bigSize, FLT_MAX, 0.0f, initial);
    draw->AddText(font, bigSize,
        ImVec2(t0.x + (tile - bigText.x) * 0.5f, t0.y + (tile - bigText.y) * 0.5f),
        UI::Color::Text(), initial);
    // 用 Dummy 占出磁贴空间，配合 SameLine 对齐右侧信息组
    ImGui::Dummy(ImVec2(tile, tile));
    ImGui::SameLine();
    ImGui::BeginGroup();
    {
        ImGui::TextUnformatted(m_Name.c_str());
        ImGui::TextDisabled("%s", info->author.empty() ? TR("unknown") : info->author.c_str());
        ImGui::Spacing();
        if (!info->description.empty())
            ImGui::TextWrapped("%s", info->description.c_str());
    }
    ImGui::EndGroup();
    ImGui::Spacing();
    {
        const bool active = (state == PluginState::Active);
        // 仅允许已初始化或已加载的插件切换启用状态
        ImGui::BeginDisabled(!info->initialized && state != PluginState::Loaded);
        if (ImGui::Button(TR(active ? "Disable" : "Enable"), ImVec2(96, 0)))
        {
            if (active) m_PluginMgr->DisablePlugin(m_Name);
            else        m_PluginMgr->EnablePlugin(m_Name);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(TR("Reload All"), ImVec2(110, 0)))
            m_PluginMgr->ScanPlugins();
        ImGui::SameLine();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(StateColor(state)), "%s", StateText(state));
        if (m_PluginMgr)
        {
            const auto windows = m_PluginMgr->GetWindowsOf(m_Name);
            if (!windows.empty())
            {
                ImGui::Spacing();
                ImGui::TextDisabled("%s", TR("Windows"));
                for (const auto& w : windows)
                {
                    bool isOpen = m_PluginMgr->IsWindowOpen(w.c_str());
                    ImGui::PushID(w.c_str());
                    if (ImGui::Checkbox(w.c_str(), &isOpen))
                        m_PluginMgr->SetWindowOpen(w.c_str(), isOpen);
                    ImGui::PopID();
                }
            }
        }
    }
    ImGui::Separator();
    // 前序按钮可能触发重新扫描或状态切换，重新获取插件信息与状态
    info = m_PluginMgr->GetPluginInfo(m_Name);
    state = m_PluginMgr->GetPluginState(m_Name);
    if (!info)
    {
        ImGui::TextDisabled("%s", TR("Plugin not found."));
        ImGui::End();
        return;
    }
    const float leftWidth = ImGui::GetContentRegionAvail().x * 0.62f;
    ImGui::BeginChild("##details", ImVec2(leftWidth, 0), false);
    {
        SectionTitle(TR("Details"));
        ImGui::TextWrapped("%s",
            info->description.empty() ? TR("No description provided.") : info->description.c_str());
        ImGui::Spacing();
        ImGui::TextWrapped("%s", TR("This extension is a native .ruiplug module loaded by the host process. "
            "It shares the host ImGui context and updates every frame."));
        SectionTitle(TR("State"));
        if (state == PluginState::Error && !info->error.empty())
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), "%s", info->error.c_str());
        else
            ImGui::TextWrapped("%s", StateText(state));
        if (!info->compatibleVersion.empty() && info->compatibleVersion != ROBOTUI_VERSION)
        {
            ImGui::Spacing();
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.35f, 1.0f),
                "%s", TR("Built against a different host version."));
        }
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##meta", ImVec2(0, 0), true);
    {
        SectionTitle(TR("Installation"));
        KeyValue(TR("Identifier"), m_Name);
        const std::string displayVer =
            (!info->compatibleVersion.empty() && info->compatibleVersion[0] != 'v' && info->compatibleVersion[0] != '*')
            ? ("v" + info->compatibleVersion)
            : info->compatibleVersion;
        KeyValue(TR("Version"), displayVer);
        KeyValue(TR("State"), StateText(state));
        // 使用 std::error_code 重载防止文件缺失时抛出异常
        std::error_code ec;
        const auto size = std::filesystem::file_size(info->path, ec);
        if (!ec)
        {
            char buf[64];
            snprintf(buf, sizeof(buf), "%.1f KB", (double)size / 1024.0);
            KeyValue(TR("Size"), buf);
        }
        KeyValue(TR("Path"), info->path);
    }
    ImGui::EndChild();
    ImGui::End();
}
