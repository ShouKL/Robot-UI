// ============================================================================
// File   : Robot-UI/src/app/EnvironmentCheck.h
// Module : App / Diagnostics
// Brief  : 声明启动环境诊断的等级枚举、检查项结构、报告结构与执行入口
// Details:
//   - 在 envcheck 命名空间定义 Level 枚举与包含阻塞标记、详情及提示的 Item 结构体
//   - 声明汇总检查项的 Report 结构体（含 HasBlocking 与 Count）及 Run 入口函数
// ============================================================================
#pragma once

#include <string>
#include <vector>

// 启动前环境自检模块，负责汇总系统组件与工程就绪状态
namespace envcheck
{
    // 诊断条目严重级别，Error 配合 blocking 可阻止流程继续
    enum class Level { Info, Warning, Error };

    // 单条环境检查结果，包含标识、级别、阻断标志及修复建议
    struct Item
    {
        std::string id;
        std::string title;
        Level level = Level::Info;
        bool blocking = false;
        std::string detail;
        std::string hint;
    };

    // 环境自检汇总报告，聚合检查条目并提供阻断与计数查询
    struct Report
    {
        std::vector<Item> items;
        bool HasBlocking() const;
        int Count(Level level) const;
    };

    // ----------------------------------------------------------------------------
    // 诊断执行接口
    // ----------------------------------------------------------------------------
    // 对指定工作区根目录与 kernel 文件执行全量环境诊断
    Report Run(const std::string& workspaceRoot, const std::string& kernelPath);
}
