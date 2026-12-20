// ============================================================================
// File   : Robot-UI/src/ui/panels/SettingsPanel.h
// Module : UI / Panels
// Brief  : 声明继承 EditDraftBase 的 OptionPanel 设置面板类及其状态接口
// Details:
//   - OptionPanel 继承 EditDraftBase，覆写草稿编辑生命周期接口
//   - 提供 DrawOptionPanel、CancelShortcutCapture 与快捷键状态查询
//   - 持有 ShortcutManager 指针、m_Autosave 指针与 m_IconGeneral 图标
// ============================================================================
#pragma once

#include "core/Core.h"
#include "core/ShortcutService.h"
#include "ui/common/Icons.h"
#include <memory>
#include "document/EditDraftBase.h"
// 选项设置面板，继承 EditDraftBase 管理快捷键与常规配置界面
class OptionPanel : public EditDraftBase
{
public:

    // ----------------------------------------------------------------------------
    // 生命周期与草稿控制
    // ----------------------------------------------------------------------------
    OptionPanel();
    ~OptionPanel();
    void BeginEdit() override;
    void ApplyEdit() override;
    void CancelEdit() override;

    // ----------------------------------------------------------------------------
    // 界面绘制与状态控制
    // ----------------------------------------------------------------------------
    // 渲染选项设置主窗口，含侧栏导航、分页详情及应用关闭按钮
    void DrawOptionPanel(bool* p_open);
    ShortcutManager* GetShortcutManager() { return m_ShortcutMgr; }
    void SetAutosavePtr(bool* p) { m_Autosave = p; }
    void SetShortcutManager(ShortcutManager* sm) { m_ShortcutMgr = sm; }
    // 中止当前快捷键录制并通知 ShortcutManager 退出捕获态
    void CancelShortcutCapture();
    // 释放面板持有的 GPU 图标资源，供图形设备重建前清理
    void ReleaseIcons();
    bool IsShortcutPage() const { return m_SelectedId == 0; }
    bool IsWindowFocused() const { return m_WindowFocused; }
    bool IsCapturingShortcut() const { return m_RebindingAction >= 0; }
    void SelectSection(int sectionId) { m_SelectedId = sectionId; }

// ----------------------------------------------------------------------------
// 内部渲染与状态成员
// ----------------------------------------------------------------------------
private:
    void TakeSnapshots();
    // 渲染快捷键列表分页并处理按键绑定捕获与冲突提示
    void DrawShortcutsPanel();
    // 渲染常规配置分页及自动保存选项
    void DrawGeneralPanel();
    ShortcutManager* m_ShortcutMgr = nullptr;
    bool* m_Autosave = nullptr;
    std::unique_ptr<Walnut::Image> m_IconGeneral;
    int  m_SelectedId = 0;
    int  m_RebindingAction = -1;
    bool m_RebindingWaitingRelease = true;
    bool m_WindowFocused = false;
};
