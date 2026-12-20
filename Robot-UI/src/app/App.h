// ============================================================================
// File   : Robot-UI/src/app/App.h
// Module : App / Lifecycle
// Brief  : 声明继承自 Walnut::Layer 的主界面层类及核心模块成员
// Details:
//   - 定义 Robot_UI_Layer，暴露文件操作、导航撤销、视频流启停及工作区重载接口
//   - 聚合文档、运行时、窗口及工作区服务，持有各编辑器面板与插件管理器指针
//   - 声明 AsyncProjectData 异步重载结构及输入采集、正弦注入线程与同步原语
// ============================================================================
#pragma once

#include "core/Core.h"
#include "document/DocumentEvent.h"
#include "runtime/bus/RuntimeMode.h"
#include "document/WorkspaceService.h"
#include "document/DocumentService.h"
#include "core/ServiceLocator.h"
#include "model/WorkspaceModel.h"
#include "Walnut/Layer.h"
#include "core/ShortcutService.h"
#include "core/SettingsService.h"
#include "ui/common/WindowManager.h"
#include "model/VideoGraphModel.h"
#include "model/StreamModel.h"
#include "runtime/input/GraphInput.h"
#include <future>
#include <mutex>

// ----------------------------------------------------------------------------
// UI 与运行时前置声明
// ----------------------------------------------------------------------------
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
class OnboardingPanel;
class VideoRuntime;
class ProtocolEditorPanel;
class LogicEditorPanel;
class AssetEditorPanel;
class RbtEditorPanel;
namespace Walnut { class Image; }
// 应用主界面图层，统筹工作区、文档编辑、运行时与输入调度
class Robot_UI_Layer : public Walnut::Layer
{
public:

    // ----------------------------------------------------------------------------
    // 生命周期与主渲染
    // ----------------------------------------------------------------------------
    Robot_UI_Layer();
    ~Robot_UI_Layer();
    // 每帧渲染主界面图层入口
    virtual void OnUIRender() override;

    // ----------------------------------------------------------------------------
    // 界面控制与全局动作
    // ----------------------------------------------------------------------------
    void ShowOption() { m_Windows.Open("option", true); }
    void ShowAbout() { m_Windows.Open("about", true); }
    void ShowOnboarding();
    void RequestLayoutReset() { m_Windows.RequestLayoutReset(); }
    void OpenLogFolder();
    void ShowRobotStatus() { m_RobotStatusOpen = true; }
    void ShowTerminal() { m_Windows.Open("terminal", true); }
    void ShowMonitorWall() { m_Windows.Open("monitor_wall", true); }
    // 同步流重命名至资产与视频编辑器
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);
    // 同步视频重命名至已打开的视频编辑器
    void OnVideoRenamed(const std::string& oldName, const std::string& newName);
    // 预热目录下文档编辑器面板并更新启动页进度
    void PrewarmGraphPanels(const std::string& dir);
    void ToggleSimulate();
    void ToggleVideoRun();
    void SetAllYamlVisible(bool show);
    void ExecuteUiAction(int action);
    // 处理延迟投递的待执行 UI 动作队列
    void ProcessPendingUiActions();

    // ----------------------------------------------------------------------------
    // 状态查询与核心服务访问
    // ----------------------------------------------------------------------------
    bool IsYamlVisible() const { return m_Docs.ShowYaml(); }
    bool IsSimulatingAny() const;
    bool IsFlowRunning() const;
    bool& GetShowRobotStatus() { return m_RobotStatusOpen; }
    bool& GetShowTerminal() { return m_Windows.OpenRef("terminal"); }
    bool& GetShowMonitorWall() { return m_Windows.OpenRef("monitor_wall"); }
    bool& GetShowExtensionDetail() { return m_Windows.OpenRef("ext_detail"); }
    TerminalPanel* GetTerminalPanel() { return m_TerminalPanel.get(); }
    PluginManager* GetPluginManager() { return m_PluginMgr.get(); }
    // 按文档类型打开或聚焦项目文件及插件媒体
    void               OpenProjectFile(const std::string& file);
    const std::string& GetRobotPath() const;
    FileManager* GetFileManager() { return m_FileManager.get(); }
    ShortcutManager& GetShortcutManager() { return m_ShortcutManager; }

    // ----------------------------------------------------------------------------
    // 文件、导航与撤销重做
    // ----------------------------------------------------------------------------
    void FileNew();
    void FileOpen();
    void FileSave();
    void FileSaveAs();
    bool CanGoBack() const;
    bool CanGoForward() const;
    void GoBack();
    void GoForward();
    // 释放标题栏工具按钮持有的图像资源
    void ReleaseTitlebarIcons();
    Walnut::Image* ToolbarIcon(int kind);
    bool CanUndo() const;
    bool CanRedo() const;
    void Undo();
    void Redo();

    // ----------------------------------------------------------------------------
    // 工作区与文档异步重载
    // ----------------------------------------------------------------------------
    void LoadRobotFile(const std::string& path);
    void OpenWorkspace(const std::string& path) { m_Workspace.Open(path); }
    void CloseWorkspace();
    void CloseWorkspaceRequest() { m_Workspace.Close(); }
    void ReloadWorkspace();
    void CloseMissingFilePanels();
    // 按变更类型增量刷新或触发项目异步重载
    void ApplyDocumentChanges(const std::vector<DocumentChange>& changes);
    // 在后台线程异步加载项目模型、图包与输入映射
    void StartAsyncReload(const std::string& path, bool reloadVideo = false);
    // 轮询后台重载结果并在主线程切换运行时状态
    void TickAsyncReload();
    // 消费并应用暂存的待处理文档变更列表
    void ApplyPendingDocumentChanges();
    size_t PendingDocumentChangeCount() const { return m_PendingDocChanges.size(); }

    // ----------------------------------------------------------------------------
    // 运行时与视频图控制
    // ----------------------------------------------------------------------------
    void ReloadRuntimeConfig();
    void ReloadVideoResources();
    void StartVideoGraph();
    // 校验并启动指定 VideoGraph 与视频流
    bool StartVideoGraphFrom(const VideoGraph& graph,
        const std::map<std::string, LiveStream>& streams,
        std::vector<std::string>& errors);
    void StopVideoGraph();
    bool IsVideoGraphRunning() const;
