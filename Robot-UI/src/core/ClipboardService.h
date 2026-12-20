// ============================================================================
// File   : Robot-UI/src/core/ClipboardService.h
// Module : Core / Service
// Brief  : 声明支持 YAML type 字段识别与过滤的剪贴板服务接口
// Details:
//   - 在 clipboard 命名空间声明通用文本读写函数 Set 与 Get
//   - 声明 TypeOf、IsType 与 GetTyped 函数，支持按 YAML 类型标签过滤内容
// ============================================================================
#pragma once

#include <string>

// 基于 ImGui 剪贴板与 YAML type 字段的类型化剪贴板服务
namespace clipboard
{
    // ----------------------------------------------------------------------------
    // 基础剪贴板接口
    // ----------------------------------------------------------------------------
    // 将非空文本写入系统剪贴板
    void Set(const std::string& text);

    // 读取当前系统剪贴板中的文本内容
    std::string Get();

    // ----------------------------------------------------------------------------
    // YAML 类型校验接口
    // ----------------------------------------------------------------------------
    // 提取 YAML 文本顶层 type 字段，无效或非映射返回空串
    std::string TypeOf(const std::string& yaml);

    // 判断给定 YAML 文本是否属于指定的剪贴板数据类型
    bool IsType(const std::string& yaml, const char* type);

    // 读取剪贴板内容并仅当其 YAML 类型匹配时返回原文
    std::string GetTyped(const char* type);
}
