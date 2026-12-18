#pragma once
// ==========================================================================
// App.h — 应用层：窗口、菜单、面板装配、工程加载/保存
// ==========================================================================
#include "..\core\Core.h"
#include "..\core\DocumentEvent.h"
#include "..\core\RuntimeManager.h"
#include "..\core\WorkspaceService.h"
#include "..\core\DocumentManager.h"
#include "..\core\ServiceManager.h"
#include "..\model\WorkspaceModel.h"
#include "Walnut/Layer.h"
#include "..\core\Shortcut.h"
#include "..\io\Config.h"
#include "..\graph\VideoGraph.h"
#include "..\model\Stream.h"
#include "..\runtime\GraphInput.h"
#include <future>
// ---- 只用于 unique_ptr 成员的类型：前向声明即可，避免改一个面板就重编整个工程 ----
class OptionPanel;
class ConfigManagers;
class RobotStateView;
class RuntimePanel;
class MonitorWallPanel;
class FileManager;
class TerminalPanel;
class PluginManager;
class ExtensionDetailPanel;
class Sidebar;
class VideoRuntime;
class ProtocolEditorPanel;
class LogicEditorPanel;
class AssetEditorPanel;
class RbtEditorPanel;
namespace Walnut { class Image; }
class Robot_UI_Layer : public Walnut::Layer
{
public:
    Robot_UI_Layer();
    ~Robot_UI_Layer();
    // ---- Walnut 生命周期 ----
    virtual void OnUIRender() override;
    // ---- 窗口显示控制 ----
    void ShowOption() { m_OptionOpen = true; }
    void ShowAbout() { m_AboutOpen = true; }
    
    void RequestLayoutReset() { m_LayoutResetRequested = true; }
    void AskResetLayout() { m_ResetConfirm = true; }
    void OpenLogFolder();
    bool* GetToolboxOpenPtr() { return &m_ToolboxOpen; }
    void ShowRobotStatus() { m_RobotStatusOpen = true; }
    void ShowTerminal() { m_TerminalOpen = true; }
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);
    void OnVideoRenamed(const std::string& oldName, const std::string& newName);
    void PrewarmGraphPanels(const std::string& dir);
    void ToggleSimulate();
    void ToggleVideoRun();
    void SetAllYamlVisible(bool show);
    void ExecuteUiAction(int action);
    void ProcessPendingUiActions();
    bool IsYamlVisible() const { return m_Docs.ShowYaml(); }
    bool IsSimulatingAny() const;
    bool IsFlowRunning() const;
    // ---- 窗口状态访问 ----
    bool& GetShowRobotStatus() { return m_RobotStatusOpen; }
    bool& GetShowTerminal() { return m_TerminalOpen; }
    bool& GetShowMonitorWall() { return m_MonitorWallOpen; }
    bool& GetShowExtensionDetail() { return m_ExtensionDetailOpen; }
    TerminalPanel* GetTerminalPanel() { return m_TerminalPanel.get(); }
    PluginManager* GetPluginManager() { return m_PluginMgr.get(); }
    void               OpenProtocolEditor(const std::string& path);
    void               OpenProjectProtocol(const std::string& projectPath);
    void               OpenProjectFile(const std::string& file);   // 按后缀路由到可视化编辑器
    const std::string& GetRobotPath() const;
    const std::string& LastMigrationReport() const { return m_MigrationReport; }
    // ---- 文件管理器访问 ----
    FileManager* GetFileManager() { return m_FileManager.get(); }
    // ---- 快捷键管理 ----
    ShortcutManager& GetShortcutManager() { return m_ShortcutManager; }
    // ---- 文件操作（供菜单调用） ----
    void FileNew();
    void FileOpen();
    void FileSave();
    void FileSaveAs();
    // 打开过的文件窗口之间的前进/后退
    bool CanGoBack() const;
    bool CanGoForward() const;
    void GoBack();
    void GoForward();
    // 标题栏工具栏图标纹理（退出前必须释放）
    void ReleaseTitlebarIcons();
    Walnut::Image* ToolbarIcon(int kind);   // 0=back 1=fwd 2=open 3=save 4=undo 5=redo
    // 撤销 / 重做（当前活动编辑器；目前图编辑器支持）
    bool CanUndo() const;
    bool CanRedo() const;
    void Undo();
    void Redo();
    void LoadRobotFile(const std::string& path);
    void OpenWorkspace(const std::string& path) { m_Workspace.Open(path); }
    void CloseWorkspace();   // 菜单中直接加载最近文件
    void CloseWorkspaceRequest() { m_Workspace.Close(); }
    // 配置（.rbt/.logic/.protocol/.input/.stream）变了：停驱动 → 重载 → 重连
    void ReloadWorkspace();
    // 文件被删除/改名后，关掉还开着的编辑器标签页
    void CloseMissingFilePanels();
    // 保存事件按影响域应用：协议/输入只重载 drive，视频/流只重载视频
    void ApplyDocumentChanges(const std::vector<DocumentChange>& changes);
    void StartAsyncReload(const std::string& path, bool reloadVideo = false);
    void TickAsyncReload();
    void ApplyPendingDocumentChanges();
    size_t PendingDocumentChangeCount() const { return m_PendingDocChanges.size(); }
    void ReloadRuntimeConfig();
    void ReloadVideoResources();
    // ---- 工程级视频图（R6）：不依赖编辑器窗口 ----
    void StartVideoGraph();
    // 编辑器预览和工程 Flow 共用同一个 VideoRuntime
    bool StartVideoGraphFrom(const VideoGraph& graph,
        const std::map<std::string, LiveStream>& streams,
        std::vector<std::string>& errors);
    void StopVideoGraph();
    bool IsVideoGraphRunning() const;
    // ---- 机器人配置集合（一套 = robot + gamepad + graph，仅旧格式工程用） ----
