// ============================================================================
// File   : Robot-UI/src/app/App.cpp
// Module : App / Lifecycle
// Brief  : 实现主应用层生命周期、启动环境检查及宿主窗口与菜单渲染
// Details:
//   - 构造与析构 Robot_UI_Layer，初始化 ImPlot 上下文、样式及面板与运行时回调
//   - 驱动启动屏主题与进度刷新，并调用 envcheck::Run 检测阻塞环境问题
//   - 实现宿主窗口注册与 DrawAboutWindow，展示版本、构建及 Vulkan 硬件信息
// ============================================================================
#include "app/App.h"
#include "ui/editors/AssetEditor.h"
#include <implot.h>
#include "app/ConfigManagers.h"
#include "runtime/bus/RobotStateView.h"
#include "platform/RecentFileService.h"
#include "plugin/PluginManager.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "ui/panels/PluginDetailPanel.h"
#include "ui/panels/MonitorWallPanel.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/panels/TerminalPanel.h"
#include "Walnut\Application.h"
#include <cstdlib>
#include "app/EnvironmentCheck.h"
#include "core/ClipboardService.h"
#include "core/StringUtil.h"
#include "core/GpuResourceRegistry.h"
#include "core/NotificationBus.h"
#include "document/EditorRegistry.h"
#include "ui/editors/LogicEditor.h"
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProjectEditor.h"
#include "ui/editors/VideoEditor.h"
#include "core/SettingsService.h"
#include "platform/FileService.h"
#include "platform/SaveService.h"
#include "ui/common/WorkspaceThumbCache.h"
#include "model/ProjectModel.h"
#include "model/InputModel.h"
#include "model/ProtocolModel.h"
#include "model/StreamModel.h"
#include "model/VideoGraphModel.h"
#include "runtime/input/DeviceRegistry.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/input/InputRuntime.h"
#include "runtime/bus/TelemetryStore.h"
#include "runtime/video/VideoRuntime.h"
#include "ui/common/Icons.h"
#include "ui/common/UiTargets.h"
#include "ui/panels/OnboardingPanel.h"
#include "ui/panels/SidebarPanel.h"
#include "ui/common/Style.h"
#include "ui/panels/RuntimePanel.h"
#include "Walnut/EntryPoint.h"
#include "Walnut/Image.h"
#include <GLFW/glfw3.h>
#include "core/RenameNotifier.h"
#include "core/Version.h"
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <imgui_internal.h>
#include <mmsystem.h>
#include <objbase.h>
#include <shellapi.h>
#include <vulkan/vulkan.h>
#include <yaml-cpp/yaml.h>
#include <cctype>
#include <cmath>
#include <set>
#include <utility>
#pragma comment(lib, "winmm.lib")

static std::string g_StartupProjectPath;

// ----------------------------------------------------------------------------
// 启动画面样式同步
// ----------------------------------------------------------------------------
// 按当前 UI 主题亮度计算渐变配色并设置启动画面主题
static void ApplySplashThemeFromStyle()
{
    // 将归一化浮点颜色截断并打包为 24 位 RGB 整数
    auto pack = [](const ImVec4& c) -> unsigned {
        auto ch = [](float v) { return (unsigned)(v <= 0.0f ? 0 : (v >= 1.0f ? 255 : (int)(v * 255.0f))); };
        return (ch(c.x) << 16) | (ch(c.y) << 8) | ch(c.z);
    };
    auto scale = [](ImVec4 c, float f) {
        return ImVec4(c.x * f, c.y * f, c.z * f, c.w);
    };
    const ImVec4 bg = UI::Color::WindowBgV4();
    const bool light = UI::Color::IsLightTheme();
    ImVec4 top = light ? scale(bg, 1.04f) : scale(bg, 1.22f);
    ImVec4 bottom = light ? scale(bg, 0.86f) : scale(bg, 0.55f);
    auto floor4 = [](ImVec4 c, float lo) {
        c.x = c.x < lo ? lo : c.x;
        c.y = c.y < lo ? lo : c.y;
        c.z = c.z < lo ? lo : c.z;
        return c;
    };
    // 深色模式下限制渐变色通道下限以避免背景过暗
    if (!light)
    {
        top = floor4(top, 0.17f);
        bottom = floor4(bottom, 0.08f);
    }
    Walnut::Application::SetSplashTheme(
        pack(top), pack(bottom), pack(UI::Color::AccentV4()),
        pack(UI::Color::V4(ImGuiCol_Text)), pack(UI::Color::TextMutedV4()));
}

