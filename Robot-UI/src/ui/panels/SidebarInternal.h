// ============================================================================
// File   : Robot-UI/src/ui/panels/SidebarInternal.h
// Module : UI / Panels
// Brief  : 定义侧边栏内部共享的布局常量及路径转换、文本省略与悬停提示内联函数
// Details:
//   - 定义 kRailWidth、kButtonSize、kIconDrawPx、kIconPx 常量
//   - Utf8PathOf 封装 FileService 路径转换，Ellipsize 按宽度截断文本
//   - FileHoverTooltip 在鼠标悬停时显示文件绝对路径与 KB 大小
// ============================================================================
#pragma once

#include "ui/panels/SidebarPanel.h"
#include "platform/FileService.h"
#include "core/Core.h"

#include <cfloat>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 侧边栏布局常量
// ----------------------------------------------------------------------------
inline constexpr float kRailWidth = Sidebar::RailWidth;
inline constexpr float kButtonSize = 48.0f;
inline constexpr float kIconDrawPx = 24.0f;
inline constexpr int   kIconPx = 32;

// ----------------------------------------------------------------------------
// 内部辅助函数
// ----------------------------------------------------------------------------
inline std::string Utf8PathOf(const std::filesystem::path& p) { return FileService::PathToUtf8(p); }

// 按当前 ImGui 字体宽度裁剪字符串并在超出 maxWidth 时追加省略号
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

// 在控件悬停时展示文件完整路径及以 KB 为单位的文件大小提示框
inline void FileHoverTooltip(const std::string& absPath)
{
    if (!ImGui::IsItemHovered())
        return;
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(absPath.c_str());
    // 使用 u8path 与无异常 error_code 查询大小，失败时静默省略体积文本
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(std::filesystem::u8path(absPath), ec);
    if (!ec)
        ImGui::TextDisabled("%.1f KB", (double)bytes / 1024.0);
    ImGui::EndTooltip();
}
