#pragma once
// ==========================================================================
// EnvironmentCheck — 启动环境诊断（只写日志；仅 blocking 项提示）
// ==========================================================================
#include <string>
#include <vector>

namespace envcheck
{
    enum class Level { Info, Warning, Error };

    struct Item
    {
        std::string id;
        std::string title;
        Level level = Level::Info;
        bool blocking = false;
        std::string detail;
        std::string hint;
    };

    struct Report
    {
        std::vector<Item> items;
        bool HasBlocking() const;
        int Count(Level level) const;
    };

    // workspaceRoot: 工程目录；kernelPath: .kernel 路径（可空）
    Report Run(const std::string& workspaceRoot, const std::string& kernelPath);
}