// ----------------------------------------------------------------------------
// 应用层生命周期与资源管理
// ----------------------------------------------------------------------------
// 初始化面板、服务、插件与默认工作区并启动输入线程
Robot_UI_Layer::Robot_UI_Layer()
{
    WL_INFO_TAG("APP", "Robot UI initializing...");
    // 对 DirectInput 接口创建失败错误去重，避免重复输出告警日志
    glfwSetErrorCallback([](int code, const char* description) {
        static bool loggedDirectInputError = false;
        if (code == 0x10008 && description &&
            std::strstr(description, "Failed to create interface"))
        {
            if (!loggedDirectInputError)
            {
                loggedDirectInputError = true;
                WL_WARN_TAG("GLFW", "DirectInput unavailable: {}", description);
            }
            return;
        }
        WL_ERROR_TAG("GLFW", "{} (0x{:X})", description ? description : "unknown", code);
        });
    m_OptionPanel = std::make_unique<OptionPanel>();
    m_ConfigManagers = std::make_unique<ConfigManagers>();
    m_RobotState = std::make_unique<RobotStateView>();
    m_RuntimePanel = std::make_unique<RuntimePanel>();
    m_RuntimePanel->SetReloadRequest([this]() { StartAsyncReload(m_NewProjectPath, false); });
    m_RuntimePanel->SetInputReloadedCallback([this](const std::string& inputName) {
        for (auto& gf : m_GraphFiles) if (gf && gf->IsOpen()) gf->ReloadInput(inputName);
    });
    m_RuntimePanel->SetWorkspaceModel(&m_WorkspaceModel);
    m_RuntimePanel->SetRobotState(m_RobotState.get());
    m_RuntimePanel->SetOnRuntimeStopped([this]() {
        if (!IsFlowRunning())
            ApplyPendingDocumentChanges();
    });
    m_Workspace.Bind(
        [this]() { ReloadRuntimeConfig(); },
        [this]() { ReloadVideoResources(); },
        [this]() { ReloadWorkspace(); },
        [this](const std::string& path) { LoadRobotFile(path); },
        [this]() { CloseWorkspace(); });
    m_Services.Add("drive", [this]() {
        if (m_RobotState) m_RobotState->UnlinkAll();
        for (const auto& n : drive::RunningNames())
            drive::StopNamed(n);
    });
    m_Services.Add("devices", []() { input::DeviceRegistry::Get().StopAll(); });
    m_Services.Add("save", []() { SaveService::Get().Flush(); });
    m_Docs.SetGraphAction([this](int action) { ExecuteUiAction(action); });
    m_Docs.SetVideoConfigurer([this](VideoEditorPanel* panel) { ConfigureVideoEditor(panel); });
    m_MonitorWall = std::make_unique<MonitorWallPanel>();
    m_FileManager = std::make_unique<FileManager>();
    m_TerminalPanel = std::make_unique<TerminalPanel>();
    m_PluginMgr = std::make_unique<PluginManager>();
    m_Docs.SetPluginManager(m_PluginMgr.get());
    ManagerBase::SetRenameHook([this](const char* kind, const std::string& oldName, const std::string& newName) {
        const std::string k = kind ? kind : "";
        if (k == "stream")
            OnStreamRenamed(oldName, newName);
        else if (k == "video")
            OnVideoRenamed(oldName, newName);
        });
    m_TbNew = Icons::CreateAdd(16);
    m_TbBack = Icons::CreateArrowLeft(16);
    m_TbForward = Icons::CreateArrowRight(16);
    m_TbOpen = Icons::CreateFolderOpened(16);
    m_TbSave = Icons::CreateSave(16);
    m_TbUndo = Icons::CreateUndo(16);
    m_TbRedo = Icons::CreateRedo(16);
    m_TbSimulate = Icons::CreateSimulate(16);
    m_TbPlay = Icons::CreatePlay(16);
    m_TbStop = Icons::CreateStop(16);
    m_TbCode = Icons::CreateCode(16);
    m_ExtensionDetail = std::make_unique<ExtensionDetailPanel>();
    m_ExtensionDetail->SetPluginManager(m_PluginMgr.get());
    m_Sidebar = std::make_unique<Sidebar>();
    m_Sidebar->SetWorkspaceModel(&m_WorkspaceModel);
    m_Sidebar->SetPluginManager(m_PluginMgr.get());
    RegisterHostWindows();
    if (std::getenv("ROBOTUI_MONITOR_WALL"))
        m_Windows.Open("monitor_wall", true);
    m_PluginMgr->SetPanelOpenCounter([this]() -> int { return m_Windows.OpenCount(); });
    m_Windows.SyncToSidebar(*m_Sidebar);
    m_Sidebar->SetOpenDetail([this](const std::string& name) {
        if (m_ExtensionDetail)
            m_ExtensionDetail->Open(name);
        m_Windows.Open("ext_detail", true);
        });
    m_Sidebar->SetOnWorkspaceChanged([this]() { m_Workspace.Reload(WorkspaceService::Scope::All); });
    m_Sidebar->SetRobotStatusDrawer([this]() {
        if (m_RuntimePanel)
            m_RuntimePanel->DrawContent();
        });
    m_Onboarding = std::make_unique<OnboardingPanel>();
    {
        OnboardingPanel::Callbacks cb;
        cb.showSidebarView = [this](int viewIndex) {
            if (!m_Sidebar)
                return;
            const Sidebar::View v = (viewIndex == 1) ? Sidebar::View::Extensions
                : (viewIndex == 2) ? Sidebar::View::RobotStatus
                : (viewIndex == 3) ? Sidebar::View::Windows
                : Sidebar::View::Explorer;
            m_Sidebar->ShowView(v);
        };
        cb.openTutorialWorkspace = [this]() {
            return EnsureAndOpenTutorialWorkspace();
        };
        // 退出教程时清理教程记录并按目录归属恢复原工作区文档
        cb.restoreWorkspace = [this]() {
            m_Docs.CloseAll();
            m_Windows.Close("option");
            m_Windows.Close("ext_detail");
            m_Windows.OpenRef("monitor_wall") = m_PreTutorialMonitorWall;
            if (m_FileManager)
            {
                const std::string cur = m_FileManager->GetRobotPath();
                if (!cur.empty() && cur.find("Tutorial.rbt") != std::string::npos)
                    m_FileManager->RemoveRecentFile(cur);
            }
            const std::string prev = m_PreTutorialWorkspace;
            const DocumentManager::WorkspaceSession prevSession = m_PreTutorialSession;
            m_PreTutorialWorkspace.clear();
            m_PreTutorialSession = {};
            std::error_code ec;
            if (!prev.empty() && std::filesystem::exists(std::filesystem::u8path(prev), ec))
            {
                m_Workspace.Open(prev);
                const auto prevDir = std::filesystem::u8path(prev).parent_path();
                auto belongsToPrev = [&](const std::string& f) {
                    if (f.empty() || f.find("Tutorial") != std::string::npos)
                        return false;
                    std::error_code fec;
                    const auto fp = std::filesystem::u8path(f);
                    if (!std::filesystem::exists(fp, fec))
                        return false;
                    const auto fDir = fp.parent_path();
                    return std::filesystem::equivalent(fDir, prevDir, fec) || fDir == prevDir;
                };
                for (const auto& f : prevSession.openFiles)
                    if (belongsToPrev(f))
                        OpenProjectFile(f);
                if (belongsToPrev(prevSession.activeFile))
                    OpenProjectFile(prevSession.activeFile);
            }
        };
        cb.openWorkspaceFileByExt = [this](const char* ext) {
            return OpenWorkspaceFileByExt(ext);
        };
        cb.openOptionSection = [this](int section) {
            if (m_OptionPanel)
                m_OptionPanel->SelectSection(section);
            m_Windows.Open("option", true);
        };
        cb.closeOption = [this]() {
            m_Windows.Close("option");
        };
        cb.openMonitorWall = [this]() {
            m_Windows.Open("monitor_wall", true);
        };
        cb.stopPreviewIfRunning = [this]() {
            if (IsSimulatingAny())
                ToggleSimulate();
        };
        cb.queryLiveState = [this]() {
            OnboardingPanel::LiveState st{};
            if (IFilePanel* fp = filepanel::Focused(); fp && fp->IsOpen())
            {
                st.activeDocPath = fp->PanelPath();
                st.activeDocDirty = fp->IsDirty();
            }
            const bool optOpen = m_Windows.IsOpen("option");
            st.isSimulating = IsSimulatingAny();
            st.optionOpen = optOpen;
            st.optionOnShortcuts = optOpen && m_OptionPanel && m_OptionPanel->IsShortcutPage();
            st.shortcutCapturing = optOpen && m_OptionPanel && m_OptionPanel->IsCapturingShortcut();
            st.monitorWallOpen = m_Windows.IsOpen("monitor_wall");
            st.extDetailOpen = m_Windows.IsOpen("ext_detail");
            if (m_PluginMgr)
                st.enabledPluginCount = (int)m_PluginMgr->GetEnabledPluginNames().size();
            for (const auto& gf : m_GraphFiles)
            {
                if (gf && gf->IsOpen())
                {
                    st.logicNodeCount = gf->NodeCount();
                    st.logicLinkCount = gf->LinkCount();
                    break;
                }
            }
            for (const auto& pf : m_ProtoEditors)
            {
                if (pf && pf->IsOpen())
                {
                    st.protocolType = pf->ProtocolType();
                    break;
                }
            }
            for (const auto& af : m_AssetFiles)
            {
                if (!af || !af->IsOpen())
                    continue;
                if (af->GetKind() == AssetEditorPanel::Kind::Input)
                    st.inputIsKeyboard = af->IsKeyboardInput();
                else if (af->GetKind() == AssetEditorPanel::Kind::Stream)
                    st.streamPropCount = af->StreamPropCount();
            }
            for (const auto& vf : m_VideoEditors)
            {
                if (vf && vf->IsOpen())
                {
                    st.videoNodeCount = (int)vf->Graph().nodes.size();
                    break;
                }
            }
            return st;
        };
        cb.onVersionChanged = [this](int version) {
            m_UiState.onboarding_version = version;
            if (m_FileManager)
                SaveKernelFile(m_FileManager->DeriveKernelPath());
        };
        m_Onboarding->SetCallbacks(std::move(cb));
    }
    Walnut::Application::SetDockspaceLeftInset(Sidebar::TotalWidth);
    auto* rsp = m_ConfigManagers.get();
    m_RuntimePanel->SetLiveStreamManager(rsp->GetLiveStreamManager());
    m_MonitorWall->SetLiveStreamManager(rsp->GetLiveStreamManager());
    {
        m_PluginMgr->SetLogicGraphEditor(&rsp->GetLogicGraphEditor());
        m_PluginMgr->SetLiveStreamManager(rsp->GetLiveStreamManager());
        m_PluginMgr->SetRobotState(m_RobotState.get());
    }
    // 在应用默认样式与加载插件前创建 ImPlot 绘图上下文
    ImPlot::CreateContext();
    WL_INFO_TAG("APP", "ImPlot context created");
    m_PluginMgr->SetPluginsChangedCallback([this]() {
        if (!m_PluginMgr->AnyStyleOwnerEnabled())
        {
            WL_INFO_TAG("PLUGIN", "style ownership: no plugin owns style -> host default");
            UI::ApplyDefaultStyle();
        }
        });
    UI::ApplyDefaultStyle();
    ApplySplashThemeFromStyle();
    Walnut::Application::SetSplashProgress(0.08f, TR("Initializing UI"));
    Walnut::Application::SetSplashProgress(0.12f, TR("Initializing Renderer"));
    Walnut::Application::PumpSplash();
    // 构造并立即销毁临时 LogicEditorPanel 以预热相关渲染资源
    {
        LogicEditorPanel warm;
    }
    Walnut::Application::PumpSplash();
    Walnut::Application::SetSplashProgress(0.22f, TR("Loading Plugins"));
    m_PluginMgr->ScanPlugins();
    ApplySplashThemeFromStyle();
    WL_INFO_TAG("APP", "Plugin system initialized");
    Walnut::Application::SetSplashProgress(0.32f, TR("Loading Config"));
    // 设置 Windows 系统定时器最小精度为 1ms 以支持高频循环
    timeBeginPeriod(1);
    m_ShortcutManager.SetFileCallbacks(
        [this]() { FileNew(); },
        [this]() { FileOpen(); },
        [this]() { FileSave(); },
        [this]() { FileSaveAs(); });
    m_ShortcutManager.SetUndoRedoCallbacks(
        [this]() { Undo(); },
        [this]() { Redo(); });
    m_ShortcutManager.InitPanelRefs(
        &m_Windows.OpenRef("option"),
        &m_RobotStatusOpen,
        &m_Windows.OpenRef("terminal"),
        &m_Windows.OpenRef("monitor_wall"),
        &m_Windows.OpenRef("about"));
    m_OptionPanel->SetShortcutManager(&m_ShortcutManager);
    m_OptionPanel->SetAutosavePtr(&m_UiState.autosave);
    LoadKernelFile(m_FileManager->DeriveKernelPath());
    if (m_Onboarding)
        m_Onboarding->SetPersistedVersion(m_UiState.onboarding_version);
    std::string robotPath;
    if (m_FileManager->HasRobotPath() && std::filesystem::exists(m_FileManager->GetRobotPath()))
        robotPath = m_FileManager->GetRobotPath();
    else
        robotPath = FileManager::GetExeDir() + "..\\..\\..\\asset\\file\\default.rbt";
    // 若非标准工程入口则尝试解析模型并按非空图列表兼容识别
    bool isWorkspace = ConfigSerializer::IsProject(ConfigSerializer::ResolveProjectEntry(robotPath));
    if (!isWorkspace)
    {
        project::Model probe;
        std::error_code ec;
        const std::string entry = ConfigSerializer::ResolveProjectEntry(robotPath);
        if (!entry.empty() && std::filesystem::is_regular_file(std::filesystem::u8path(entry), ec))
            isWorkspace = probe.Load(entry) && !probe.Graphs().empty();
    }
    if (isWorkspace)
    {
        WL_INFO_TAG("APP", "Loading workspace: {}", robotPath);
        m_Workspace.Open(robotPath);
    }
    else
    {
        WL_INFO_TAG("APP", "No workspace at {}, starting with defaults", robotPath);
        m_FileManager->SetRobotPath("");
    }
    {
        std::string envRoot;
        if (!m_NewProjectPath.empty())
            envRoot = FileService::PathToUtf8(std::filesystem::u8path(m_NewProjectPath).parent_path());
        else if (m_FileManager->HasRobotPath())
            envRoot = FileService::PathToUtf8(std::filesystem::u8path(m_FileManager->GetRobotPath()).parent_path());
        const std::string kernel = m_FileManager->DeriveKernelPath();
        Walnut::Application::SetSplashProgress(0.42f, TR("Checking Environment"));
        Walnut::Application::PumpSplash();
        // 在启动运行线程前执行环境检查，存在阻塞问题时弹出错误提示框
        const envcheck::Report env = envcheck::Run(envRoot, kernel);
        if (env.HasBlocking())
        {
            MessageBoxW(nullptr,
                rui::Utf8ToWide(TR("Environment check found blocking issues. See logs/APP.log.\n\nCheck Vulkan / GStreamer / project files and restart.")).c_str(),
                L"Robot UI — Environment Check", MB_OK | MB_ICONERROR);
        }
    }
    if (m_RobotState) m_RobotState->UnlinkAll();
    if (!g_StartupProjectPath.empty())
    {
        WL_INFO_TAG("APP", "Opening workspace from command line: {}", g_StartupProjectPath);
        m_Workspace.Open(g_StartupProjectPath);
        g_StartupProjectPath.clear();

    }
    if (!m_FileManager->GetRobotPath().empty())
    {
        const std::string root = FileService::PathToUtf8(std::filesystem::u8path(m_FileManager->GetRobotPath()).parent_path());
        for (const auto& f : m_UiState.open_files)
        {
            // 仅恢复路径归属当前工作区根目录且磁盘存在的历史文件
            if (!root.empty() && f.rfind(root, 0) == 0 && std::filesystem::exists(f))
                OpenProjectFile(f);
        }
    }
    if (const char* openFile = std::getenv("ROBOTUI_OPEN_FILE"); openFile && *openFile)
    {
        WL_INFO_TAG("APP", "Opening file from ROBOTUI_OPEN_FILE: {}", openFile);
        OpenProjectFile(openFile);
    }
    m_Running = true;
    // 捕获输入线程启动异常以免外设线程创建失败导致进程退出
    try {
        m_InputThread = std::thread(&Robot_UI_Layer::InputRoutine, this);
        WL_INFO_TAG("APP", "Input thread started");
    }
    catch (const std::exception& e) {
        WL_ERROR_TAG("APP", "Failed to start gamepad thread: {}", e.what());
    }
    catch (...) {
        WL_ERROR_TAG("APP", "Failed to start gamepad thread: unknown error");
    }
    Walnut::Application::SetSplashProgress(1.0f, TR("Startup Complete"));
    // 版本已达最新或指定了自动化运行环境变量时跳过新手引导
    if (m_Onboarding &&
        m_UiState.onboarding_version < OnboardingPanel::kCurrentVersion &&
        !std::getenv("ROBOTUI_NO_ONBOARDING") &&
        !std::getenv("ROBOTUI_OPEN_FILE") &&
        !std::getenv("ROBOTUI_MONITOR_WALL") &&
        !std::getenv("ROBOTUI_DRIVE_ALL") &&
        !std::getenv("ROBOTUI_VIDEO_AUTORUN"))
    {
        m_Onboarding->Start(6);
    }
    WL_INFO_TAG("APP", "Robot UI initialized successfully");
}

