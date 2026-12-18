// ==========================================================================
// OptionPanel.h — 选项面板
// ==========================================================================
#pragma once
#include "..\..\core\Core.h"
#include "..\..\core\Shortcut.h"
#include "..\Icons.h"
#include <memory>
#include "..\..\core\EditDraftBase.h"
class OptionPanel : public EditDraftBase
{
public:
    OptionPanel();
    ~OptionPanel();
    void BeginEdit() override;
    void ApplyEdit() override;
    void CancelEdit() override;
    void DrawOptionPanel(bool* p_open);
    // ---- 供 Robot_UI_Layer 注入 ShortcutManager 引用 ----
    ShortcutManager* GetShortcutManager() { return m_ShortcutMgr; }
    // 自动保存（由 Robot_UI 注入 UIState 字段）
    void SetAutosavePtr(bool* p) { m_Autosave = p; }
    void SetShortcutManager(ShortcutManager* sm) { m_ShortcutMgr = sm; }
    // 取消正在录制的快捷键，并恢复全局快捷键路由
    void CancelShortcutCapture();
    // 退出前显式释放 Vulkan 图标
    void ReleaseIcons();
    // 当前是否停留在快捷键页（此页面打开期间全局快捷键应暂停）
    bool IsShortcutPage() const { return m_SelectedId == 0; }
    bool IsWindowFocused() const { return m_WindowFocused; }
    bool IsCapturingShortcut() const { return m_RebindingAction >= 0; }
    // ---- 旧路径连接重试（不再在 Option 暴露） ----
private:
    void TakeSnapshots();
    void DrawShortcutsPanel();
    void DrawGeneralPanel();
    ShortcutManager* m_ShortcutMgr = nullptr;
    bool* m_Autosave = nullptr;
    std::unique_ptr<Walnut::Image> m_IconGeneral;
    int  m_SelectedId = 0;  // 0=快捷键, 1=常规
    int  m_RebindingAction = -1;         // 当前正在重绑定的动作 ID，-1 表示无
    bool m_RebindingWaitingRelease = true; // 等待所有按键释放后再开始捕获
    bool m_WindowFocused = false;
    // 连接重试已并入链路配置（.protocol 的 connect_retry），面板不再暴露
};