private:
    void ConfigureVideoEditor(VideoEditorPanel* panel);
    // 启动/保存后让 m_VideoGraph 与“当前 .video”一致：
    // 打开中的编辑器内存图优先（自动保存有 0.6s 防抖，磁盘可能还是旧图），
    // 没有打开的编辑器时重新读磁盘。读失败会清空 m_VideoGraph。
    bool RefreshVideoGraphFromSource();
    // 启动前按图里引用的 stream 名重读 .stream：否则一直用打开工程时的参数缓存
    void RefreshVideoStreams();
    // 图里某个 stream 名对应的 .stream 文件（优先 .rbt 映射，否则同目录 <名字>.stream）
    std::string VideoStreamFileFor(const std::string& name) const;
    bool IsProjectVideoPath(const std::string& path) const;
    // .video 保存完成：图变了就停掉旧管线并按新图重启，监视墙不会继续显示旧预览
    void OnVideoDocumentSaved(const std::string& path);
    // .stream 保存完成：参数变了就刷新缓存；正在联机运行时按新参数重启视频图
    void OnStreamDocumentSaved(const std::string& path);
    bool SaveRobotFile(const std::string& path);
    void SyncWorkspaceDir();
    void LoadKernelFile(const std::string& path);
    void SaveKernelFile(const std::string& path);
    void ApplyUIState(const UIState& st);
    UIState m_UiState;   // 当前内核 UI 状态（含侧栏袋子）
    void InputRoutine();
    // 新工程结构（.rbt + *.logic/*.protocol/...）：只用于侧栏树，不参与旧写盘
    std::string              m_NewProjectPath;
    std::string              m_VideoGraphPath;   // 当前工程的 .video（R3 只加载/校验）
    VideoGraph               m_VideoGraph;       // 当前 .video 的数据（工程级运行用）
    std::map<std::string, LiveStream> m_VideoStreams;   // 工程里声明的 .stream（按名字）
    std::unique_ptr<VideoRuntime>     m_VideoRuntime;   // 工程级视频运行时
    std::string m_RunningVideoGraph;   // 正在跑的图（ToText），用于判断保存后要不要重启管线
    std::string m_RunningVideoStreams; // 正在跑的 .stream 参数指纹，用于判断保存后要不要重启
    std::unique_ptr<Walnut::Image> m_TbBack, m_TbForward, m_TbSave, m_TbUndo, m_TbRedo, m_TbOpen, m_TbNew;
    std::unique_ptr<Walnut::Image> m_TbSimulate, m_TbPlay, m_TbStop, m_TbCode;

    // 窗口开关状态
    bool m_AboutOpen;
    bool m_ShowPerfInfo = false;
    bool m_LayoutResetRequested = false;
    bool m_LayoutRebuildPending = false;
    bool m_ResetConfirm = false;
    bool m_YamlViewOpen = false;   // 配置查看器