// 按依赖逆序停止视频、服务与工作线程并清理插件及 GPU 资源
Robot_UI_Layer::~Robot_UI_Layer()
{
    WL_INFO_TAG("APP", "Robot UI shutting down...");
    // 先停视频流与后台服务并保存内核状态，再通知并等待线程汇合
    StopVideoGraph();
    m_Services.Shutdown();
    if (m_FileManager)
        SaveKernelFile(m_FileManager->DeriveKernelPath());
    m_Running = false;
    m_DriveSineStop = true;
    if (m_DriveSineThread.joinable())
        m_DriveSineThread.join();
    if (m_InputThread.joinable())
    {
        m_InputThread.join();
        WL_INFO_TAG("APP", "Input thread joined");
    }
    WL_INFO_TAG("APP", "device threads stopped");
    // 先释放 GPU 资源并清空编辑器面板，再停止协议与卸载插件
    GpuResourceRegistry::ReleaseAll();
    m_ProtoEditors.clear();
    m_RbtPanels.clear();
    m_AssetFiles.clear();
    m_GraphFiles.clear();
    m_VideoEditors.clear();
    WL_INFO_TAG("APP", "editors closed");
    protocol_runtime::Manager::Get().StopAll();
    if (m_PluginMgr) { m_PluginMgr.reset(); WL_INFO_TAG("APP", "plugins unloaded"); }
    // 与构造函数中的 timeBeginPeriod 配对恢复系统定时器精度
    timeEndPeriod(1);
}

// 释放标题栏图标、插件纹理及 GPU 资源并清空全部编辑器
void Robot_UI_Layer::ReleaseTitlebarIcons()
{
    m_TbBack.reset();
    m_TbForward.reset();
    m_TbOpen.reset();
    m_TbSave.reset();
    m_TbUndo.reset();
    m_TbRedo.reset();
    m_TbSimulate.reset();
    m_TbPlay.reset();
    m_TbStop.reset();
    m_TbCode.reset();
    m_TbNew.reset();
    // 先销毁插件纹理与全局 GPU 资源并刷盘，再清空编辑器实例
    if (m_PluginMgr) m_PluginMgr->ReleaseTextures();
    GpuResourceRegistry::ReleaseAll();
    SaveService::Get().Flush();
    m_ProtoEditors.clear();
    m_RbtPanels.clear();
    m_AssetFiles.clear();
    m_GraphFiles.clear();
    m_VideoEditors.clear();
}

Walnut::Image* Robot_UI_Layer::ToolbarIcon(int kind)
{
    switch (kind)
    {
    case 6: return m_TbNew.get();
    case 0: return m_TbBack.get();
    case 1: return m_TbForward.get();
    case 2: return m_TbOpen.get();
    case 3: return m_TbSave.get();
    case 4: return m_TbUndo.get();
    case 7: return m_TbSimulate.get();
    case 8: return m_TbPlay.get();
    case 9: return m_TbStop.get();
    case 10: return m_TbCode.get();
    default: return m_TbRedo.get();
    }
}

// ----------------------------------------------------------------------------
// 宿主窗口注册与关于面板
// ----------------------------------------------------------------------------
// 向WindowManager注册宿主面板及停靠槽位与绘制回调
void Robot_UI_Layer::RegisterHostWindows()
{
    m_Windows.Register({
        "about", "About", TR("About"),
        WindowManager::DockSlot::Floating, false, false, false,
        [this](bool* pOpen) { DrawAboutWindow(pOpen); }
    });
    m_Windows.Register({
        "option", "Options", TR("Option"),
        WindowManager::DockSlot::Center, false, false, true,
        [this](bool* pOpen) {
            if (m_OptionPanel)
                m_OptionPanel->DrawOptionPanel(pOpen);
        }
    });
    m_Windows.Register({
        "monitor_wall", "Monitor Wall", TR("Monitor Wall"),
        WindowManager::DockSlot::Center, false, false, true,
        [this](bool* pOpen) {
            if (!m_MonitorWall)
                return;
            // 环境变量置位时强制聚焦监视墙并同步当前选中视频流索引
            if (std::getenv("ROBOTUI_MONITOR_WALL"))
                ImGui::SetNextWindowFocus();
            auto* lsm = m_ConfigManagers ? m_ConfigManagers->GetLiveStreamManager() : nullptr;
            m_MonitorWall->SetActiveStreamIndex(lsm ? lsm->GetSelectedIndex() : 0);
            m_MonitorWall->Draw(pOpen);
        }
    });
    m_Windows.Register({
        "terminal", "Terminal", "Terminal",
        WindowManager::DockSlot::Bottom, false, true, true,
        [this](bool* pOpen) {
            if (m_TerminalPanel)
                m_TerminalPanel->Draw(pOpen);
        }
    });
    m_Windows.Register({
        "ext_detail", "Extension Detail", "",
        WindowManager::DockSlot::Center, false, false, false,
        [this](bool* pOpen) {
            if (m_ExtensionDetail)
                m_ExtensionDetail->Draw(pOpen);
        }
    });
}

