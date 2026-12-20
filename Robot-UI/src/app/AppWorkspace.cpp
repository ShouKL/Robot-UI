// ============================================================================
// File   : Robot-UI/src/app/AppWorkspace.cpp
// Module : App / Workspace
// Brief  : 实现工程工作区的加载、关闭、保存、重载及文件对话框交互流程
// Details:
//   - 通过 LoadRobotFile 与 CloseWorkspace 管理工程加载、运行时停机及缩略图扫描
//   - 实现 SaveRobotFile 及文件新建/打开/保存流程，调用 SaveService 完成清单落盘
//   - 提供内核配置读写、ApplyUIState 状态恢复及 SyncWorkspaceDir 插件目录同步
// ============================================================================
#include "app/App.h"
#include "ui/editors/AssetEditor.h"
#include "ui/panels/RuntimePanel.h"
#include "app/ConfigManagers.h"
#include "runtime/bus/RobotStateView.h"
#include "plugin/PluginManager.h"
#include "ui/panels/SidebarPanel.h"
#include "ui/panels/PluginDetailPanel.h"
#include "ui/panels/MonitorWallPanel.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/panels/TerminalPanel.h"
#include "Walnut\Application.h"
#include "core/ClipboardService.h"
#include "core/StringUtil.h"
#include "platform/FileService.h"
#include "core/NotificationBus.h"
#include "document/EditorRegistry.h"
#include "ui/editors/LogicEditor.h"
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProjectEditor.h"
#include "ui/editors/VideoEditor.h"
#include "core/SettingsService.h"
#include "platform/FileDialog.h"
#include "platform/RecentFileService.h"
#include "platform/SaveService.h"
#include "ui/common/WorkspaceThumbCache.h"
#include "model/ProjectModel.h"
#include "model/ProtocolModel.h"
#include "model/StreamModel.h"
#include "model/VideoGraphModel.h"
#include "runtime/comm/DriveRuntime.h"
#include "ui/common/Style.h"
#include <yaml-cpp/yaml.h>
#include <cstdio>
#include <filesystem>

// ----------------------------------------------------------------------------
// 工作区关闭与加载
// ----------------------------------------------------------------------------
// 关闭当前工作区并按序停用视频图、运行时链路及文档状态
void Robot_UI_Layer::CloseWorkspace()
{
    // 先停止视频图、运行时与驱动链路，再清理文档和工作区模型
    StopVideoGraph();
    m_Runtime.Stop();
    if (m_RuntimePanel)
    {
        m_RuntimePanel->StopPreview();
        m_RuntimePanel->Disconnect();
        m_RuntimePanel->LoadProject("");
    }
    if (m_RobotState)
        m_RobotState->UnlinkAll();
    for (const auto& n : drive::RunningNames())
        drive::StopNamed(n);
    m_Docs.CloseAll();
    m_WorkspaceModel.Clear();
    m_NewProjectPath.clear();
    m_PendingDocChanges.clear();
    m_VideoGraphPath.clear();
    m_VideoGraph = VideoGraph{};
    m_VideoStreams.clear();
    if (m_Sidebar)
        m_Sidebar->SetWorkspaceRoot("");
    if (m_FileManager)
    {
        m_FileManager->SetRobotPath("");
        m_FileManager->MarkRobotClean();
    }
    WL_INFO_TAG("WORKSPACE", "close");
}

