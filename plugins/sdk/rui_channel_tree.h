// ============================================================================
// File   : plugins/sdk/rui_channel_tree.h
// Module : Plugin / SDK
// Brief  : 提供通道路径树形结构构建工具与配套 ImGui 矢量小图标按钮组件
// Details:
//   - 定义 ChannelTreeNode 及路径切分/分类工具函数，BuildChannelTree 根据系统数量自适应建树
//   - 在 rui::ui 下定义 SubIcon 枚举、DrawSubIcon 与 SubIconButton，绘制加减号、复选框及字段矢量图标
// ============================================================================
#pragma once

#include <imgui.h>
#include "rui_ui.h"

#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace rui
{

// ----------------------------------------------------------------------------
// 通道树数据结构与构建工具
// ----------------------------------------------------------------------------
// 通道层级树节点，保存显示标签、完整路径与直属通道列表
struct ChannelTreeNode
{
    std::string label;
    std::string path;
    std::map<std::string, ChannelTreeNode> children;
    std::vector<std::string> channels;
};

// 提取通道 ID 末级斜杠后的叶子名称，无斜杠时返回原串
inline std::string ChannelLeafLabel(const std::string& id)
{
    const size_t pos = id.find_last_of('/');
    return pos == std::string::npos ? id : id.substr(pos + 1);
}

// 按斜杠拆分通道路径为分段列表，保留空段以兼容末尾斜杠
inline std::vector<std::string> SplitChannelPath(const std::string& id)
{
    std::vector<std::string> segments;
    size_t start = 0;
    while (start <= id.size())
    {
        const size_t slash = id.find('/', start);
        const size_t end = slash == std::string::npos ? id.size() : slash;
        segments.push_back(id.substr(start, end - start));
        if (slash == std::string::npos)
            break;
        start = slash + 1;
    }
    return segments;
}

// 判断路径段是否属于内置的已知通道分类标识
inline bool IsKnownChannelCategory(const std::string& category)
{
    return category == "protocol" || category == "graph" ||
           category == "input"    || category == "link"  ||
           category == "stream"   || category == "video" ||
           category == "perf"     || category == "robot" ||
           category == "plugin";
}

// 将分类标识转为标准显示名，未知非空分类首字母大写
inline std::string ChannelCategoryName(const std::string& category)
{
    if (category == "protocol") return "Protocol";
    if (category == "graph")    return "Logic";
    if (category == "input")    return "Input";
    if (category == "link")     return "Link";
    if (category == "stream")   return "Stream";
    if (category == "video")    return "Video";
    if (category == "perf")     return "Perf";
    if (category == "robot")    return "Robot";
    if (category == "plugin")   return "Plugin";
    if (category.empty())       return "Other";
    std::string name = category;
    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

// 按完整 path 在同级节点映射中查找或新建树节点
inline ChannelTreeNode& EnsureChannelTreeNode(std::map<std::string, ChannelTreeNode>& siblings,
                                              const std::string& label,
                                              const std::string& path)
{
    auto it = siblings.find(path);
    if (it == siblings.end())
    {
        ChannelTreeNode node;
        node.label = label;
        node.path = path;
        it = siblings.emplace(path, std::move(node)).first;
    }
    return it->second;
}

// 将扁平通道 ID 集合构建为按分类或系统分组的层级树
inline std::map<std::string, ChannelTreeNode> BuildChannelTree(
    const std::vector<std::string>& ids,
    const std::function<bool(const std::string&)>& isCategory = IsKnownChannelCategory,
    const std::function<std::string(const std::string&)>& categoryName = ChannelCategoryName,
    bool handlePluginRoot = true)
{
    std::map<std::string, ChannelTreeNode> roots;
    std::set<std::string> systems;
    for (const auto& id : ids)
    {
        const auto segs = SplitChannelPath(id);
        if (segs.size() >= 2 && (!handlePluginRoot || segs[0] != "plugin") && isCategory(segs[1]))
            systems.insert(segs[0]);
    }
    // 有效系统前缀不超过一个时切换为分类优先，避免冗余顶层
    const bool categoryFirst = systems.size() <= 1;

    for (const auto& id : ids)
    {
        const auto segs = SplitChannelPath(id);
        if (segs.empty())
            continue;

        std::string rootLabel;
        std::string rootPath;
        size_t restStart = 1;
        // 分类优先模式下将 plugin 根或二段已知分类提升为根节点
        if (categoryFirst)
        {
            if (handlePluginRoot && segs[0] == "plugin")
            {
                rootLabel = "Plugin";
                rootPath = "plugin";
                restStart = 1;
            }
            else if (segs.size() >= 2 && isCategory(segs[1]))
            {
                rootLabel = categoryName(segs[1]);
                rootPath = segs[0] + "/" + segs[1];
                restStart = 2;
            }
            else
            {
                rootLabel = isCategory(segs[0]) ? categoryName(segs[0]) : segs[0];
                rootPath = segs[0];
                restStart = 1;
            }
        }
        else
        {
            rootLabel = (handlePluginRoot && segs[0] == "plugin") ? std::string("Plugin") : segs[0];
            rootPath = segs[0];
            restStart = 1;
        }

        ChannelTreeNode& root = EnsureChannelTreeNode(roots, rootLabel, rootPath);
        if (segs.size() <= restStart)
        {
            root.channels.push_back(id);
            continue;
        }

        ChannelTreeNode* node = &root;
        std::string path = rootPath;
        for (size_t i = restStart; i + 1 < segs.size(); ++i)
        {
            path += "/" + segs[i];
            std::string label = segs[i];
            // 系统优先模式下将第二段已知分类转换为规范显示名
            if (!categoryFirst && i == 1 && isCategory(segs[i]))
                label = categoryName(segs[i]);
            node = &EnsureChannelTreeNode(node->children, label, path);
        }
        node->channels.push_back(id);
    }
    return roots;
}

// ----------------------------------------------------------------------------
// ImGui 矢量图标与按钮微件
// ----------------------------------------------------------------------------
namespace ui
{

// 通道树节点折叠与复选状态使用的矢量小图标枚举
enum SubIcon { SI_PLUS, SI_MINUS, SI_BOX, SI_BOX_ON, SI_BOX_PART, SI_FIELD };

// 通过 ImDrawList 在指定中心与尺寸处绘制矢量小图标
inline void DrawSubIcon(ImDrawList* dl, SubIcon k, ImVec2 c, float s, ImU32 col)
{
    const float x = c.x, y = c.y, r = s * 0.5f;
    switch (k)
    {
    case SI_PLUS:
        dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
        dl->AddLine(ImVec2(x, y - r * 0.55f), ImVec2(x, y + r * 0.55f), col, 1.8f);
        break;
    case SI_MINUS:
        dl->AddLine(ImVec2(x - r * 0.55f, y), ImVec2(x + r * 0.55f, y), col, 1.8f);
        break;
    case SI_BOX:
        dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
        break;
    case SI_BOX_ON:
        dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
        dl->AddLine(ImVec2(x - r * 0.32f, y), ImVec2(x - r * 0.05f, y + r * 0.32f), col, 1.7f);
        dl->AddLine(ImVec2(x - r * 0.05f, y + r * 0.32f), ImVec2(x + r * 0.42f, y - r * 0.32f), col, 1.7f);
        break;
    case SI_BOX_PART:
        dl->AddRect(ImVec2(x - r * 0.6f, y - r * 0.6f), ImVec2(x + r * 0.6f, y + r * 0.6f), col, 1.0f, 0, 1.3f);
        dl->AddLine(ImVec2(x - r * 0.3f, y), ImVec2(x + r * 0.3f, y), col, 1.7f);
        break;
    case SI_FIELD:
        for (int i = -1; i <= 1; ++i)
        {
            dl->AddCircleFilled(ImVec2(x - r * 0.62f, y + i * r * 0.55f), r * 0.13f, col);
            dl->AddLine(ImVec2(x - r * 0.34f, y + i * r * 0.55f), ImVec2(x + r * 0.68f, y + i * r * 0.55f), col, 1.4f);
        }
        break;
    }
}

// 绘制带激活态、悬停高亮和提示信息的无边框矢量图标按钮
inline bool SubIconButton(const char* id, SubIcon icon, const char* tip, bool active = false, float size = 18.0f)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    // 先以 InvisibleButton 占位并捕获交互，再绘制自定义背景与图标
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(size, size));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool hover = ImGui::IsItemHovered();
    if (active)
        dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), Color::AccentSoft(), 4.0f);
    else if (hover)
        dl->AddRectFilled(p, ImVec2(p.x + size, p.y + size), Color::Highlight(), 4.0f);
    const ImU32 col = (active || hover) ? Color::Text() : Color::TextMuted();
    DrawSubIcon(dl, icon, ImVec2(p.x + size * 0.5f, p.y + size * 0.5f), 14.0f, col);
    if (tip && hover)
        ImGui::SetTooltip("%s", tip);
    return pressed;
}

}
}