std::vector<int> m_PendingUiActions;  // 图求值中触发的 UI 动作，下一帧执行
    bool m_ToolboxOpen = false;      // 盒子是否启用
    bool m_ToolboxVisible = true;
    bool m_OptionOpen;
    bool m_RobotStatusOpen = false;
    bool m_MonitorWallOpen = false;
    bool m_TerminalOpen = false;   // shared: Terminal + Output in one panel
    bool m_ExtensionDetailOpen = false;   // 扩展详情窗口
    // 子系统
    std::unique_ptr<OptionPanel>       m_OptionPanel;
    std::unique_ptr<ConfigManagers> m_ConfigManagers;
    std::unique_ptr<RobotStateView>    m_RobotState;
    std::unique_ptr<RuntimePanel>      m_RuntimePanel;
    std::unique_ptr<MonitorWallPanel>       m_MonitorWall;
    std::unique_ptr<FileManager>       m_FileManager;
    std::unique_ptr<TerminalPanel>     m_TerminalPanel;
    std::unique_ptr<PluginManager>     m_PluginMgr;
    DocumentManager m_Docs;             // 文档登记 / 容器所有权
    std::vector<std::unique_ptr<ProtocolEditorPanel>>& m_ProtoEditors = m_Docs.Protocols();
    std::string m_MigrationReport;
    // 新工程 .logic：直接挂旧节点图编辑器（LogicGraphEditor），每个文件一个窗口
    std::vector<std::unique_ptr<LogicEditorPanel>>& m_GraphFiles = m_Docs.Graphs();
    // 新工程 .video：视频节点图编辑器（每个文件一个窗口）
    std::vector<std::unique_ptr<VideoEditorPanel>>& m_VideoEditors = m_Docs.Videos();
    // .input / .stream：挂旧的手柄 / 图传编辑器，每个文件一个窗口
    std::vector<std::unique_ptr<AssetEditorPanel>>& m_AssetFiles = m_Docs.Assets();
    // .rbt 工作区文件编辑器（每个文件一个窗口）
    std::vector<std::unique_ptr<RbtEditorPanel>>& m_RbtPanels = m_Docs.RbtPanels();
    // 调试：插件卸载验证
    std::string m_UnloadTestName;
    double      m_UnloadTestStart = 0.0;
    bool        m_UnloadTestDone = false;
    bool        m_UnloadTestEnabled = false;
    std::unique_ptr<ExtensionDetailPanel>   m_ExtensionDetail;
    std::unique_ptr<Sidebar>           m_Sidebar;
    ShortcutManager                     m_ShortcutManager;
    bool m_NeedNodeGraphWarmup = false; // init 时标记，OnUIRender 预热首帧
    RuntimeManager m_Runtime;           // Preview / Live / Stopped 唯一状态
    WorkspaceService m_Workspace;       // 重载 scope 唯一入口
    ServiceManager m_Services;          // 后台服务生命周期
    WorkspaceModel m_WorkspaceModel;    // 当前工作区唯一已解析模型
    std::vector<DocumentChange> m_PendingDocChanges;   // Live 中保存、等待停止后应用
    struct AsyncProjectData
    {
        project::Model model;
        std::map<std::string, project::GraphBundle> bundles;
        std::map<std::string, std::map<std::string, input::GraphInput>> inputs;
    };
    std::future<AsyncProjectData> m_AsyncReload;
    std::string m_AsyncReloadPath;
    bool m_AsyncReloadAgain = false;
    bool m_AsyncReloadVideo = false;
    // 手柄线程
    std::thread m_InputThread;
    std::atomic<bool> m_Running{ false };
    // 调试用：ROBOTUI_DRIVE_SINE=1 时由测试线程注入键值，手柄线程让位（避免互相覆盖）
    std::atomic<bool> m_DriveSineInjection{ false };
};
