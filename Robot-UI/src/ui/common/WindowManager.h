// ============================================================================
// File   : Robot-UI/src/ui/common/WindowManager.h
// Module : UI / Common
// Brief  : 定义托管窗口管理器 WindowManager 及其停靠槽位与窗口规格结构
// Details:
//   - 定义 DockSlot 枚举（Center/Bottom/Floating）与 Spec 窗口配置结构体
//   - 声明窗口注册、显隐切换、SyncToSidebar、DrawAll 及布局重置接口
//   - 维护 std::deque<Entry> 队列及 m_CenterDockId、m_BottomDockId 停靠节点 ID
// ============================================================================
#pragma once

#include <deque>
#include <functional>
#include <imgui.h>
#include <string>

class DocumentManager;
class PluginManager;
class Sidebar;

// 管理受管 UI 窗口的注册状态、停靠布局及每帧绘制调度
class WindowManager
{
public:
    // 定义受管窗口在主停靠空间中的目标停靠槽位
    enum class DockSlot
    {
        Center,
        Bottom,
        Floating
    };

    // 描述窗口的静态标识、停靠位置、初始开关及绘制回调
    struct Spec
    {
        std::string id;
        std::string title;
        std::string imguiName;
        DockSlot    slot = DockSlot::Center;
        bool        initialOpen = false;
        bool        keepOnReset = false;
        bool        showInSidebar = true;
        std::function<void(bool* pOpen)> draw;
    };

    // ----------------------------------------------------------------------------
    // 窗口注册与状态控制
    // ----------------------------------------------------------------------------
    void Register(Spec spec);

    bool  IsOpen(const std::string& id) const;
    // 返回窗口开关状态引用以便控件直接读写，未命中则返回静态兜底值
    bool& OpenRef(const std::string& id);
    void  Open(const std::string& id, bool focus = true);
    void  Close(const std::string& id);
    void  Toggle(const std::string& id);
    void  Focus(const std::string& id);

    int   OpenCount() const;

    // ----------------------------------------------------------------------------
    // 侧边栏同步与绘制调度
    // ----------------------------------------------------------------------------
    void  SyncToSidebar(Sidebar& sidebar);

    void  DrawAll();

    // ----------------------------------------------------------------------------
    // 停靠布局重置与查询
    // ----------------------------------------------------------------------------
    void  RequestLayoutReset() { m_ResetRequested = true; }
    void  ProcessLayoutReset(DocumentManager& docs, PluginManager* plugins);

    ImGuiID CenterDockId() const { return m_CenterDockId; }
    ImGuiID BottomDockId() const { return m_BottomDockId; }

private:

    // ----------------------------------------------------------------------------
    // 内部条目与停靠状态
    // ----------------------------------------------------------------------------
    // 保存窗口配置及需跨越数帧生效的聚焦和停靠倒计时
    struct Entry
    {
        Spec spec;
        bool open = false;
        int  focusFrames = 0;
        int  dockFrames = 0;
    };

    Entry*       Find(const std::string& id);
    const Entry* Find(const std::string& id) const;
    ImGuiID      ResolveDockId(DockSlot slot) const;

    std::deque<Entry> m_Entries;
    bool              m_ResetRequested = false;
    ImGuiID           m_CenterDockId = 0;
    ImGuiID           m_BottomDockId = 0;
};