// 绘制关于窗口，展示应用构建信息、Vulkan设备属性与依赖库
void Robot_UI_Layer::DrawAboutWindow(bool* pOpen)
{
    ImGui::SetNextWindowSize(ImVec2(520, 560), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(440, 380), ImVec2(900, 900));
    if (ImGui::Begin(TR("About"), pOpen,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        auto kvLink = [](const char* label, const char* display, const char* url) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", label);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "%s", display);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s", TR("Click to open in browser"));
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                    ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
            }
        };

        const float buttonHeight = 30.0f;
        // 为底部关闭按钮预留高度，防止滚动子窗口内容遮挡按钮
        const float footerReserve = buttonHeight + ImGui::GetStyle().ItemSpacing.y * 2.0f + 4.0f;
        const float contentHeight = std::max(80.0f, ImGui::GetContentRegionAvail().y - footerReserve);

        ImGui::BeginChild("AboutContent", ImVec2(0, contentHeight), false, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        {
            ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "%s", ROBOTUI_APP_NAME);
            ImGui::SameLine();
            ImGui::TextUnformatted(ROBOTUI_VERSION_DISPLAY);
            ImGui::SameLine();
            ImGui::TextDisabled("·  C++20  ·  Vulkan  ·  Windows x64");
            ImGui::Spacing();
            ImGui::TextWrapped("%s", TR("Unified desktop platform for robot configuration, control, simulation, and telemetry monitoring."));
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();

            if (ImGui::CollapsingHeader(TR("Overview"), ImGuiTreeNodeFlags_DefaultOpen))
            {
                ImGui::Bullet(); ImGui::TextWrapped("%s", TR("Project Workspace (.rbt): visual editors for .logic, .protocol, .input, .stream, and .video"));
                ImGui::Bullet(); ImGui::TextWrapped("%s", TR("Runtime & Bus: Preview / Live modes, named Driver threads, and unified ChannelHub"));
                ImGui::Bullet(); ImGui::TextWrapped("%s", TR("Video Pipeline: GStreamer-backed decoding, video processing graph, and Monitor Wall"));
                ImGui::Bullet(); ImGui::TextWrapped("%s", TR("Native Extensions (.ruiplug): C-ABI plugins for MAVLink, Data Flow, SLAM/INS, Capture, Themes, and i18n"));
            }

            ImGui::Spacing();
            if (ImGui::CollapsingHeader(TR("Build & Runtime"), ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (UI::BeginKvTable("##about_build"))
                {
                    UI::KvRow(TR("Version"), ROBOTUI_VERSION_DISPLAY);
#if defined(WL_DEBUG)
                    UI::KvRow(TR("Config"), TR("Debug"));
#elif defined(WL_RELEASE)
                    UI::KvRow(TR("Config"), TR("Release"));
#elif defined(WL_DIST)
                    UI::KvRow(TR("Config"), TR("Distribution"));
#else
                    UI::KvRow(TR("Config"), TR("Unknown"));
#endif
                    char builtBuf[64];
                    std::snprintf(builtBuf, sizeof(builtBuf), "%s %s", __DATE__, __TIME__);
                    UI::KvRow(TR("Built"), builtBuf);

                    char compilerBuf[64];
#ifdef _MSC_VER
                    std::snprintf(compilerBuf, sizeof(compilerBuf), "MSVC %d.%02d", _MSC_VER / 100, _MSC_VER % 100);
#elif defined(__clang__)
                    std::snprintf(compilerBuf, sizeof(compilerBuf), "Clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#elif defined(__GNUC__)
                    std::snprintf(compilerBuf, sizeof(compilerBuf), "GCC %d.%d.%d", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#else
                    std::snprintf(compilerBuf, sizeof(compilerBuf), "Unknown");
#endif
                    UI::KvRow(TR("Compiler"), compilerBuf);
                    UI::KvRow(TR("Standard"), "C++20 / Windows x64");

                    char abiBuf[64];
                    std::snprintf(abiBuf, sizeof(abiBuf), "v%u (min v%u)",
                        static_cast<unsigned>(RUI_PLUGIN_API_VERSION),
                        static_cast<unsigned>(RUI_PLUGIN_MIN_API_VERSION));
                    UI::KvRow(TR("Plugin ABI"), abiBuf);

                    if (m_PluginMgr)
                    {
                        char extBuf[96];
                        std::snprintf(extBuf, sizeof(extBuf), TR("%zu enabled / %zu installed"),
                            m_PluginMgr->GetEnabledPluginNames().size(),
                            m_PluginMgr->GetPluginCount());
                        UI::KvRow(TR("Extensions"), extBuf);
                    }
                    ImGui::EndTable();
                }
            }

            ImGui::Spacing();
            if (ImGui::CollapsingHeader(TR("Graphics")))
            {
                if (UI::BeginKvTable("##about_gfx"))
                {
                    UI::KvRow(TR("Backend"), "Vulkan");
                    VkPhysicalDeviceProperties props = {};
                    if (VkPhysicalDevice phys = Walnut::Application::GetPhysicalDevice())
                        vkGetPhysicalDeviceProperties(phys, &props);
                    UI::KvRow(TR("GPU"), props.deviceName[0] ? props.deviceName : "-");
                    char apiBuf[48];
                    std::snprintf(apiBuf, sizeof(apiBuf), "%u.%u.%u",
                        VK_API_VERSION_MAJOR(props.apiVersion),
                        VK_API_VERSION_MINOR(props.apiVersion),
                        VK_API_VERSION_PATCH(props.apiVersion));
                    UI::KvRow(TR("Vulkan API"), apiBuf);
                    char drvBuf[48];
                    // 按vendorID分支解包不同GPU厂商的Vulkan驱动版本号位域
                    if (props.vendorID == 0x10DE)
                    {
                        std::snprintf(drvBuf, sizeof(drvBuf), "%u.%02u.%u.%u",
                            (props.driverVersion >> 22) & 0x3ffu,
                            (props.driverVersion >> 14) & 0x0ffu,
                            (props.driverVersion >> 6) & 0x0ffu,
                            props.driverVersion & 0x3fu);
                    }
                    else if (props.vendorID == 0x8086)
                    {
                        std::snprintf(drvBuf, sizeof(drvBuf), "%u.%u",
                            props.driverVersion >> 14,
                            props.driverVersion & 0x3fffu);
                    }
                    else
                    {
                        std::snprintf(drvBuf, sizeof(drvBuf), "%u.%u.%u",
                            VK_API_VERSION_MAJOR(props.driverVersion),
                            VK_API_VERSION_MINOR(props.driverVersion),
                            VK_API_VERSION_PATCH(props.driverVersion));
                    }
                    UI::KvRow(TR("Driver"), drvBuf);
                    ImGui::EndTable();
                }
            }

            ImGui::Spacing();
            if (ImGui::CollapsingHeader(TR("Third-Party")))
            {
                ImGui::BulletText("Dear ImGui 1.87 (docking) & Walnut");
                ImGui::BulletText("ImPlot 0.16 / ImPlot3D 0.6 / Im3d / ImGuizmo");
                ImGui::BulletText("imgui-node-editor & ImTerm");
                ImGui::BulletText("GLFW 3.4 & Vulkan SDK");
                ImGui::BulletText("GStreamer 1.0 & OpenCV 4.12");
                ImGui::BulletText("yaml-cpp / spdlog 1.15 / glm 0.9.9 / stb_image");
            }

            ImGui::Spacing();
            if (ImGui::CollapsingHeader(TR("Resources"), ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (UI::BeginKvTable("##about_res"))
                {
                    kvLink(TR("Repository"), ROBOTUI_APP_REPO_DISPLAY, ROBOTUI_APP_REPO_URL);
                    kvLink(TR("Wiki"), ROBOTUI_APP_WIKI_DISPLAY, ROBOTUI_APP_WIKI_URL);
                    UI::KvRow(TR("License"), TR(ROBOTUI_APP_LICENSE));
                    ImGui::EndTable();
                }
            }

            ImGui::Spacing();
            ImGui::Separator();
            ImGui::TextDisabled("%s", ROBOTUI_APP_COPYRIGHT);
        }
        ImGui::EndChild();

        ImGui::Spacing();
        if (ImGui::Button(TR("Close"), ImVec2(-1, buttonHeight)) && pOpen)
            *pOpen = false;
    }
    ImGui::End();
}

// ----------------------------------------------------------------------------
// 工作区文件定位与示例工程
// ----------------------------------------------------------------------------
// 按扩展名在当前项目目录中定位并打开对应的工作区文件
bool Robot_UI_Layer::OpenWorkspaceFileByExt(const char* ext)
{
    if (!ext || !*ext)
        return false;
    namespace fs = std::filesystem;
    std::string targetExt = ext;
    for (char& c : targetExt)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    const std::string entry = !m_NewProjectPath.empty() ? m_NewProjectPath : GetRobotPath();
    if (entry.empty())
        return false;
    const fs::path entryPath = fs::u8path(entry);
    const fs::path dir = entryPath.parent_path();
    std::error_code ec;

    auto utf8 = [](const fs::path& p) {
        const auto u = p.u8string();
        return std::string(u.begin(), u.end());
    };

    if (targetExt == ".rbt" && fs::is_regular_file(entryPath, ec))
    {
        OpenProjectFile(utf8(entryPath));
        return true;
    }

    // 项目模型已打开时优先按模型中记录的相对路径查找目标文件
    if (m_WorkspaceModel.IsOpen())
    {
        const project::Model& pm = m_WorkspaceModel.Project();
        std::string rel;
        if (targetExt == ".video")
            rel = pm.VideoFile();
        else if (targetExt == ".stream" && !pm.Streams().empty())
            rel = pm.Streams().front().streamFile;
        else if (!pm.Graphs().empty())
        {
            const auto& f = pm.Graphs().front().files;
            if (targetExt == ".logic") rel = f.graph;
            else if (targetExt == ".protocol") rel = !f.protocols.empty() ? f.protocols.front() : f.protocol;
            else if (targetExt == ".input" && !f.inputs.empty()) rel = f.inputs.front();
        }
        if (!rel.empty())
        {
            const fs::path cand = dir / fs::u8path(rel);
            if (fs::is_regular_file(cand, ec))
            {
                OpenProjectFile(utf8(cand));
                return true;
            }
        }
    }

    // 模型未命中时遍历目录按扩展名匹配，并兼容.graph与.gamepad
    for (const auto& de : fs::directory_iterator(dir, ec))
    {
        if (ec || !de.is_regular_file())
            continue;
        std::string e = FileService::PathToUtf8(de.path().extension());
        for (char& c : e)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (e == targetExt ||
            (targetExt == ".logic" && e == ".graph") ||
            (targetExt == ".input" && e == ".gamepad"))
        {
            OpenProjectFile(utf8(de.path()));
            return true;
        }
    }
    return false;
}

// 创建并写入内置Tutorial示例工程全套配置文件后打开该工作区
bool Robot_UI_Layer::EnsureAndOpenTutorialWorkspace()
{
    namespace fs = std::filesystem;
    const std::string curWs = !m_NewProjectPath.empty() ? m_NewProjectPath : GetRobotPath();
    const fs::path dir = fs::u8path(FileManager::GetExeDir() + "..\\..\\..\\asset\\file\\Tutorial");
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec)
        return false;

    const fs::path rbtPath = dir / "Tutorial.rbt";
    auto utf8 = [](const fs::path& p) {
        const auto u = p.u8string();
        return std::string(u.begin(), u.end());
    };

    // 切换前保存当前非教程工作区路径、文档会话与监视墙状态
    if (!curWs.empty() && curWs.find("Tutorial.rbt") == std::string::npos)
    {
        m_PreTutorialWorkspace = curWs;
        m_PreTutorialSession = m_Docs.CaptureSession();
        m_PreTutorialMonitorWall = m_Windows.IsOpen("monitor_wall");
    }

    m_Docs.CloseAll();
    m_Windows.Close("monitor_wall");

    FileService::WriteText(rbtPath,
        "project:\n"
        "  name: Tutorial\n"
        "  format: 5\n"
        "  logic: Demo.logic\n"
        "  video: Demo.video\n"
        "  protocols: [Demo.protocol]\n"
        "  inputs: [Demo.input]\n"
        "  streams: [Demo.stream]\n");

    FileService::WriteText(dir / "Demo.logic",
        "nodes:\n"
        "  - id: 1\n"
        "    type: 44\n"
        "    pos_x: 80\n"
        "    pos_y: 140\n"
        "    value: 0\n"
        "    key_name: Demo.LSY\n"
        "    op_mode: 0\n"
        "    output_target: \"\"\n"
        "    comm_index: 0\n"
        "    global_var_id: -1\n"
        "    param: [0, 0, 0, 0, 0, 0, 0, 0]\n"
        "    mode_labels: []\n"
        "    state_f: [0, 0, 0, 0]\n"
        "    input_types: []\n"
        "    output_types: [0]\n"
        "  - id: 2\n"
        "    type: 46\n"
        "    pos_x: 420\n"
        "    pos_y: 140\n"
        "    value: 0\n"
        "    key_name: \"\"\n"
        "    op_mode: 0\n"
        "    output_target: Demo.Motion.thrust\n"
        "    comm_index: 0\n"
        "    global_var_id: -1\n"
        "    param: [0, 0, 0, 0, 0, 0, 0, 0]\n"
        "    mode_labels: []\n"
        "    state_f: [0, 0, 0, 0]\n"
        "    input_types: [0]\n"
        "    output_types: []\n"
        "links:\n"
        "  - id: 10\n"
        "    from_node: 1\n"
        "    from_pin: 0\n"
        "    to_node: 2\n"
        "    to_pin: 0\n"
        "globals:\n"
        "  - id: 0\n"
        "    name: speed_scale\n"
        "    value: 1.0\n"
        "    type: 0\n"
        "    visible: true\n"
        "active_robot_mode: \"\"\n"
        "active_gamepad_mode: \"\"\n"
        "comm_refs:\n"
        "  - 0\n");

    FileService::WriteText(dir / "Demo.protocol",
        "comm:\n"
        "  link:\n"
        "    transport: udp\n"
        "    host: 127.0.0.1\n"
        "    remote_port: 2200\n"
        "    local_port: 0\n"
        "    send_freq_hz: 50\n"
        "    retry_count: 3\n"
        "    connect_retry: 3\n"
        "    send_retry: 1\n"
        "  serial:\n"
        "    com_port: \"\"\n"
        "    baud_rate: 115200\n"
        "    data_bits: 3\n"
        "    stop_bits: 0\n"
        "    parity: 0\n"
        "  send:\n"
        "    - name: Motion\n"
        "      dir: TX\n"
        "      enabled: true\n"
        "      big_endian: false\n"
        "      fields:\n"
        "        - {name: header, type: bytes, source: fixed, value: [250, 175], visible: false}\n"
        "        - {name: thrust, type: f32, source: writable, default: 0.0, unit: N, visible: true}\n"
        "        - {name: crc, type: u16, source: computed, compute: crc16, cover: payload, visible: false}\n"
        "  recv: []\n");

    FileService::WriteText(dir / "Demo.input",
        "input:\n"
        "  name: Demo\n"
        "  type: xbox\n"
        "  device: xbox\n"
        "  source:\n"
        "    kind: auto\n"
        "    index: 0\n"
        "  axes:\n"
        "    - {key: LSX}\n"
        "    - {key: LSY}\n"
        "    - {key: RSX}\n"
        "    - {key: RSY}\n"
        "    - {key: LT}\n"
        "    - {key: RT}\n"
        "  buttons:\n"
        "    - {key: A}\n"
        "    - {key: B}\n");

    FileService::WriteText(dir / "Demo.stream",
        "stream:\n"
        "  name: Demo\n"
        "  url: rtsp://127.0.0.1:8554/main.264\n"
        "  transport: tcp\n"
        "  latency_ms: 100\n"
        "  retry: 2\n"
        "  decoder: auto\n");

    FileService::WriteText(dir / "Demo.video",
        "video:\n"
        "  nodes:\n"
        "    - {id: 1, type: stream, stream: Demo, x: 60, y: 80}\n"
        "    - {id: 2, type: sink, role: preview, name: main_view, x: 360, y: 80}\n"
        "  links:\n"
        "    - {from: 1, to: 2}\n");

    m_Workspace.Open(utf8(rbtPath));
    return true;
}

void Robot_UI_Layer::ShowOnboarding()
{
    if (m_Onboarding)
        m_Onboarding->Start(0);
}

// ----------------------------------------------------------------------------
// 系统目录与辅助操作
// ----------------------------------------------------------------------------
// 创建并打开exe同级logs目录，系统拉起失败时复制路径到剪贴板
void Robot_UI_Layer::OpenLogFolder()
{
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::filesystem::path logDir = std::filesystem::path(exePath).parent_path() / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(logDir, ec);
    const auto u8 = logDir.u8string();
    const std::string dirUtf8(u8.begin(), u8.end());
    const HINSTANCE rc = ::ShellExecuteW(nullptr, L"open", logDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    // Win32 ShellExecuteW返回值大于32表示成功，失败时写入剪贴板兜底
    if (reinterpret_cast<INT_PTR>(rc) > 32)
    {
        WL_INFO_TAG("APP", "open log folder: {}", dirUtf8);
        return;
    }
    ImGui::SetClipboardText(dirUtf8.c_str());
    WL_WARN_TAG("APP", "打开目录被系统拒绝（rc={}），已复制路径到剪贴板: {}",
        (long long)reinterpret_cast<INT_PTR>(rc), dirUtf8);
}

// ----------------------------------------------------------------------------
// 主渲染与帧更新
// ----------------------------------------------------------------------------
// 每帧 UI 渲染与主循环调度入口，依次处理待执行操作、快捷键、面板绘制、输入采集及插件更新
void Robot_UI_Layer::OnUIRender()
{
    if (GLFWwindow* win = Walnut::Application::Get().GetWindowHandle())
        if (glfwWindowShouldClose(win))
            return;
    ProcessPendingUiActions();
    uitargets::BeginFrame();
    filepanel::BeginFocusFrame();
    filepanel::ClipboardRequestRef() = filepanel::ClipboardRequest::None;
    filepanel::ClipboardTargetRef().clear();
    filepanel::ClipboardTextRef().clear();
    filepanel::ClipboardResultRef() = {};
    // 依据上一帧面板焦点状态更新当前激活文档，确保本帧绘制前激活路径已就绪
    if (filepanel::HadFocusLastFrame())
        if (IFilePanel* focusedPanel = filepanel::Focused())
            if (focusedPanel->IsOpen())
                m_Docs.SetActive(focusedPanel->PanelPath());
    {
        ImGuiIO& io = ImGui::GetIO();
        if (!io.WantTextInput && io.KeyAlt)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
                GoBack();
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
                GoForward();
        }
        {
            // 当重做动作未绑定为 Ctrl+Shift+Z 时保留该默认组合键兜底触发，避免重复执行
            const ShortcutBinding& rb = m_ShortcutManager.GetBinding(ShortcutManager::ACT_REDO);
            const bool boundToAltRedo = rb.IsValid() && rb.key == ImGuiKey_Z &&
                rb.ctrl && rb.shift && !rb.alt;
            if (!boundToAltRedo && !io.WantTextInput && io.KeyCtrl && io.KeyShift &&
                ImGui::IsKeyPressed(ImGuiKey_Z))
                Redo();
        }
        auto pressedBinding = [&](int action) {
            const ShortcutBinding& b = m_ShortcutManager.GetBinding(action);
            return b.IsValid() && io.KeyCtrl == b.ctrl && io.KeyShift == b.shift &&
                io.KeyAlt == b.alt && ImGui::IsKeyPressed(b.key, false);
            };
        if (!m_ShortcutManager.IsCapturing() && !io.WantTextInput)
        {
            if (pressedBinding(ShortcutManager::ACT_UNDO))
                Undo();
            else if (pressedBinding(ShortcutManager::ACT_REDO))
                Redo();
        }
        // 在非录制、非输入且结构未锁定时向焦点文件面板派发剪贴板请求，兼容 Insert/Delete 组合键
        if (!m_ShortcutManager.IsCapturing() && !io.WantTextInput &&
            !filepanel::StructureLocked() && filepanel::HadFocusLastFrame() && io.KeyCtrl)
        {
            if (IFilePanel* fp = filepanel::Focused(); fp && fp->IsOpen())
            {
                const bool copy = ImGui::IsKeyPressed(ImGuiKey_C) ||
                    (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Insert));
                const bool cut = ImGui::IsKeyPressed(ImGuiKey_X) ||
                    (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Delete));
                const bool paste = ImGui::IsKeyPressed(ImGuiKey_V) ||
                    (io.KeyShift && ImGui::IsKeyPressed(ImGuiKey_Insert));
                if (copy || cut)
                    filepanel::RequestClipboard(cut ? filepanel::ClipboardRequest::Cut
                        : filepanel::ClipboardRequest::Copy, fp->PanelPath());
                if (paste)
                    filepanel::RequestClipboard(filepanel::ClipboardRequest::Paste,
                        fp->PanelPath(), clipboard::Get());
            }
        }
    }
    if (std::getenv("ROBOTUI_MONITOR_WALL"))
        m_Windows.Open("monitor_wall", false);
    if (m_Sidebar)
        Walnut::Application::SetDockspaceLeftInset(m_Sidebar->VisibleWidth());

    filepanel::SetStructureLocked(IsFlowRunning());
    CloseMissingFilePanels();
    for (IFilePanel* panel : m_Docs.Panels())
        if (panel && panel->IsOpen())
            panel->Draw(nullptr);
    {
        filepanel::ClipboardResult result;
        while (filepanel::TakeClipboardResult(result))
            NotificationBus::Get().Post(result.ok ? NotificationBus::Level::Info
                : NotificationBus::Level::Warning, result.message);
    }
    TickAsyncReload();
    filepanel::SetAutoSaveEnabled(m_UiState.autosave);
    filepanel::TickAutoSave();
    DocumentSaveFailure saveFailure;
    while (docevents::TakeSaveFailure(saveFailure))
        WL_ERROR_TAG("SAVE", "{}: {}", saveFailure.path, saveFailure.error);
    {
        std::vector<NotificationBus::Message> notices;
        if (NotificationBus::Get().Drain(notices))
            for (const auto& n : notices)
            {
                if (n.level == NotificationBus::Level::Error)
                    WL_ERROR_TAG("NOTIFY", "{}", n.text);
                else if (n.level == NotificationBus::Level::Warning)
                    WL_WARN_TAG("NOTIFY", "{}", n.text);
                else
                    WL_INFO_TAG("NOTIFY", "{}", n.text);
            }
    }
    std::vector<DocumentChange> docChanges;
    DocumentChange docChange;
    while (docevents::TakeSavedChange(docChange))
        docChanges.push_back(std::move(docChange));
    if (!docChanges.empty())
    {
        // 联机运行期间暂存已保存的文档变更而不立即重载，待运行停止后再统一应用
        if (IsFlowRunning())
        {
            m_PendingDocChanges.insert(m_PendingDocChanges.end(),
                std::make_move_iterator(docChanges.begin()),
                std::make_move_iterator(docChanges.end()));
            WL_INFO_TAG("APP", "Live 运行中保存：{} 个变更等待停止后应用", (int)docChanges.size());
        }
        else if (!m_NewProjectPath.empty())
            ApplyDocumentChanges(docChanges);
        else if (!m_FileManager->GetRobotPath().empty())
            m_Workspace.Open(m_FileManager->GetRobotPath());
    }
    // 由环境变量驱动的单次自动化推流入口，按配置启动本地预览并开启后台正弦信号注入线程
    if (const char* ep = std::getenv("ROBOTUI_DRIVE"))
    {
        static bool driveStarted = false;
        if (!driveStarted && *ep && !m_NewProjectPath.empty() && drive::RunningNames().empty())
        {
            project::Model pm;
            project::GraphBundle gb;
            if (pm.Load(m_NewProjectPath) && pm.LoadGraph(pm.ActiveGraph(), gb))
            {
                driveStarted = true;
                const bool previewDrive = std::getenv("ROBOTUI_DRIVE_PREVIEW") != nullptr;
                drive::StartNamed(gb.name, gb, ep, previewDrive);
                if (previewDrive)
                {
                    m_Runtime.StartPreview(this);
                    WL_INFO_TAG("APP", "ROBOTUI_DRIVE_PREVIEW: runtime mode={}",
                        RuntimeManager::GlobalMode());
                }
                if (std::getenv("ROBOTUI_DRIVE_SINE"))
                {
                    m_DriveSineInjection = true;
                    m_DriveSineStop = false;
                    if (m_DriveSineThread.joinable())
                        m_DriveSineThread.join();
                    const std::string pipeName = gb.name;
                    const std::string padName = gb.inputs.empty()
                        ? std::string() : (gb.inputs.front().name + ".");
                    m_DriveSineThread = std::thread([this, pipeName, padName]() {
                        const double t0 = (double)GetTickCount64() / 1000.0;
                        while (!m_DriveSineStop.load() && !drive::RunningNames().empty())
                        {
                            const double t = (double)GetTickCount64() / 1000.0 - t0;
                            const double s = std::sin(t * 2.0 * 3.14159265);
                            drive::SetKeyNamed(pipeName, padName + "LSX", s);
                            drive::SetKeyNamed(pipeName, padName + "LSY", -s);
                            drive::SetKeyNamed(pipeName, padName + "LB", (s > 0) ? 1.0 : 0.0);
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        }
                    });
                }
            }
        }
    }
    // 记录进入窗口与面板绘制前的 ImGui 窗口栈深度，用于帧尾校验是否存在未闭合的窗口泄漏
    static int enterStack = -1;
    {
        ImGuiContext* ctx = ImGui::GetCurrentContext();
        enterStack = ctx ? ctx->CurrentWindowStack.Size : -1;
    }
    if (m_Sidebar && m_Sidebar->ConsumeFileOpen() && !m_Sidebar->SelectedFile().empty())
        OpenProjectFile(m_Sidebar->SelectedFile());
    m_Windows.ProcessLayoutReset(m_Docs, m_PluginMgr.get());
    const bool optionOpen = m_Windows.IsOpen("option");
    const bool optionFocused = optionOpen && m_OptionPanel && m_OptionPanel->IsWindowFocused();
    // 设置窗口失焦或关闭时终止快捷键录制并清理 ImGui 活动控件状态，防止按键捕获残留
    if (!optionFocused && m_OptionPanel && m_OptionPanel->IsCapturingShortcut())
        m_OptionPanel->CancelShortcutCapture();
    const bool capturingShortcut = m_OptionPanel && m_OptionPanel->IsCapturingShortcut();
    if (m_OptionPanel)
        m_ShortcutManager.SetCapturing(optionFocused || capturingShortcut);
    static bool s_OptionWasOpen = false;
    if (!optionOpen && s_OptionWasOpen && m_OptionPanel)
    {
        m_OptionPanel->CancelShortcutCapture();
        ImGui::ClearActiveID();
    }
    s_OptionWasOpen = optionOpen;
    m_ShortcutManager.Process();
    if (!m_ShortcutManager.IsCapturing() &&
        ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive())
    {
        IFilePanel* fp = filepanel::Focused();
        const bool shift = ImGui::GetIO().KeyShift;
        if (fp && ImGui::IsKeyPressed(ImGuiKey_W))
            fp->Close();
        if (fp && shift && ImGui::IsKeyPressed(ImGuiKey_S))
            fp->SaveAs();
    }
    if (m_RobotStatusOpen)
    {
        m_RobotStatusOpen = false;
        if (m_Sidebar)
            m_Sidebar->ShowView(Sidebar::View::RobotStatus);
    }
    if (m_Sidebar)
        m_Sidebar->Draw(nullptr);
    if (m_Sidebar)
        Walnut::Application::SetDockspaceLeftInset(m_Sidebar->VisibleWidth());
    input::DeviceRegistry::SetMainWindow(Walnut::Application::Get().GetWindowHandle());
    input::DeviceRegistry::Get().PumpMainThread();
    input::InputRuntime::Get().Tick();
    {
        std::map<std::string, float> fields;
        input::InputRuntime::Get().ApplyFirst(fields);
        for (auto& gf : m_GraphFiles)
            if (gf && gf->IsOpen())
                gf->FeedFields(fields);
    }

    m_Windows.DrawAll();
    {
        auto* lsm = m_ConfigManagers->GetLiveStreamManager();
        if (lsm) {
            // 每帧巡检实时流设备状态，检测到非预期断开时按预设重试次数自动触发重连
            for (int i = 0; i < lsm->GetItemCount(); ++i) {
                auto* s = lsm->GetDeviceByIndex(i);
                if (s && s->IsUnexpectedDisconnect()) {
                    WL_INFO_TAG("APP", "LiveStream auto-reconnect: {} — reconnecting", s->name);
                    s->TryOpen(std::max(0, s->retry));
                }
            }
        }
    }
    if (ImGuiContext* ctx = ImGui::GetCurrentContext())
    {
        if (enterStack >= 0 && ctx->CurrentWindowStack.Size > enterStack)
        {
            WL_ERROR_TAG("APP", "LayerLeak: entered with {} ended with {}",
                enterStack, ctx->CurrentWindowStack.Size);
            for (int i = enterStack; i < ctx->CurrentWindowStack.Size; ++i)
            {
                const ImGuiWindow* w = ctx->CurrentWindowStack[i].Window;
                WL_ERROR_TAG("APP", "  leaked [{}] '{}'", i, (w && w->Name) ? w->Name : "?");
            }
        }
    }
    if (m_RuntimePanel)
    {
        if (m_RobotState)
        {
            m_RobotState->SetSendFreqHz(m_RuntimePanel->SendFreqHz());
        }
        m_RuntimePanel->PublishChannels();
    }
    if (m_PluginMgr)
    {
        m_PluginMgr->OnUpdate(ImGui::GetIO().DeltaTime);
        protocol_runtime::Manager::Get().Tick(ImGui::GetIO().DeltaTime);
        m_PluginMgr->OnUIRender();
    }
    if (m_Onboarding)
        m_Onboarding->Draw(ImGui::GetIO().DeltaTime);
    filepanel::ClipboardRequestRef() = filepanel::ClipboardRequest::None;
    filepanel::ClipboardTargetRef().clear();
    filepanel::ClipboardTextRef().clear();
}

