// ==========================================================================
// AppProject.cpp — 工程 / 工作区 IO：打开、保存、重载（.rbt / .kernel）与文件菜单动作
// ==========================================================================
#include "App.h"
#include "..\editor\AssetEditor.h"
#include "..\ui\panel\RuntimePanel.h"
#include "ConfigManagers.h"
#include "..\runtime\RobotStateView.h"
#include "..\plugin\PluginManager.h"
#include "..\ui\Sidebar.h"
#include "..\ui\panel\ExtensionDetailPanel.h"
#include "..\ui\panel\MonitorWallPanel.h"
#include "..\ui\panel\OptionPanel.h"
#include "..\ui\panel\TerminalPanel.h"
#include "Walnut\Application.h"
#include "..\core\Clipboard.h"
#include "..\core\FileService.h"
#include "..\core\NotificationBus.h"
#include "..\editor\FilePanel.h"
#include "..\editor\LogicEditor.h"
#include "..\editor\ProtocolEditor.h"
#include "..\editor\RbtEditor.h"
#include "..\editor\VideoEditor.h"
#include "..\io\Config.h"
#include "..\io\FileDialog.h"
#include "..\io\FileManager.h"
#include "..\io\SaveService.h"
#include "..\io\WorkspaceThumbs.h"
#include "..\model\Project.h"
#include "..\model\Protocol.h"
#include "..\model\Stream.h"
#include "..\graph\VideoGraph.h"
#include "..\runtime\Driver.h"
#include "..\ui\Style.h"
#include <yaml-cpp/yaml.h>
#include <cstdio>
#include <filesystem>

void Robot_UI_Layer::OpenProtocolEditor(const std::string& path)
{
    std::error_code ec;
    std::string full = path;
    if (!std::filesystem::exists(std::filesystem::u8path(full), ec))
    {
        const std::string alt = "../../../" + path;
        if (std::filesystem::exists(std::filesystem::u8path(alt), ec))
            full = alt;
    }
    if (m_Docs.Focus(full))
        return;
    m_Docs.Activate(full);
    m_Docs.Create(full);
}

// 工程里优先打开：*.generated.rproto > *.flat.rproto > 任意 *.rproto
void Robot_UI_Layer::OpenProjectProtocol(const std::string& projectPath)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path base = fs::u8path(projectPath);
    if (!fs::exists(base, ec))
    {
        const fs::path alt = fs::u8path("../../../" + projectPath);
        if (fs::exists(alt, ec))
            base = alt;
    }
    if (fs::is_regular_file(base, ec))
        base = base.parent_path();
    const fs::path dir = base / "protocols";
    if (!fs::exists(dir, ec))
    {
        WL_INFO_TAG("PROTO", "no protocols dir under {}", base.string());
        return;
    }
    std::vector<std::string> generated, flat, others;
    for (const auto& e : fs::directory_iterator(dir, ec))
    {
        if (!e.is_regular_file() || e.path().extension() != ".rproto")
            continue;
        const std::string name = e.path().filename().string();
        if (name.find(".generated.") != std::string::npos) generated.push_back(e.path().string());
        else if (name.find(".flat.") != std::string::npos)  flat.push_back(e.path().string());
        else                                                others.push_back(e.path().string());
    }
    const std::string pick = !generated.empty() ? generated.front()
        : !flat.empty() ? flat.front()
        : !others.empty() ? others.front()
        : std::string();
    if (pick.empty())
    {
        WL_INFO_TAG("PROTO", "no .rproto found under {}", dir.string());
        return;
    }
    WL_INFO_TAG("PROTO", "opening project protocol: {}", pick);
    OpenProtocolEditor(pick);
}

