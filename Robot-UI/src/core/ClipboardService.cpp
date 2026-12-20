// ============================================================================
// File   : Robot-UI/src/core/ClipboardService.cpp
// Module : Core / Service
// Brief  : 基于 ImGui 剪贴板与 YAML 解析实现类型化剪贴板读写功能
// Details:
//   - 封装 ImGui::SetClipboardText 与 GetClipboardText 实现文本写入与读取
//   - 通过 YAML::Load 解析节点 type 字段，实现 TypeOf、IsType 与 GetTyped 类型校验
// ============================================================================
#include "core/ClipboardService.h"
#include "imgui.h"
#include <yaml-cpp/yaml.h>

namespace clipboard
{
    // ----------------------------------------------------------------------------
    // 剪贴板文本读写实现
    // ----------------------------------------------------------------------------
    // 将非空文本写入 ImGui 系统剪贴板，空串不触发写入
    void Set(const std::string& text)
    {
        if (!text.empty())
            ImGui::SetClipboardText(text.c_str());
    }

    // 从 ImGui 剪贴板读取文本，指针为空或内容为空时返回空串
    std::string Get()
    {
        const char* text = ImGui::GetClipboardText();
        return (text && *text) ? std::string(text) : std::string();
    }

    // ----------------------------------------------------------------------------
    // 类型化 YAML 负载解析
    // ----------------------------------------------------------------------------
    // 解析 YAML 文本顶层 type 字段并返回其数据类型名
    std::string TypeOf(const std::string& yaml)
    {
        if (yaml.empty())
            return {};
        // 剪贴板可能含非 YAML 任意文本，捕获所有解析异常返回空串
        try
        {
            const YAML::Node root = YAML::Load(yaml);
            return root.IsMap() && root["type"] ? root["type"].as<std::string>() : std::string();
        }
        catch (...) { return {}; }
    }

    // 校验给定 YAML 字符串的 type 字段是否匹配目标类型
    bool IsType(const std::string& yaml, const char* type)
    {
        return type && *type && TypeOf(yaml) == type;
    }

    // 读取当前剪贴板并仅在符合指定 YAML 类型时返回其文本
    std::string GetTyped(const char* type)
    {
        const std::string text = Get();
        if (text.empty() || !type || !*type)
            return {};
        return TypeOf(text) == type ? text : std::string();
    }
}
