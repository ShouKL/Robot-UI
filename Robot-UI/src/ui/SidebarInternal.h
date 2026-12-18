#pragma once
// ==========================================================================
// SidebarInternal.h — 侧栏三个实现文件共用的文件级工具与尺寸常量
// --------------------------------------------------------------------------
// 侧栏拆成 Sidebar.cpp / SidebarExplorer.cpp / SidebarExtensions.cpp 之后，
// 原先放在 .cpp 顶部的匿名命名空间内容集中到这里。
// 这是 ui 内部头：只给侧栏的三个 .cpp 用，不要外传。
// ==========================================================================
#include "Sidebar.h"
#include "..\core\Core.h"

#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

// ---- 活动栏尺寸 ----
inline constexpr float kRailWidth = Sidebar::RailWidth;   // 活动栏宽度（与 DockSpace 左移量一致）
inline constexpr float kButtonSize = 48.0f;               // 活动栏单个按钮的高度
inline constexpr float kIconDrawPx = 24.0f;               // 图标绘制边长
inline constexpr int   kIconPx = 32;                      // 图标纹理边长（超采样后 1:1 绘制）

// 文件系统路径 → UTF-8（中文文件名不能走 .string()）
inline std::string Utf8PathOf(const std::filesystem::path& p)
{
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

// 按像素宽度截断并在末尾补 "..."（用当前字体度量）
inline std::string Ellipsize(const std::string& text, float maxWidth)
{
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize();
    if (!font || maxWidth <= 0.0f)
        return text;
    if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x <= maxWidth)
        return text;
    std::string out = text;
    while (!out.empty())
    {
        out.pop_back();
        const std::string probe = out + "...";
        if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, probe.c_str()).x <= maxWidth)
            return probe;
    }
    return "...";
}

// 悬停在文件节点上时显示绝对路径与大小
inline void FileHoverTooltip(const std::string& absPath)
{
    if (!ImGui::IsItemHovered())
        return;
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(absPath.c_str());
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(std::filesystem::u8path(absPath), ec);
    if (!ec)
        ImGui::TextDisabled("%.1f KB", (double)bytes / 1024.0);
    ImGui::EndTooltip();
}
