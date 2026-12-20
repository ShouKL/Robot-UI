// ============================================================================
// File   : Robot-UI/src/ui/panels/SidebarPanel.h
// Module : UI / Panels
// Brief  : 声明 Sidebar 侧边栏类及其四视图枚举、布局常量与外部回调接口
// Details:
//   - 定义 View 四视图枚举及 RailWidth、ContentWidth 等静态布局常量
//   - 声明 Draw、ShowView、SetWorkspaceRoot 与 AddManagedWindow 接口
//   - 持有 WorkspaceModel、PluginManager 指针及文件树重命名/删除状态成员
// ============================================================================
#pragma once

#include "core/Core.h"
#include "model/ProjectModel.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>
class PluginManager;
namespace Walnut { class Image; }
class WorkspaceModel;

// ----------------------------------------------------------------------------
// 侧边栏面板类声明
// ----------------------------------------------------------------------------
// 管理左侧活动栏及资源管理器、扩展、机器人状态与窗口管理子视图
class Sidebar
{
public:
    // 定义侧边栏支持切换的四个功能子视图类型
    enum class View { Explorer, Extensions, RobotStatus, Windows };

    // ----------------------------------------------------------------------------
    // 视图常量与生命周期接口
    // ----------------------------------------------------------------------------
    static constexpr float RailWidth = 56.0f;
    static constexpr float ContentWidth = 220.0f;
    static constexpr float MinContentWidth = 160.0f;
    static constexpr float MaxContentWidth = 520.0f;
    static constexpr float TotalWidth = RailWidth + ContentWidth;
    float VisibleWidth() const { return RailWidth + (m_Collapsed ? 0.0f : m_Width); }
    Sidebar();
    ~Sidebar();
    Sidebar(const Sidebar&) = delete;
    Sidebar& operator=(const Sidebar&) = delete;
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    // 向窗口管理页注册受外部布尔指针控制的内置面板
    void AddManagedWindow(const std::string& label, bool* open);
    const std::string& SelectedFile() const { return m_SelectedFile; }
    // 获取并清除待打开文件的单次触发标记
    bool ConsumeFileOpen();
    void SetOpenDetail(std::function<void(const std::string&)> fn) { m_OpenDetail = std::move(fn); }
    void SetRobotStatusDrawer(std::function<void()> fn) { m_RobotStatusDrawer = std::move(fn); }
    void SetOnWorkspaceChanged(std::function<void()> fn) { m_OnWorkspaceChanged = std::move(fn); }
    void ShowView(View view) { m_View = view; m_Collapsed = false; }
    // 设置工作区根目录并重新加载项目模型
    void SetWorkspaceRoot(const std::string& entryPath);
    void SetWorkspaceModel(WorkspaceModel* model) { m_Model = model; }
    void RefreshProjectModel();
    // 释放持有的侧边栏图标 GPU 资源
    void ReleaseIcons();
    // 每帧绘制侧边栏主体及当前选中的内容视图
    void Draw(bool* pOpen);
private:

    // ----------------------------------------------------------------------------
    // 内部视图绘制与辅助方法
    // ----------------------------------------------------------------------------
    void DrawRail(float railWidth);
    void DrawExplorer();
    void DrawProjectTree();
    void DrawFolderTree();
    void ReloadProject();
    void DrawExtensions();
    void DrawWindowsPage();
    void DrawIcon(int kind, bool active, float size);
    bool IconButton(const char* id, Walnut::Image* icon, float size,
        const char* tooltip, ImU32 tint);
    void LoadIcons();

    // ----------------------------------------------------------------------------
    // 视图状态与工作区数据成员
    // ----------------------------------------------------------------------------
    View           m_View = View::Explorer;
    bool           m_Collapsed = false;
    bool           m_WasCollapsed = false;
    float          m_Width = ContentWidth;
    std::string    m_Root;
    WorkspaceModel* m_Model = nullptr;
    bool           m_ProjectMode = false;
    // 记录受管窗口的显示名称及其控制开关指针
    struct ManagedWindow { std::string label; bool* open; };
    std::vector<ManagedWindow> m_Managed;
    std::string    m_SelectedFile;
    bool           m_FileOpenPending = false;
    bool        m_PendingReload = false;
    std::string m_DeleteAbs;
    bool        m_DeleteConfirm = false;
    std::string m_RenameAbs;
    char        m_RenameBuf[128] = {};
    bool        m_RenameFocus = false;

    // ----------------------------------------------------------------------------
    // 重命名交互与回调及图标成员
    // ----------------------------------------------------------------------------
    void DrawRenameInput(const char* id);
    void CommitRename();
    void SaveWorkspaceManifest();
    std::string    m_SelectedExt;
    PluginManager* m_PluginMgr = nullptr;
    std::function<void(const std::string&)> m_OpenDetail;
    std::function<void()>                    m_RobotStatusDrawer;
    std::function<void()>                    m_OnWorkspaceChanged;
    std::unique_ptr<Walnut::Image> m_IconExplorer;
    std::unique_ptr<Walnut::Image> m_IconExtensions;
    std::unique_ptr<Walnut::Image> m_IconRobot;
    std::unique_ptr<Walnut::Image> m_IconRefresh;
    std::unique_ptr<Walnut::Image> m_IconGear;
};
