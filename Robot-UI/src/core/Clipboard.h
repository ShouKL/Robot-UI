#pragma once
// ==========================================================================
// Clipboard.h — 宿主统一的剪贴板入口
// --------------------------------------------------------------------------
// 编辑器只传 YAML 文本；系统剪贴板读写、类型字段解析都集中在这里。
// ==========================================================================
#include <string>

namespace clipboard
{
    // 写入系统剪贴板（空文本忽略）。
    void Set(const std::string& text);

    // 读取系统剪贴板；没有内容返回空串。
    std::string Get();

    // 读取 YAML 根部的 type:；没有 type 或无内容返回空串。
    std::string TypeOf(const std::string& yaml);

    // 类型是否匹配。
    bool IsType(const std::string& yaml, const char* type);

    // 读取并校验类型；类型不符返回空串。
    std::string GetTyped(const char* type);
}