private:

    // ----------------------------------------------------------------------------
    // 内部辅助与同步方法
    // ----------------------------------------------------------------------------
    // 为 VideoEditorPanel 绑定运行时管理器与启停回调
    void ConfigureVideoEditor(VideoEditorPanel* panel);
    bool RefreshVideoGraphFromSource();
    void RefreshVideoStreams();
    std::string VideoStreamFileFor(const std::string& name) const;
    bool IsProjectVideoPath(const std::string& path) const;
    void OnVideoDocumentSaved(const std::string& path);
    void OnStreamDocumentSaved(const std::string& path);
    bool SaveRobotFile(const std::string& path);
    bool OpenWorkspaceFileByExt(const char* ext);
    // 确保教程工作区就绪并打开对应项目
    bool EnsureAndOpenTutorialWorkspace();
    // 向 WindowManager 注册宿主级内置面板
    void RegisterHostWindows();
    void DrawAboutWindow(bool* pOpen);
    void SyncWorkspaceDir();
    void LoadKernelFile(const std::string& path);
    void SaveKernelFile(const std::string& path);
    void ApplyUIState(const UIState& st);
    UIState m_UiState;
    // 后台输入采样线程的主循环入口
    void InputRoutine();

    // ----------------------------------------------------------------------------
    // 视频运行时与工具栏资源
    // ----------------------------------------------------------------------------
    std::string              m_NewProjectPath;
    std::string              m_VideoGraphPath;
    VideoGraph               m_VideoGraph;
    std::map<std::string, LiveStream> m_VideoStreams;
    std::unique_ptr<VideoRuntime>     m_VideoRuntime;
    std::string m_RunningVideoGraph;
    std::string m_RunningVideoStreams;
    std::unique_ptr<Walnut::Image> m_TbBack, m_TbForward, m_TbSave, m_TbUndo, m_TbRedo, m_TbOpen, m_TbNew;
    std::unique_ptr<Walnut::Image> m_TbSimulate, m_TbPlay, m_TbStop, m_TbCode;

    // ----------------------------------------------------------------------------
    // 线程同步与面板组件
    // ----------------------------------------------------------------------------
    std::mutex m_PendingUiActionsMutex;
    std::vector<int> m_PendingUiActions;
    bool m_RobotStatusOpen = false;
    WindowManager m_Windows;
    std::unique_ptr<OptionPanel>       m_OptionPanel;
    std::unique_ptr<ConfigManagers> m_ConfigManagers;
    std::unique_ptr<RobotStateView>    m_RobotState;
    std::unique_ptr<RuntimePanel>      m_RuntimePanel;
    std::unique_ptr<MonitorWallPanel>       m_MonitorWall;
    std::unique_ptr<FileManager>       m_FileManager;
    std::unique_ptr<TerminalPanel>     m_TerminalPanel;
    std::unique_ptr<PluginManager>     m_PluginMgr;

    // ----------------------------------------------------------------------------
    // 文档管理器与编辑器集合
    // ----------------------------------------------------------------------------
    DocumentManager m_Docs;
    std::vector<std::unique_ptr<ProtocolEditorPanel>>& m_ProtoEditors = m_Docs.Protocols();
    std::vector<std::unique_ptr<LogicEditorPanel>>& m_GraphFiles = m_Docs.Graphs();
    std::vector<std::unique_ptr<VideoEditorPanel>>& m_VideoEditors = m_Docs.Videos();
    std::vector<std::unique_ptr<AssetEditorPanel>>& m_AssetFiles = m_Docs.Assets();
    std::vector<std::unique_ptr<RbtEditorPanel>>& m_RbtPanels = m_Docs.RbtPanels();
    std::unique_ptr<ExtensionDetailPanel>   m_ExtensionDetail;
    std::unique_ptr<Sidebar>           m_Sidebar;
    std::unique_ptr<OnboardingPanel>   m_Onboarding;
    std::string                        m_PreTutorialWorkspace;
    DocumentManager::WorkspaceSession  m_PreTutorialSession;
    bool                               m_PreTutorialMonitorWall = false;

    // ----------------------------------------------------------------------------
    // 核心服务与工作区状态
    // ----------------------------------------------------------------------------
    ShortcutManager                     m_ShortcutManager;
    RuntimeManager m_Runtime;
    WorkspaceService m_Workspace;
    ServiceManager m_Services;
    WorkspaceModel m_WorkspaceModel;
    std::vector<DocumentChange> m_PendingDocChanges;

    // ----------------------------------------------------------------------------
    // 异步重载与后台线程状态
    // ----------------------------------------------------------------------------
    // 封装后台异步加载的项目模型、逻辑图包与输入映射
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
    std::thread m_InputThread;
    std::atomic<bool> m_Running{ false };
    std::atomic<bool> m_DriveSineInjection{ false };
    std::atomic<bool> m_DriveSineStop{ false };
    std::thread       m_DriveSineThread;
};
