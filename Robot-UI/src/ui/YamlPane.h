#pragma once
// ==========================================================================
// YamlPane.h — 旧「文件窗口」的公共外观（与 DrawConfigEditor 一致）
// --------------------------------------------------------------------------
// 顶部一行：路径（暗色） + 右侧「显示/隐藏 YAML」开关
// 内容：左边可视化编辑器 | 右边只读 YAML
// 只放不含状态的绘制辅助，四个文件窗口共用。
// ==========================================================================
#include "Style.h"
#include <imgui.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
namespace filewin
{
    inline std::string ReadFileText(const std::string& path)
    {
        std::ifstream ifs(std::filesystem::u8path(path), std::ios::binary);
        if (!ifs.is_open())
            return std::string();
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    // 右侧只读 YAML 面板；live 非空时优先显示（编辑器当前内容），否则显示磁盘内容
    inline void DrawYamlPane(const std::string& path, const std::string& live)
    {
        ImGui::SameLine();
        ImGui::BeginChild("##yaml_text", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::TextColored(UI::Color::TextMutedV4(), "YAML");
        ImGui::Separator();
        static std::string buffer;   // InputTextMultiline 需要可写缓冲
        buffer = live.empty() ? ReadFileText(path) : live;
        if (buffer.empty())
            ImGui::TextDisabled("(empty)");
        else
            ImGui::InputTextMultiline("##readonly", buffer.data(), buffer.size() + 1,
                ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndChild();
    }
} // namespace filewin