// ----------------------------------------------------------------------------
// 标题栏按钮与程序入口
// ----------------------------------------------------------------------------
// 绘制自定义标题栏图标按钮，无图标时回退为文本居中显示并处理禁用态与高亮提示
static bool TitlebarImageButton(const char* id, Walnut::Image* icon, const char* tooltip, bool enabled = true, const char* fallback = nullptr, bool active = false, float iconSize = 14.0f)
{
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    bool clicked = false;
    // 禁用态使用 Dummy 占位而非 InvisibleButton，保留布局矩形并避免触发点击交互
    if (enabled)
        clicked = ImGui::InvisibleButton("##tb", ImVec2(22.0f, 18.0f));
    else
        ImGui::Dummy(ImVec2(22.0f, 18.0f));
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active)
        dl->AddRectFilled(min, max, UI::Color::Accent(), 3.0f);
    else if (hovered)
        dl->AddRectFilled(min, max, IM_COL32(255, 255, 255, 28), 3.0f);
    const ImU32 tint = active ? IM_COL32(255, 255, 255, 255)
        : (!enabled ? (hovered ? IM_COL32(150, 150, 150, 255) : IM_COL32(110, 110, 110, 255))
            : (hovered ? IM_COL32(245, 245, 245, 255) : IM_COL32(215, 215, 215, 255)));
    if (icon)
        Icons::Draw(dl, icon, ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), iconSize, tint);
    else if (fallback)
    {
        const ImVec2 ts = ImGui::CalcTextSize(fallback);
        dl->AddText(ImVec2((min.x + max.x - ts.x) * 0.5f, (min.y + max.y - ts.y) * 0.5f), tint, fallback);
    }
    if (hovered && tooltip)
    {
        ImGui::BeginTooltip();
        if (enabled)
            ImGui::TextUnformatted(TR(tooltip));
        else
            ImGui::Text("%s  %s", TR(tooltip), TR("(unavailable)"));
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return clicked;
}

