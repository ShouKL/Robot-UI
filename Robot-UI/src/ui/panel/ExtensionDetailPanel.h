#pragma once
// ==========================================================================
// ExtensionDetailPanel.h — 扩展详情窗口（模仿 VS Code 的扩展详情页）
// --------------------------------------------------------------------------
// 由侧栏扩展列表点击打开：左侧"细节"，右侧"安装/元数据"，
// 顶部大图标 + 名称 + 发布者 + 操作按钮（启用/禁用、重新加载）。
// ==========================================================================
#include "..\..\core\Core.h"
#include <string>
class PluginManager;
class ExtensionDetailPanel
{
public:
    ExtensionDetailPanel() = default;
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    // 打开某个插件的详情
    void Open(const std::string& name);
    void Draw(bool* pOpen);
private:
    PluginManager* m_PluginMgr = nullptr;
    std::string    m_Name;
};