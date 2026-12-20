// ============================================================================
// File   : Robot-UI/src/ui/common/YamlPreviewView.h
// Module : UI / Common
// Brief  : 提供内联 YAML 只读文本预览窗格及文件读取辅助函数
// Details:
//   - filewin::ReadFileText 以二进制流读取指定路径文件内容为字符串
//   - filewin::DrawYamlPane 优先显示 live 文本，否则回退读取文件并渲染只读多行框
// ============================================================================
#pragma once

#include "ui/common/Style.h"
#include <imgui.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

// ----------------------------------------------------------------------------
// YAML 预览辅助视图
// ----------------------------------------------------------------------------
// 提供文件文本读取与只读 YAML 侧边预览面板渲染工具
namespace filewin
{
    // 按 UTF-8 路径以二进制模式读取完整文件内容，失败时返回空串
    inline std::string ReadFileText(const std::string& path)
    {
        std::ifstream ifs(std::filesystem::u8path(path), std::ios::binary);
        if (!ifs.is_open())
            return std::string();
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    // 在当前窗口右侧绘制只读 YAML 预览子面板，优先展示实时文本
    inline void DrawYamlPane(const std::string& path, const std::string& live)
    {
        ImGui::SameLine();
        ImGui::BeginChild("##yaml_text", ImVec2(0, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::TextColored(UI::Color::TextMutedV4(), "YAML");
        ImGui::Separator();
        // 使用静态缓冲维持 ImGui 多行文本框底层内存，避免每帧重分配
        static std::string buffer;
        buffer = live.empty() ? ReadFileText(path) : live;
        if (buffer.empty())
            ImGui::TextDisabled("%s", TR("(empty)"));
        else
            // 向 ImGui 传入含末尾空字符的长度 size + 1 以满足只读缓冲约束
            ImGui::InputTextMultiline("##readonly", buffer.data(), buffer.size() + 1,
                ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndChild();
    }
}
