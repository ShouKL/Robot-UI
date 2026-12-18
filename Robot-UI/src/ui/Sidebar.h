#pragma once
// ==========================================================================
// Sidebar.h — VS Code 风格左侧固定栏（活动栏 + 面板）
// --------------------------------------------------------------------------
// [rail 48px] | [content]
// 图标 1 资源管理器 → 工作区文件树
// 图标 2 扩展       → 已安装插件列表
// 图标 3 Robot Status → 切换 Robot Status 窗口
// 图标优先用 asset/picture/icons/{explorer,extensions,robot_status}.png；
// 文件不存在时用内嵌的 Codicons SVG 路径绘制（任意 DPI 清晰）。
// ==========================================================================
#include "..\core\Core.h"
#include "..\model\Project.h"
#include <filesystem>
#include <functional>
#include <vector>
#include <memory>
#include <string>
#include <vector>
class PluginManager;
namespace Walnut { class Image; }
class WorkspaceModel;

class Sidebar
{
public:
    enum class View { Explorer, Extensions, RobotStatus, Windows };
    // 固定栏尺寸：DockSpace 会左移同样的宽度，栏与菜单栏同层
    static constexpr float RailWidth = 56.0f;
    static constexpr float ContentWidth = 220.0f;
    static constexpr float MinContentWidth = 160.0f;
    static constexpr float MaxContentWidth = 520.0f;
    static constexpr float TotalWidth = RailWidth + ContentWidth;
    // 收起时只剩活动栏，宿主据此动态设置 DockSpace 左侧占位
    float VisibleWidth() const { return RailWidth + (m_Collapsed ? 0.0f : m_Width); }
    Sidebar();
    ~Sidebar();
    Sidebar(const Sidebar&) = delete;
    Sidebar& operator=(const Sidebar&) = delete;
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }
    // 把宿主面板登记到「窗口」页
    void AddManagedWindow(const std::string& label, bool* open);
    // 资源管理器里点中的文件（绝对路径，空 = 无）
    const std::string& SelectedFile() const { return m_SelectedFile; }
    bool ConsumeFileOpen();   // 取一次「刚被点击」
    // 袋子内容存在 .kernel 里，由宿主把 vector 指针交给侧栏
    // 点击扩展列表项时回调（由外层打开详情窗口）
    void SetOpenDetail(std::function<void(const std::string&)> fn) { m_OpenDetail = std::move(fn); }
    // 资源管理器里单击链路 → 设为当前链路（由外层写回 .rbt）
    // 双击链路节点时该做的事（打开图编辑器），交给外层
    void SetOnOpenLink(const std::string& link, const std::string& graphPath);
    // Robot Status 的内容由外层提供（Sidebar 只负责放进固定栏里画）
    void SetRobotStatusDrawer(std::function<void()> fn) { m_RobotStatusDrawer = std::move(fn); }
    // 资源管理器改了 .rbt（新建/切换图、增删协议输入图传）后通知宿主重载
    void SetOnWorkspaceChanged(std::function<void()> fn) { m_OnWorkspaceChanged = std::move(fn); }
    // 切换当前面板（快捷键用）
    void ShowView(View view) { m_View = view; m_Collapsed = false; }
    // 指向工作区入口 .rbt；空串表示未打开工作区
    void SetWorkspaceRoot(const std::string& entryPath);
    void SetWorkspaceModel(WorkspaceModel* model) { m_Model = model; }
    // 工作区文件内容变了，但根目录不变：只刷新模型，不重置目录树/滚动位置
    void RefreshProjectModel();
    // 退出前显式释放 Vulkan 图标，避免设备先于纹理销毁
    void ReleaseIcons();
    // 三个图标都是「切换面板」，没有独立窗口
    void Draw(bool* pOpen);
private:
    void DrawRail(float railWidth);
    void DrawExplorer();
    void DrawProjectTree();     // 新工程结构（.rbt 声明包含关系）
    void DrawFolderTree();      // 旧结构 / 普通文件夹（按目录扫描）
    void ReloadProject();
    void DrawFileNode(const std::filesystem::path& f);
    void DrawExtensions();
    void DrawWindowsPage();
    // kind: 0=资源管理器 1=扩展 2=Robot Status
    void DrawIcon(int kind, bool active, float size);
    // 小图标按钮（返回是否被点击）
    bool IconButton(const char* id, Walnut::Image* icon, float size,
        const char* tooltip, ImU32 tint);
    void LoadIcons();
    // 当前总宽度：收起时只剩活动栏
    float CurrentWidth() const { return m_Collapsed ? RailWidth : RailWidth + m_Width; }
    View           m_View = View::Explorer;
    bool           m_Collapsed = false;   // 再次点击当前图标即收起内容
    bool           m_WasCollapsed = false;
    float          m_Width = ContentWidth; // 用户拖出来的内容宽度
    std::string    m_Root;
    // 新工程结构（.rbt + *.logic/*.protocol/*.input/*.stream）
    WorkspaceModel* m_Model = nullptr;
    bool           m_ProjectMode = false;
    struct ManagedWindow { std::string label; bool* open; };
    std::vector<ManagedWindow> m_Managed;
    std::string    m_SelectedFile;
    bool           m_FileOpenPending = false;
    bool        m_PendingReload = false;     // 刷新/删除等直接磁盘变化：本帧末尾重载
    std::string m_DeleteAbs;                 // 待确认删除的文件（绝对路径）
    bool        m_DeleteConfirm = false;
    std::string m_RenameAbs;                 // 正在重命名的文件（绝对路径）
    char        m_RenameBuf[128] = {};
    bool        m_RenameFocus = false;
    void DrawRenameInput(const char* id);
    void CommitRename();
    void SaveWorkspaceManifest();
    std::string    m_SelectedExt;   // 扩展页里当前选中的插件（内联详情）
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