void Robot_UI_Layer::CloseWorkspace()
{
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
    for (IFilePanel* p : m_Docs.Panels())
        if (p && p->IsOpen())
            p->Close();
    m_WorkspaceModel.Clear();
    m_NewProjectPath.clear();
    m_PendingDocChanges.clear();
    // 工程级视频状态跟着一起清：关闭后再点运行不能又拉起上一个工程的 .video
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

void Robot_UI_Layer::LoadRobotFile(const std::string& path)
{
    Walnut::Application::SetSplashProgress(0.35f, TR("Loading Workspace"));
    Walnut::Application::PumpSplash();
    // ---- 新工程结构（.rbt 根键是 project: 且含 graphs/streams） ----
    // 这类工程不经过旧管理器（robot/protocols/…），只把路径交给侧栏按包含关系渲染。
    // 保存时只重写清单（Model::Save），不会把新格式覆盖成旧清单。
    StopVideoGraph();
    if (m_RuntimePanel)
        m_RuntimePanel->StopPreview();
    m_Runtime.Stop();
    m_PendingDocChanges.clear();
    m_VideoStreams.clear();
    m_VideoGraph = VideoGraph{};
    // 路径也一起清：旧的 .video 不属于新工程，StartVideoGraph 不能再按它重读
    m_VideoGraphPath.clear();
    {
        const std::string entry = ConfigSerializer::ResolveProjectEntry(path);
        std::error_code ec;
        if (!entry.empty() && std::filesystem::is_regular_file(entry, ec))
        {
            if (m_WorkspaceModel.Load(entry))
            {
                const project::Model& probe = m_WorkspaceModel.Project();
                m_NewProjectPath = entry;
                m_Workspace.SetRoot(entry);
                // 记住工作区（保存走新格式分支，不会再写回 format 3）
                m_FileManager->SetRobotPath(entry);
                m_FileManager->MarkRobotClean();
                m_FileManager->AddRecentFile(entry);
                if (m_Sidebar) m_Sidebar->SetWorkspaceRoot(entry);
                if (m_RuntimePanel) m_RuntimePanel->LoadProject(entry);
                // .stream 灌进 LiveStreamManager：新结构里的图传配置真正生效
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
                        if (!LoadStreamFile(sp.string(), ls))
                            continue;
                        std::snprintf(ls.name, sizeof(ls.name), "%s", se.name.c_str());
                        WL_INFO_TAG("APP", "图传 {} <- {} ({})", se.name, sp.filename().string(),
                            ls.GetUrl());
                        m_VideoStreams[se.name] = ls;
                        streams.push_back(ls);
                    }
                    if (!streams.empty())
                        if (auto* lsm = m_ConfigManagers->GetLiveStreamManager())
                            lsm->LoadItems(streams);
                }
                // R6：视频图加载 + 工程级运行（StartVideoGraph 不依赖编辑器窗口）
                m_VideoGraphPath.clear();
                if (!probe.VideoFile().empty())
                {
                    const auto vp = std::filesystem::u8path(probe.Dir()) /
                        std::filesystem::u8path(probe.VideoFile());
                    // 路径先记下：即使这次校验没过，编辑器里改好后 StartVideoGraph 也能按路径重取，
                    // 不必重开工程。
                    m_VideoGraphPath = vp.string();
                    std::vector<std::string> verr;
                    if (m_VideoGraph.LoadFile(vp.string(), &verr))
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
                if (std::getenv("ROBOTUI_VIDEO_AUTORUN") && !m_VideoGraph.Empty())
                    StartVideoGraph();
                // 启动阶段：扫描工作区并生成图片/视频首帧缩略图（splash 仍显示）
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
    // 只支持新格式（format 4）工程；旧格式（robot/components + graphs + protocols）不再解析
    WL_WARN_TAG("APP", "不是新格式工程，已不再支持旧格式：{}", path);
    m_FileManager->RemoveRecentFile(path);
}

void Robot_UI_Layer::ReloadRuntimeConfig()
{
    if (m_NewProjectPath.empty() || !m_RuntimePanel)
        return;
    const bool wasPreview = m_Runtime.IsPreview();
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

void Robot_UI_Layer::ReloadVideoResources()
{
    if (m_NewProjectPath.empty())
        return;
    project::Model probe;
    const project::Model* src = &probe;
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
        if (!LoadStreamFile(sp.string(), ls))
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
        // 与 LoadRobotFile 一致：路径先记下，校验没过也能在编辑器修好后按路径重取
        m_VideoGraphPath = vp.string();
        std::vector<std::string> errors;
        if (!m_VideoGraph.LoadFile(vp.string(), &errors))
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

// 配置变更后的统一重载：停掉在跑的链路 → 重新解析工程（含输入重编译）→ 按名字重连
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
    // 图窗口的左栏 Input Keys 依赖 .input 的"类型/字段定义"，
    // 工作区一变就要重建，否则改类型后仍是旧列表（例如没有 A 键）
    for (auto& gf : m_GraphFiles)
        if (gf && gf->IsOpen())
            gf->ReloadInputs();
    WL_INFO_TAG("WORKSPACE", "reload scope=all links={}", (int)running.size());
}

bool Robot_UI_Layer::SaveRobotFile(const std::string& path)
{
    const std::string target = path.empty() ? m_NewProjectPath : path;
    if (m_NewProjectPath.empty())
    {
        // 新建工作区还没有入口文件：生成一个空的 format 5 工作区
        if (target.empty())
        {
            WL_WARN_TAG("APP", "没有工作区路径，无法保存");
            return false;
        }
        project::Model pm;
        pm.SetName(std::filesystem::u8path(target).stem().string());
        const std::string text = pm.SerializeManifest(target);
        const uint64_t gen = SaveService::Get().Submit(DocumentKind::Rbt, target, text);
        if (text.empty() || gen == 0)
        {
            WL_ERROR_TAG("APP", "新建工作区失败：{}", target);
            return false;
        }
        // 新建后马上要 Load，必须等文件落盘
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
    SaveService::Get().Flush();   // SaveAs/FileSave 需要立即返回成功状态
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

void Robot_UI_Layer::LoadKernelFile(const std::string& path)
{
    UIState uiState;
    std::string error;
    if (!ConfigSerializer::LoadKernel(path, uiState, &error))
    {
        // 首次运行没有 .kernel 是正常的
        WL_TRACE_TAG("APP", "Kernel not loaded ({}): {}", path, error);
        return;
    }
    m_UiState.sidebar_bag = uiState.sidebar_bag;
    m_UiState.toolbox_layout = uiState.toolbox_layout;
    m_UiState.open_files = uiState.open_files;
    m_UiState.active_file = uiState.active_file;
    // 恢复 FileManager 状态 — 将相对路径还原为绝对路径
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
    // 恢复软件 UI 快捷键绑定
    if (!uiState.software_shortcuts_yaml.empty())
        m_ShortcutManager.LoadSoftwareBindingsFromYaml(uiState.software_shortcuts_yaml);
    // 恢复截图设置
    // 恢复连接设置
    // 恢复插件启停状态（以停用列表为准；空列表 = 全部启用）
    if (m_PluginMgr)
        m_PluginMgr->SetDisabledPlugins(uiState.disabled_plugins);
    WL_INFO_TAG("APP", "Kernel loaded: {}", path);
}

void Robot_UI_Layer::SaveKernelFile(const std::string& path)
{
    UIState uiState;
    uiState.sidebar_bag = m_UiState.sidebar_bag;
    uiState.toolbox_layout = m_UiState.toolbox_layout;
    uiState.about_open = m_AboutOpen;
    uiState.option_open = m_OptionOpen;
    uiState.live_streamer_open = m_ConfigManagers->GetLiveStreamerOpen();
    uiState.robot_status_open = m_RobotStatusOpen;
    uiState.notification_open = m_TerminalOpen;
    uiState.terminal_open = m_TerminalOpen;
    uiState.monitor_wall_open = m_MonitorWallOpen;
    if (m_ConfigManagers)
    if (m_ConfigManagers)
    if (m_ConfigManagers) {
        uiState.node_left_side_width = m_ConfigManagers->GetNodeGraph()->GetLeftSideWidth();
        uiState.node_right_side_width = m_ConfigManagers->GetNodeGraph()->GetRightSideWidth();
    }
    // FileManager 状态 — 保存为相对路径（相对于 exe 目录），保证跨电脑可移植
    uiState.robot_path = FileManager::ToRelativePath(m_FileManager->GetRobotPath());
    uiState.robot_dirty = m_FileManager->IsRobotDirty();
    uiState.recent_files.clear();
    for (const auto& f : m_FileManager->GetRecentFiles())
        uiState.recent_files.push_back(FileManager::ToRelativePath(f));
    // 当前打开的文件窗口（重启后恢复；相对 exe 目录，跨机器可用）
    // 软件 UI 快捷键绑定
    uiState.software_shortcuts_yaml = m_ShortcutManager.GetSoftwareBindingsYaml();
    // 截图设置
    // 连接设置
    // 已启用插件列表（旧字段，保留以兼容旧 .kernel）
    if (m_PluginMgr)
        uiState.enabled_plugins = m_PluginMgr->GetEnabledPluginNames();
    // 停用的插件列表（实际用于恢复）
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

void Robot_UI_Layer::FileNew()
{
    WL_INFO_TAG("APP", "FileNew: begin");
    // ---- Stop gamepad thread to prevent race condition with manager data reset ----
    bool wasRunning = m_InputThread.joinable();
    m_Running = false;
    if (m_InputThread.joinable())
        m_InputThread.join();
    WL_INFO_TAG("APP", "FileNew: gamepad stopped");
    // 先停掉新协议链路，否则 New 之后旧链路仍可能持有旧工程数据
    for (const std::string& name : drive::RunningNames())
        drive::StopNamed(name);
    WL_INFO_TAG("APP", "FileNew: drive links stopped");
    // 断开所有连接
    if (m_RobotState) m_RobotState->UnlinkAll();
    WL_INFO_TAG("APP", "FileNew: legacy links unlinked");
    // 清空工程级视频状态，避免 New 之后又被旧工程 ReloadWorkspace 拉回来
    m_NewProjectPath.clear();
    StopVideoGraph();
    m_VideoGraphPath.clear();
    m_VideoGraph = VideoGraph{};
    m_VideoStreams.clear();
    // 清空路径（标记为新文件）
    m_FileManager->SetRobotPath("");
    m_FileManager->MarkRobotClean();
    m_FileManager->ClearRecentFiles();
    if (m_Sidebar)
        m_Sidebar->SetWorkspaceRoot("");
    SyncWorkspaceDir();
    // 重置 LogicGraph
    m_ConfigManagers->GetLogicGraphEditor().ResetToDefault();
    // 重置 LiveStream
    m_ConfigManagers->GetLiveStreamManager()->ResetToDefault();
    WL_INFO_TAG("APP", "FileNew: live streams reset");
    // ---- Restart gamepad thread after all data is reset (only if it was running) ----
    if (wasRunning) {
        m_Running = true;
        try {
            m_InputThread = std::thread(&Robot_UI_Layer::InputRoutine, this);
        }
        catch (...) {}
    }
    WL_INFO_TAG("APP", "New file created");
}

void Robot_UI_Layer::FileOpen()
{
    const std::string folder = filedialog::PickFolder(
        "Open Robot UI workspace", FileManager::GetExeDir() + "..\\..\\..\\asset\\file");
    if (folder.empty())
        return;
    m_Workspace.Open(folder);
}

void Robot_UI_Layer::FileSave()
{
    // 有聚焦的文件面板就保存它（Ctrl+S 与"你正在看的文件"一致）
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

void Robot_UI_Layer::FileSaveAs()
{
    namespace fs = std::filesystem;
    // 工作区 = 文件夹；入口 .rbt 按文件夹名生成
    const std::string folder = filedialog::PickFolder(
        "Choose a folder for this workspace",
        FileManager::GetExeDir() + "..\\..\\..\\asset\\file");
    if (folder.empty())
        return;
    const fs::path dir(folder);
    const std::string name = dir.filename().string();
    if (name.empty())
    {
        MessageBoxA(GetActiveWindow(), "Cannot save to a drive root. Pick a folder.",
            "Save Failed", MB_OK | MB_ICONWARNING);
        return;
    }
    const fs::path entry = dir / (name + ".rbt");
    std::error_code ec;
    if (fs::exists(entry, ec))
    {
        const int answer = MessageBoxA(GetActiveWindow(),
            ("This folder already contains " + entry.filename().string() +
                ".\n\nOverwrite the entry file and its section files?").c_str(),
            "Workspace Exists", MB_YESNO | MB_ICONQUESTION);
        if (answer != IDYES)
            return;
    }
    if (!SaveRobotFile(entry.string()))
    {
        MessageBoxA(GetActiveWindow(), "Failed to write the workspace.",
            "Save Failed", MB_OK | MB_ICONERROR);
        return;
    }
    MessageBoxA(GetActiveWindow(),
        ("Workspace saved to:\n" + dir.string()).c_str(),
        "Save Success", MB_OK | MB_ICONINFORMATION);
}

// ---- 截图功能 ----
void Robot_UI_Layer::ApplyUIState(const UIState& st)
{
    m_AboutOpen = st.about_open;
    m_OptionOpen = st.option_open;
    m_ConfigManagers->GetLiveStreamerOpen() = st.live_streamer_open;
    m_RobotStatusOpen = st.robot_status_open;
    m_TerminalOpen = st.notification_open || st.terminal_open;
    m_MonitorWallOpen = st.monitor_wall_open;
    if (m_ConfigManagers) {
        m_ConfigManagers->GetNodeGraph()->SetLeftSideWidth(st.node_left_side_width);
        m_ConfigManagers->GetNodeGraph()->SetRightSideWidth(st.node_right_side_width);
    }
}

// 把当前工作区文件夹告诉插件系统（插件据此保存自己的数据）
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
    m_PluginMgr->SetWorkspaceDir(entry.parent_path().string());
}

const std::string& Robot_UI_Layer::GetRobotPath() const
{
    static const std::string kEmpty;
    return m_FileManager ? m_FileManager->GetRobotPath() : kEmpty;
}
