// ============================================================================
// File   : Robot-UI/src/ui/panels/PluginDetailPanel.h
// Module : UI / Panels
// Brief  : 声明插件扩展详情面板类 ExtensionDetailPanel
// Details:
//   - 声明 ExtensionDetailPanel 类，提供 SetPluginManager、Open 与 Draw 公共方法
//   - 持有 PluginManager 指针 m_PluginMgr 与当前打开的插件名称 m_Name
// ============================================================================
#pragma once

#include "core/Core.h"
#include <string>
class PluginManager;

// ----------------------------------------------------------------------------
// 扩展详情面板声明
// ----------------------------------------------------------------------------
// 扩展插件详情面板类，负责展示选中插件的元信息与控制操作
class ExtensionDetailPanel
{
public:
    ExtensionDetailPanel() = default;
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    void Open(const std::string& name);
    // 每帧绘制插件详情窗口并在窗口关闭时写回 pOpen
    void Draw(bool* pOpen);
private:
    PluginManager* m_PluginMgr = nullptr;
    std::string    m_Name;
};