// 解析新版工程入口文件并加载图传流、视频图与启动预热资源
void Robot_UI_Layer::LoadRobotFile(const std::string& path)
{
    Walnut::Application::SetSplashProgress(0.35f, TR("Loading Workspace"));
    Walnut::Application::PumpSplash();
    StopVideoGraph();
    if (m_RuntimePanel)
        m_RuntimePanel->StopPreview();
    m_Runtime.Stop();
    m_PendingDocChanges.clear();
    m_VideoStreams.clear();
    m_VideoGraph = VideoGraph{};
    m_VideoGraphPath.clear();
    {
        const std::string entry = ConfigSerializer::ResolveProjectEntry(path);
        std::error_code ec;
        if (!entry.empty() && std::filesystem::is_regular_file(entry, ec))
        {
            if (m_WorkspaceModel.Load(entry))
            {
                // 仅在切换至不同工程目录时关闭全部已打开文档
                if (!m_NewProjectPath.empty())
                {
                    std::error_code dirEc;
                    const auto oldDir = std::filesystem::u8path(m_NewProjectPath).parent_path();
                    const auto newDir = std::filesystem::u8path(entry).parent_path();
                    if (!std::filesystem::equivalent(oldDir, newDir, dirEc) && oldDir != newDir)
                        m_Docs.CloseAll();
                }
                const project::Model& probe = m_WorkspaceModel.Project();
                m_NewProjectPath = entry;
                m_Workspace.SetRoot(entry);
                m_FileManager->SetRobotPath(entry);
                m_FileManager->MarkRobotClean();
                m_FileManager->AddRecentFile(entry);
                if (m_Sidebar) m_Sidebar->SetWorkspaceRoot(entry);
                if (m_RuntimePanel) m_RuntimePanel->LoadProject(entry);
                if (m_ConfigManagers && !probe.Streams().empty())
                {
                    std::vector<LiveStream> streams;
                    for (const auto& se : probe.Streams())
                    {
                        if (se.streamFile.empty())
                            continue;
                        const auto sp = std::filesystem::u8path(probe.Dir()) /
                            std::filesystem::u8path(se.streamFile);
                        LiveStream ls;
                        if (!LoadStreamFile(FileService::PathToUtf8(sp), ls))
                            continue;
                        // 用清单中的流名称覆盖流文件内名称并注册到图传配置
                        std::snprintf(ls.name, sizeof(ls.name), "%s", se.name.c_str());
                        WL_INFO_TAG("APP", "图传 {} <- {} ({})", se.name, FileService::PathToUtf8(sp.filename()),
                            ls.GetUrl());
                        m_VideoStreams[se.name] = ls;
                        streams.push_back(ls);
                    }
                    if (!streams.empty())
                        if (auto* lsm = m_ConfigManagers->GetLiveStreamManager())
                            lsm->LoadItems(streams);
                }
                m_VideoGraphPath.clear();
                if (!probe.VideoFile().empty())
                {
                    const auto vp = std::filesystem::u8path(probe.Dir()) /
                        std::filesystem::u8path(probe.VideoFile());
                    m_VideoGraphPath = FileService::PathToUtf8(vp);
                    std::vector<std::string> verr;
                    if (m_VideoGraph.LoadFile(m_VideoGraphPath, &verr))
                    {
                        WL_INFO_TAG("APP", "视频图 {}: {} 节点 / {} 连线",
                            probe.VideoFile(), (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
                    }
                    else
                    {
                        m_VideoGraph = VideoGraph{};
                        for (const auto& e : verr)
                            WL_WARN_TAG("VIDEO", "{}: {}", probe.VideoFile(), e);
                    }
                }
                // 设置环境变量 ROBOTUI_VIDEO_AUTORUN 时自动启动非空视频图
                if (std::getenv("ROBOTUI_VIDEO_AUTORUN") && !m_VideoGraph.Empty())
                    StartVideoGraph();
                // 仅在启动画面激活期间更新进度并预热工作区缩略图与图面板
                if (Walnut::Application::HasSplash())
                {
                    Walnut::Application::SetSplashProgress(0.5f, TR("Prewarming Assets"));
                    WorkspaceThumbs::Get().Scan(probe.Dir());
                    PrewarmGraphPanels(probe.Dir());
                }
                WL_INFO_TAG("APP", "New-style project opened: {} ('{}', {} 条数传, {} 路图传)",
                    entry, probe.Name(),
                    (int)probe.Graphs().size(), (int)probe.Streams().size());
                return;
            }
        }
    }
    // 不再兼容旧格式工程，加载失败后从最近文件列表中移除该路径
    WL_WARN_TAG("APP", "不是新格式工程，已不再支持旧格式：{}", path);
    m_FileManager->RemoveRecentFile(path);
}

// ----------------------------------------------------------------------------
// 运行时与视频资源热重载
// ----------------------------------------------------------------------------
// 重载工程运行时配置并按重载前状态恢复预览或通信连接
void Robot_UI_Layer::ReloadRuntimeConfig()
{
    if (m_NewProjectPath.empty() || !m_RuntimePanel)
        return;
    const bool wasPreview = m_Runtime.IsPreview();
    // 先记录非预览态活动链路名再全量停止，重载后用于重连恢复
    std::vector<std::string> running;
    for (const auto& n : drive::RunningNames())
        if (!drive::IsPreviewNamed(n))
            running.push_back(n);
    for (const auto& n : drive::RunningNames())
        drive::StopNamed(n);
    m_WorkspaceModel.Load(m_NewProjectPath);
    m_RuntimePanel->LoadProject(m_NewProjectPath);
    if (wasPreview)
    {
        m_RuntimePanel->StartPreview();
        m_Runtime.StartPreview(this);
    }
    else if (!running.empty())
        m_RuntimePanel->ReconnectNames(running);
    for (auto& gf : m_GraphFiles)
        if (gf && gf->IsOpen())
            gf->ReloadInputs();
    WL_INFO_TAG("WORKSPACE", "reload scope=runtime links={}", (int)running.size());
}

// 重载图传流与视频图配置，若原处于运行或预览态则重启视频图
void Robot_UI_Layer::ReloadVideoResources()
{
    if (m_NewProjectPath.empty())
        return;
    project::Model probe;
    const project::Model* src = &probe;
    // 工程路径匹配时复用内存模型，否则临时从磁盘读取工程配置
    if (m_WorkspaceModel.Path() == m_NewProjectPath)
        src = &m_WorkspaceModel.Project();
    else if (!probe.Load(m_NewProjectPath))
        return;
    const bool wasVideo = IsVideoGraphRunning();
    StopVideoGraph();
    m_VideoStreams.clear();
    std::vector<LiveStream> streams;
    for (const auto& se : src->Streams())
    {
        if (se.streamFile.empty())
            continue;
        const auto sp = std::filesystem::u8path(src->Dir()) / std::filesystem::u8path(se.streamFile);
        LiveStream ls;
        if (!LoadStreamFile(FileService::PathToUtf8(sp), ls))
            continue;
        std::snprintf(ls.name, sizeof(ls.name), "%s", se.name.c_str());
        m_VideoStreams[se.name] = ls;
        streams.push_back(ls);
    }
    if (m_ConfigManagers)
        if (auto* lsm = m_ConfigManagers->GetLiveStreamManager())
            lsm->LoadItems(streams);
    m_VideoGraphPath.clear();
    m_VideoGraph = VideoGraph{};
    if (!src->VideoFile().empty())
    {
        const auto vp = std::filesystem::u8path(src->Dir()) / std::filesystem::u8path(src->VideoFile());
        m_VideoGraphPath = FileService::PathToUtf8(vp);
        std::vector<std::string> errors;
        if (!m_VideoGraph.LoadFile(m_VideoGraphPath, &errors))
        {
            m_VideoGraph = VideoGraph{};
            for (const auto& e : errors)
                WL_WARN_TAG("VIDEO", "{}: {}", src->VideoFile(), e);
        }
    }
    if (wasVideo || m_Runtime.IsPreview())
        StartVideoGraph();
    WL_INFO_TAG("WORKSPACE", "reload scope=video");
}

// 全量重开当前工作区并恢复通信链路、预览模式与视频图运行
void Robot_UI_Layer::ReloadWorkspace()
{
    if (m_NewProjectPath.empty())
        return;
    const bool wasPreview = m_Runtime.IsPreview();
    const bool wasVideo = IsVideoGraphRunning();
    std::vector<std::string> running;
    for (const auto& n : drive::RunningNames())
        if (!drive::IsPreviewNamed(n))
            running.push_back(n);
    for (const auto& n : drive::RunningNames())
        drive::StopNamed(n);
    m_Workspace.Open(m_NewProjectPath);
    if (m_RuntimePanel && !wasPreview && !running.empty())
        m_RuntimePanel->ReconnectNames(running);
    if (wasPreview && m_RuntimePanel)
    {
        m_RuntimePanel->StartPreview();
        m_Runtime.StartPreview(this);
    }
    if (wasPreview || wasVideo)
        StartVideoGraph();
    for (auto& gf : m_GraphFiles)
        if (gf && gf->IsOpen())
            gf->ReloadInputs();
    WL_INFO_TAG("WORKSPACE", "reload scope=all links={}", (int)running.size());
}

// ----------------------------------------------------------------------------
// 工程与核配置持久化
// ----------------------------------------------------------------------------
// 新建或保存新版工作区清单文件并通过 SaveService 落盘
bool Robot_UI_Layer::SaveRobotFile(const std::string& path)
{
    const std::string target = path.empty() ? m_NewProjectPath : path;
    // 尚无当前工程路径时以目标文件名作为工程名创建新清单
    if (m_NewProjectPath.empty())
    {
        if (target.empty())
        {
            WL_WARN_TAG("APP", "没有工作区路径，无法保存");
            return false;
        }
        project::Model pm;
        pm.SetName(FileService::PathToUtf8(std::filesystem::u8path(target).stem()));
        const std::string text = pm.SerializeManifest(target);
        const uint64_t gen = SaveService::Get().Submit(DocumentKind::Rbt, target, text);
        if (text.empty() || gen == 0)
        {
            WL_ERROR_TAG("APP", "新建工作区失败：{}", target);
            return false;
        }
        // 提交异步保存后立即 Flush 并查询写入结果以同步确认落盘
        SaveService::Get().Flush();
        bool ok = false;
        std::string error;
        if (!SaveService::Get().QueryResult(target, gen, ok, error) || !ok)
        {
            WL_ERROR_TAG("APP", "新建工作区失败：{}: {}", target, error);
            return false;
        }
        m_NewProjectPath = target;
        if (m_FileManager)
        {
            m_FileManager->SetRobotPath(target);
            m_FileManager->MarkRobotClean();
            m_FileManager->AddRecentFile(target);
        }
        if (m_Sidebar) m_Sidebar->SetWorkspaceRoot(target);
        WL_INFO_TAG("APP", "New-style workspace created: {}", target);
        return true;
    }
    project::Model pm;
    if (!pm.Load(m_NewProjectPath))
    {
        WL_ERROR_TAG("APP", "读取当前工程失败：{}", m_NewProjectPath);
        return false;
    }
    // 以路径等价性判定是否为另存为，路径变更时更新当前工程根路径
    bool sameFile = true;
    if (!path.empty())
    {
        std::error_code ec;
        sameFile = std::filesystem::equivalent(std::filesystem::u8path(path),
            std::filesystem::u8path(m_NewProjectPath), ec);
    }
    const std::string text = pm.SerializeManifest(target);
    const uint64_t gen = SaveService::Get().Submit(DocumentKind::Rbt, target, text);
    if (text.empty() || gen == 0)
    {
        WL_ERROR_TAG("APP", "保存工程失败：{}", target);
        return false;
    }
    SaveService::Get().Flush();
    bool ok = false;
    std::string error;
    if (!SaveService::Get().QueryResult(target, gen, ok, error) || !ok)
    {
        WL_ERROR_TAG("APP", "保存工程失败：{}: {}", target, error);
        return false;
    }
    if (!sameFile)
    {
        m_NewProjectPath = target;
        if (m_FileManager) m_FileManager->SetRobotPath(target);
        if (m_Sidebar) m_Sidebar->SetWorkspaceRoot(target);
    }
    if (m_FileManager) m_FileManager->AddRecentFile(target);
    WL_INFO_TAG("APP", "New-style workspace saved: {}", target);
    return true;
}

// 读取应用核配置文件并恢复窗口状态、最近文件、快捷键与插件
void Robot_UI_Layer::LoadKernelFile(const std::string& path)
{
    UIState uiState;
    std::string error;
    if (!ConfigSerializer::LoadKernel(path, uiState, &error))
    {
        WL_TRACE_TAG("APP", "Kernel not loaded ({}): {}", path, error);
        return;
    }
    m_UiState.sidebar_bag = uiState.sidebar_bag;
    m_UiState.toolbox_layout = uiState.toolbox_layout;
    m_UiState.open_files = uiState.open_files;
    m_UiState.active_file = uiState.active_file;
    m_UiState.onboarding_version = uiState.onboarding_version;
    // 将核配置中存储的工程路径与最近文件列表还原为绝对路径
    if (!uiState.robot_path.empty())
        m_FileManager->SetRobotPath(FileManager::ToAbsolutePath(uiState.robot_path));
    m_FileManager->SetRobotDirty(uiState.robot_dirty);
    {
        std::vector<std::string> absRecent;
        for (const auto& f : uiState.recent_files)
            absRecent.push_back(FileManager::ToAbsolutePath(f));
        m_FileManager->SetRecentFiles(absRecent);
    }
    m_FileManager->MarkKernelClean();
    ApplyUIState(uiState);
    if (!uiState.software_shortcuts_yaml.empty())
        m_ShortcutManager.LoadSoftwareBindingsFromYaml(uiState.software_shortcuts_yaml);
    if (m_PluginMgr)
        m_PluginMgr->SetDisabledPlugins(uiState.disabled_plugins);
    WL_INFO_TAG("APP", "Kernel loaded: {}", path);
}

// 汇总界面布局、快捷键与插件启停状态并持久化到核配置文件
void Robot_UI_Layer::SaveKernelFile(const std::string& path)
{
    UIState uiState;
    uiState.sidebar_bag = m_UiState.sidebar_bag;
    uiState.toolbox_layout = m_UiState.toolbox_layout;
    uiState.autosave = m_UiState.autosave;
    uiState.onboarding_version = m_UiState.onboarding_version;
    uiState.about_open = m_Windows.IsOpen("about");
    uiState.option_open = m_Windows.IsOpen("option");
    uiState.live_streamer_open = m_ConfigManagers->GetLiveStreamerOpen();
    uiState.robot_status_open = m_RobotStatusOpen;
    uiState.notification_open = m_Windows.IsOpen("terminal");
    uiState.terminal_open = m_Windows.IsOpen("terminal");
    uiState.monitor_wall_open = m_Windows.IsOpen("monitor_wall");
    if (m_ConfigManagers && m_ConfigManagers->GetNodeGraph()) {
        uiState.node_left_side_width = m_ConfigManagers->GetNodeGraph()->GetLeftSideWidth();
        uiState.node_right_side_width = m_ConfigManagers->GetNodeGraph()->GetRightSideWidth();
    }
    // 工程路径与最近文件列表在写入核配置前统一转为相对路径
    uiState.robot_path = FileManager::ToRelativePath(m_FileManager->GetRobotPath());
    uiState.robot_dirty = m_FileManager->IsRobotDirty();
    uiState.recent_files.clear();
    for (const auto& f : m_FileManager->GetRecentFiles())
        uiState.recent_files.push_back(FileManager::ToRelativePath(f));
    uiState.software_shortcuts_yaml = m_ShortcutManager.GetSoftwareBindingsYaml();
    if (m_PluginMgr)
        uiState.enabled_plugins = m_PluginMgr->GetEnabledPluginNames();
    if (m_PluginMgr)
        uiState.disabled_plugins = m_PluginMgr->GetDisabledPluginNames();
    std::string error;
    if (!ConfigSerializer::SaveKernel(path, uiState, &error))
    {
        WL_ERROR_TAG("APP", "Failed to save kernel: {} - {}", path, error);
        return;
    }
    m_FileManager->MarkKernelClean();
    WL_INFO_TAG("APP", "Kernel saved: {}", path);
}

// ----------------------------------------------------------------------------
// 文件菜单与界面状态同步
// ----------------------------------------------------------------------------
// 停止链路并重置全部工作区与编辑器配置为默认空白状态
void Robot_UI_Layer::FileNew()
{
    WL_INFO_TAG("APP", "FileNew: begin");
    // 先停止并等待输入线程退出再清理状态，结束时按原状态尝试重启
    bool wasRunning = m_InputThread.joinable();
    m_Running = false;
    if (m_InputThread.joinable())
        m_InputThread.join();
    WL_INFO_TAG("APP", "FileNew: gamepad stopped");
    for (const std::string& name : drive::RunningNames())
        drive::StopNamed(name);
    WL_INFO_TAG("APP", "FileNew: drive links stopped");
    if (m_RobotState) m_RobotState->UnlinkAll();
    WL_INFO_TAG("APP", "FileNew: legacy links unlinked");
    m_NewProjectPath.clear();
    StopVideoGraph();
    m_VideoGraphPath.clear();
    m_VideoGraph = VideoGraph{};
    m_VideoStreams.clear();
    m_FileManager->SetRobotPath("");
    m_FileManager->MarkRobotClean();
    m_FileManager->ClearRecentFiles();
    if (m_Sidebar)
        m_Sidebar->SetWorkspaceRoot("");
    SyncWorkspaceDir();
    m_ConfigManagers->GetLogicGraphEditor().ResetToDefault();
    m_ConfigManagers->GetLiveStreamManager()->ResetToDefault();
    WL_INFO_TAG("APP", "FileNew: live streams reset");
    if (wasRunning) {
        m_Running = true;
        try {
            m_InputThread = std::thread(&Robot_UI_Layer::InputRoutine, this);
        }
        catch (const std::exception& e) {
            WL_WARN_TAG("APP", "FileNew: failed to restart input thread: {}", e.what());
        }
    }
    WL_INFO_TAG("APP", "New file created");
}

// 弹出目录选择框并打开选定的工作区文件夹
void Robot_UI_Layer::FileOpen()
{
    const std::string folder = filedialog::PickFolder(
        "Open Robot UI workspace", FileManager::GetExeDir() + "..\\..\\..\\asset\\file");
    if (folder.empty())
        return;
    m_Workspace.Open(folder);
}

// 优先保存当前聚焦的文档面板，无聚焦面板时保存或另存为工作区
void Robot_UI_Layer::FileSave()
{
    if (IFilePanel* focused = filepanel::Focused())
    {
        if (focused->SaveNow())
            WL_INFO_TAG("APP", "已保存 {}", focused->PanelPath());
        else
            WL_WARN_TAG("APP", "保存失败 {}", focused->PanelPath());
        return;
    }
    if (!m_FileManager->HasRobotPath())
    {
        FileSaveAs();
        return;
    }
    SaveRobotFile(m_FileManager->GetRobotPath());
}

// 选择目标目录并将工作区另存为与目录同名的 .rbt 工程文件
void Robot_UI_Layer::FileSaveAs()
{
    namespace fs = std::filesystem;
    const std::string folder = filedialog::PickFolder(
        "Choose a folder for this workspace",
        FileManager::GetExeDir() + "..\\..\\..\\asset\\file");
    if (folder.empty())
        return;
    const fs::path dir = fs::u8path(folder);
    const std::string name = FileService::PathToUtf8(dir.filename());
    // 目录名为空代表选择了磁盘根目录，弹窗提示并中止保存
    if (name.empty())
    {
        MessageBoxW(GetActiveWindow(),
            L"Cannot save to a drive root. Pick a folder.",
            L"Save Failed", MB_OK | MB_ICONWARNING);
        return;
    }
    const fs::path entry = dir / fs::u8path(name + ".rbt");
    const std::string entryUtf8 = FileService::PathToUtf8(entry);
    std::error_code ec;
    if (fs::exists(entry, ec))
    {
        const std::string msg = std::string("This folder already contains ") +
            FileService::PathToUtf8(entry.filename()) +
            ".\n\nOverwrite the entry file and its section files?";
        // 目标 .rbt 已存在时将 UTF-8 提示转为宽字符弹窗确认覆盖
        const int answer = MessageBoxW(GetActiveWindow(),
            rui::Utf8ToWide(msg).c_str(),
            L"Workspace Exists", MB_YESNO | MB_ICONQUESTION);
        if (answer != IDYES)
            return;
    }
    if (!SaveRobotFile(entryUtf8))
    {
        MessageBoxW(GetActiveWindow(),
            L"Failed to write the workspace.",
            L"Save Failed", MB_OK | MB_ICONERROR);
        return;
    }
    const std::string okMsg = std::string("Workspace saved to:\n") + FileService::PathToUtf8(dir);
    MessageBoxW(GetActiveWindow(),
        rui::Utf8ToWide(okMsg).c_str(),
        L"Save Success", MB_OK | MB_ICONINFORMATION);
}

// 将 UIState 中的窗口开关状态与节点图侧栏宽度应用到界面
void Robot_UI_Layer::ApplyUIState(const UIState& st)
{
    m_Windows.OpenRef("about") = st.about_open;
    m_Windows.OpenRef("option") = st.option_open;
    m_ConfigManagers->GetLiveStreamerOpen() = st.live_streamer_open;
    m_RobotStatusOpen = st.robot_status_open;
    // 将旧版通知开关与终端开关合并映射至 terminal 窗口
    m_Windows.OpenRef("terminal") = st.notification_open || st.terminal_open;
    m_Windows.OpenRef("monitor_wall") = st.monitor_wall_open;
    if (m_ConfigManagers) {
        m_ConfigManagers->GetNodeGraph()->SetLeftSideWidth(st.node_left_side_width);
        m_ConfigManagers->GetNodeGraph()->SetRightSideWidth(st.node_right_side_width);
    }
}

// 根据当前工程文件路径将工作区根目录同步至插件管理器
void Robot_UI_Layer::SyncWorkspaceDir()
{
    if (!m_PluginMgr || !m_FileManager)
        return;
    const std::string path = m_FileManager->GetRobotPath();
    if (path.empty())
    {
        m_PluginMgr->SetWorkspaceDir("");
        return;
    }
    const std::filesystem::path entry(path);
    m_PluginMgr->SetWorkspaceDir(FileService::PathToUtf8(entry.parent_path()));
}

const std::string& Robot_UI_Layer::GetRobotPath() const
{
    static const std::string kEmpty;
    return m_FileManager ? m_FileManager->GetRobotPath() : kEmpty;
}