// 应用程序创建入口，优先处理无头诊断环境变量后初始化窗口规格并绑定标题栏与菜单栏回调
Walnut::Application* Walnut::CreateApplication(int argc, char** argv)
{
    Walnut::Log::Init();
    // 检测到流配置迁移环境变量时执行单次加载保存测试并立即退出进程，不进入 GUI 主循环
    if (const char* migrate = std::getenv("ROBOTUI_STREAM_MIGRATE"))
    {
        const std::string spec(migrate);
        const size_t bar = spec.find('|');
        if (bar != std::string::npos)
        {
            const std::string in = spec.substr(0, bar);
            const std::string out = spec.substr(bar + 1);
            LiveStream stream;
            const bool ok = LoadStreamFile(in, stream) && SaveStreamFile(out, stream);
            std::printf("[MIGRATE] %s -> %s : %s\n", in.c_str(), out.c_str(), ok ? "OK" : "FAILED");
            std::printf("[MIGRATE] url=%s transport=%s latency=%d decoder=%s codec=%s\n",
                stream.GetUrl().c_str(), stream.GetTransportName().c_str(), stream.latency,
                stream.GetDecoderName().c_str(), stream.GetCodecName().c_str());
            std::printf("[MIGRATE] pipeline=%s\n", stream.BuildPipelineString().c_str());
            std::fflush(stdout);
            std::exit(ok ? 0 : 1);
        }
    }
    // 检测到视频测试环境变量时离线验证 YAML 往返解析、管线展开及可选运行时推流后直接退出
    if (const char* vt = std::getenv("ROBOTUI_VIDEO_TEST"))
    {
        const std::string spec(vt);
        const size_t bar = spec.find('|');
        const std::string file = bar == std::string::npos ? spec : spec.substr(0, bar);
        std::string dir = bar == std::string::npos ? std::string() : spec.substr(bar + 1);
        if (dir.empty())
            dir = FileService::PathToUtf8(std::filesystem::u8path(file).parent_path());
        VideoGraph graph;
        std::vector<std::string> errors;
        bool ok = graph.LoadFile(file, &errors);
        if (ok)
        {
            VideoGraph round;
            std::vector<std::string> rerr;
            const bool rt = round.LoadFromText(graph.ToText(), &rerr);
            std::printf("[VIDEO] yaml_roundtrip=%s nodes=%d links=%d\n", rt ? "OK" : "FAILED",
                (int)round.nodes.size(), (int)round.links.size());
            for (const auto& e : rerr)
                std::printf("[VIDEO] roundtrip error: %s\n", e.c_str());
            ok = rt;
        }
        std::map<std::string, LiveStream> streams;
        for (const auto& n : graph.nodes)
        {
            if (n.type != VideoNodeType::Stream)
                continue;
            const auto sp = std::filesystem::u8path(dir) / std::filesystem::u8path(n.stream + ".stream");
            const std::string spUtf8 = FileService::PathToUtf8(sp);
            LiveStream ls;
            if (LoadStreamFile(spUtf8, ls))
            {
                std::snprintf(ls.name, sizeof(ls.name), "%s", n.stream.c_str());
                streams[n.stream] = ls;
            }
            else
            {
                errors.push_back("加载 .stream 失败: " + spUtf8);
            }
        }
        std::string pipeline;
        if (ok)
            ok = VideoRuntime::Expand(graph, streams, pipeline, errors);
        std::printf("[VIDEO] %s\n", ok ? "EXPAND OK" : "EXPAND FAILED");
        std::printf("[VIDEO] pipeline=%s\n", pipeline.c_str());
        for (const auto& e : errors)
            std::printf("[VIDEO] error: %s\n", e.c_str());
        if (ok && std::getenv("ROBOTUI_VIDEO_TEST_RUN"))
        {
            VideoRuntime rt;
            std::vector<std::string> runErr;
            ok = rt.Start(graph, streams, runErr);
            std::printf("[VIDEO] start=%s\n", ok ? "OK" : "FAILED");
            for (const auto& e : runErr)
                std::printf("[VIDEO] run error: %s\n", e.c_str());
            if (ok)
            {
                std::this_thread::sleep_for(std::chrono::seconds(3));
                rt.Update();
                for (const auto& s : rt.Sinks())
                    std::printf("[VIDEO] sink %s role=%s frames=%lld\n",
                        s.name.c_str(), s.role.c_str(), rt.PreviewFrameCount(s.name));
                std::printf("[VIDEO] lastError=%s\n", rt.LastError().c_str());
                rt.Stop();
            }
        }
        std::fflush(stdout);
        std::exit(ok ? 0 : 1);
    }
    if (argc > 1 && argv && argv[1] && argv[1][0])
        g_StartupProjectPath = argv[1];
    Walnut::ApplicationSpecification spec;
    spec.Name = ROBOTUI_APP_NAME;
    spec.Version = ROBOTUI_VERSION_DISPLAY;
    spec.CustomTitlebar = true;
    spec.CenterWindow = true;
    spec.IconPath = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\Kernel.png";
    Walnut::Application* app = new Walnut::Application(spec);
    WL_INFO_TAG("APP", "Robot UI application created");
    std::shared_ptr<Robot_UI_Layer> uiLayer = std::make_shared<Robot_UI_Layer>();
    app->PushLayer(uiLayer);
    // 绑定应用关闭回调释放标题栏图标资源，确保主层资源在应用关闭流程中及时清理
    app->SetShutdownCallback([uiLayer]() { uiLayer->ReleaseTitlebarIcons(); });
    // 绘制标题栏快捷工具按钮并汇总区域及悬停状态，供框架判定标题栏拖拽与交互命中
    app->SetTitlebarIconsCallback([uiLayer]() {
        bool hovered = false;
        auto shortcutTip = [uiLayer](const char* base, int action) {
            std::string tip = base;
            const std::string hint = uiLayer->GetShortcutManager().GetShortcutHint(action);
            if (!hint.empty())
                tip += " (" + hint + ")";
            return tip;
            };
        const std::string tipNew = shortcutTip("新建工程", ShortcutManager::ACT_FILE_NEW);
        const std::string tipOpen = shortcutTip("打开工程", ShortcutManager::ACT_FILE_OPEN);
        const std::string tipSave = shortcutTip("保存工程", ShortcutManager::ACT_FILE_SAVE);
        const std::string tipUndo = shortcutTip("撤销", ShortcutManager::ACT_UNDO);
        const std::string tipRedo = shortcutTip("重做", ShortcutManager::ACT_REDO);
        auto undoAny = [uiLayer]() { uiLayer->Undo(); };
        auto redoAny = [uiLayer]() { uiLayer->Redo(); };
        auto canUndoAny = [uiLayer]() { return uiLayer->CanUndo(); };
        auto canRedoAny = [uiLayer]() { return uiLayer->CanRedo(); };
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 0.0f));
        if (TitlebarImageButton("back", uiLayer->ToolbarIcon(0), "回退", uiLayer->CanGoBack()))
            uiLayer->GoBack();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("fwd", uiLayer->ToolbarIcon(1), "前进", uiLayer->CanGoForward()))
            uiLayer->GoForward();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        if (TitlebarImageButton("new", uiLayer->ToolbarIcon(6), tipNew.c_str()))
            uiLayer->FileNew();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("open", uiLayer->ToolbarIcon(2), tipOpen.c_str()))
            uiLayer->FileOpen();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("save", uiLayer->ToolbarIcon(3), tipSave.c_str()))
            uiLayer->FileSave();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        if (TitlebarImageButton("undo", uiLayer->ToolbarIcon(4), tipUndo.c_str(), canUndoAny()))
            undoAny();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("redo", uiLayer->ToolbarIcon(5), tipRedo.c_str(), canRedoAny()))
            redoAny();
        uitargets::UnionLastItem("titlebar.fileops");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        const bool simRunning = uiLayer->IsSimulatingAny();
        if (TitlebarImageButton("simulate", uiLayer->ToolbarIcon(simRunning ? 9 : 7),
            simRunning ? "停止本地预览" : "本地预览（不发送数据）", true,
            simRunning ? "停止" : "预览"))
            uiLayer->ToggleSimulate();
        uitargets::SetLastItem("titlebar.preview");
        uitargets::UnionLastItem("titlebar.run");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        const bool flowRunning = uiLayer->IsFlowRunning();
        if (TitlebarImageButton("runvideo", uiLayer->ToolbarIcon(flowRunning ? 9 : 8),
            flowRunning ? "停止联机运行" : "联机运行（真实连接 + 工程视频图）", true,
            flowRunning ? "停止" : "联机"))
            uiLayer->ToggleVideoRun();
        uitargets::SetLastItem("titlebar.live");
        uitargets::UnionLastItem("titlebar.run");
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        {
            const bool on = uiLayer->IsYamlVisible();
            if (TitlebarImageButton("yaml", uiLayer->ToolbarIcon(10),
                "所有文件显示/隐藏 YAML", true, nullptr, on, 17.0f))
                uiLayer->SetAllYamlVisible(!on);
            uitargets::UnionLastItem("titlebar.run");
            hovered = hovered || ImGui::IsItemHovered();
        }
        ImGui::PopStyleVar(2);
        return hovered;
        });
    // 构建顶层菜单栏并将折叠菜单项边界并入 titlebar.menu 目标区域以配合自定义标题栏布局
    app->SetMenubarCallback([app, uiLayer]()
        {
            const ShortcutManager& sm = uiLayer->GetShortcutManager();
            const std::string hNew = sm.GetShortcutHint(ShortcutManager::ACT_FILE_NEW);
            const std::string hOpen = sm.GetShortcutHint(ShortcutManager::ACT_FILE_OPEN);
            const std::string hSave = sm.GetShortcutHint(ShortcutManager::ACT_FILE_SAVE);
            const std::string hSaveAs = sm.GetShortcutHint(ShortcutManager::ACT_FILE_SAVEAS);
            const std::string hUndo = sm.GetShortcutHint(ShortcutManager::ACT_UNDO);
            const std::string hRedo = sm.GetShortcutHint(ShortcutManager::ACT_REDO);
            const std::string hOption = sm.GetShortcutHint(ShortcutManager::ACT_TOGGLE_OPTION);
            const std::string hMonitor = sm.GetShortcutHint(ShortcutManager::ACT_TOGGLE_MONITORWALL);
            const std::string hAbout = sm.GetShortcutHint(ShortcutManager::ACT_TOGGLE_ABOUT);
            if (ImGui::BeginMenu(TR("File")))
            {
                if (ImGui::MenuItem(TR("New Workspace"), hNew.c_str()))
                {
                    uiLayer->FileNew();
                }
                if (ImGui::MenuItem(TR("Close Workspace")))
                {
                    uiLayer->CloseWorkspaceRequest();
                }
                ImGui::Separator();
                if (ImGui::MenuItem(TR("Save"), hSave.c_str()))
                {
                    uiLayer->FileSave();
                }
                if (ImGui::MenuItem(TR("Save As"), hSaveAs.c_str()))
                {
                    uiLayer->FileSaveAs();
                }
                // 仅当存在待应用文档变更且联机流程未运行时才开放菜单项供手动立即应用
                if (uiLayer->PendingDocumentChangeCount() > 0)
                {
                    ImGui::Separator();
                    ImGui::TextDisabled(TR("%d change(s) pending apply"),
                        (int)uiLayer->PendingDocumentChangeCount());
                    if (ImGui::MenuItem(TR("Apply Pending Changes"),
                        nullptr, false, !uiLayer->IsFlowRunning()))
                        uiLayer->ApplyPendingDocumentChanges();
                }
                ImGui::Separator();
                if (ImGui::BeginMenu(TR("Open")))
                {
                    int idx = 0;
                    const auto& recentFiles = uiLayer->GetFileManager()->GetRecentFiles();
                    for (const auto& f : recentFiles)
                    {
                        // 同时兼容正斜杠与反斜杠路径分隔符提取文件名，避免跨平台路径格式差异
                        size_t slash = f.find_last_of("\\/");
                        std::string label = (slash != std::string::npos) ? f.substr(slash + 1) : f;
                        ImGui::PushID(idx++);
                        if (ImGui::MenuItem(label.c_str()))
                        {
                            uiLayer->GetFileManager()->SetRobotPath(f);
                            uiLayer->GetFileManager()->MarkRobotClean();
                            uiLayer->OpenWorkspace(f);
                        }
                        ImGui::PopID();
                        if (ImGui::BeginPopupContextItem())
                        {
                            if (ImGui::MenuItem(TR("Remove from list")))
                                uiLayer->GetFileManager()->RemoveRecentFile(f);
                            ImGui::EndPopup();
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", f.c_str());
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(TR("Open Workspace..."), hOpen.c_str()))
                    {
                        uiLayer->FileOpen();
                    }
                    ImGui::EndMenu();
                }
                if (ImGui::MenuItem(TR("Exit")))
                {
                    app->Close();
                }
                ImGui::EndMenu();
            }
            else
            {
                uitargets::UnionLastItem("titlebar.menu");
            }
            if (ImGui::BeginMenu(TR("Edit")))
            {
                if (ImGui::MenuItem(TR("Undo"), hUndo.c_str()))
                {
                    // 存在焦点文件面板时仅转发至该面板的撤销重做，无焦点面板时才回退至应用级操作
                    if (IFilePanel* fp = filepanel::Focused()) { if (fp->CanUndo()) fp->Undo(); }
                    else uiLayer->Undo();
                }
                if (ImGui::MenuItem(TR("Redo"), hRedo.c_str()))
                {
                    if (IFilePanel* fp = filepanel::Focused()) { if (fp->CanRedo()) fp->Redo(); }
                    else uiLayer->Redo();
                }
                ImGui::EndMenu();
            }
            else
            {
                uitargets::UnionLastItem("titlebar.menu");
            }
            if (ImGui::BeginMenu(TR("Tool")))
            {
                if (ImGui::MenuItem(TR("Option"), hOption.c_str()))
                {
                    uiLayer->ShowOption();
                }
                ImGui::Separator();
                if (ImGui::MenuItem(TR("Reset Layout")))
                {
                    WL_INFO_TAG("APP", "menu: Reset Layout clicked");
                    uiLayer->RequestLayoutReset();
                }
                if (ImGui::MenuItem(TR("Open Log Folder")))
                    uiLayer->OpenLogFolder();
                ImGui::Separator();
                if (uiLayer->IsVideoGraphRunning())
                {
                    if (ImGui::MenuItem(TR("Stop Video Graph")))
                        uiLayer->StopVideoGraph();
                }
                else if (ImGui::MenuItem(TR("Run Video Graph")))
                {
                    uiLayer->StartVideoGraph();
                }
                if (ImGui::MenuItem(TR("Monitor Wall"), hMonitor.c_str()))
                    uiLayer->ShowMonitorWall();
                ImGui::EndMenu();
            }
            else
            {
                uitargets::UnionLastItem("titlebar.menu");
            }
            if (ImGui::BeginMenu(TR("Help")))
            {
                if (ImGui::MenuItem("新手引导"))
                    uiLayer->ShowOnboarding();
                ImGui::Separator();
                if (ImGui::MenuItem(TR("About"), hAbout.c_str()))
                {
                    uiLayer->ShowAbout();
                }
                ImGui::EndMenu();
            }
            else
            {
                uitargets::UnionLastItem("titlebar.menu");
            }
        });
    return app;
}
