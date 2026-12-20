// ============================================================================
// File   : Robot-UI/src/app/AppDocument.cpp
// Module : App / Document
// Brief  : 实现主界面层的文档打开、历史导航、撤销重做与增量变更同步
// Details:
//   - 实现 OpenProjectFile、导航与 Undo/Redo，协调文档管理器及插件打开文件
//   - 通过 OnStreamRenamed 与 OnVideoRenamed 联动更新资产及视频编辑器路径
//   - 提供异步项目重载（StartAsyncReload/TickAsyncReload）与增量文档变更应用
// ============================================================================
#include "app/App.h"
#include <chrono>
#include "ui/panels/RuntimePanel.h"
#include "app/ConfigManagers.h"

#include "platform/RecentFileService.h"
#include "plugin/PluginManager.h"
#include "ui/panels/PluginDetailPanel.h"
#include "ui/panels/MonitorWallPanel.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/panels/TerminalPanel.h"
#include "Walnut\Application.h"
#include "core/ClipboardService.h"
#include "platform/FileService.h"
#include "core/NotificationBus.h"
#include "ui/editors/AssetEditor.h"
#include "document/EditorRegistry.h"
#include "ui/editors/LogicEditor.h"
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProjectEditor.h"
#include "ui/editors/VideoEditor.h"
#include "core/SettingsService.h"
#include "platform/SaveService.h"
#include "runtime/comm/DriveRuntime.h"
#include "model/ProjectModel.h"
#include "model/StreamModel.h"
#include "model/VideoGraphModel.h"
#include "ui/panels/SidebarPanel.h"
#include "ui/common/Style.h"
#include <filesystem>
#include <set>

// ----------------------------------------------------------------------------
// 项目文件打开与导航操作
// ----------------------------------------------------------------------------
// 激活并聚焦已有面板或按文档类型创建新编辑器
void Robot_UI_Layer::OpenProjectFile(const std::string& file)
{
    if (file.empty())
        return;
    m_Docs.Activate(file);
    if (m_Docs.Focus(file))
        return;
    const DocumentManager::Type type = m_Docs.Classify(file);
    // 媒体文件交由插件管理器接管，无可用插件时记录告警
    if (type == DocumentManager::Type::Media)
    {
        if (!m_PluginMgr || !m_PluginMgr->OpenFileWithPlugin(file))
            WL_WARN_TAG("APP", "没有插件能打开该文件: {}", file);
        return;
    }
    if (IFilePanel* panel = m_Docs.Create(file))
    {
        if (type == DocumentManager::Type::Video && !panel->IsOpen())
            WL_ERROR_TAG("APP", "视频图加载失败: {}", file);
    }
}bool Robot_UI_Layer::CanGoBack() const { return m_Docs.CanGoBack(); }

bool Robot_UI_Layer::CanGoForward() const { return m_Docs.CanGoForward(); }

// ----------------------------------------------------------------------------
// 撤销重做与历史导航
// ----------------------------------------------------------------------------
bool Robot_UI_Layer::CanUndo() const
{
    IFilePanel* p = m_Docs.Find(m_Docs.Active());
    return p && p->IsOpen() && p->CanUndo();
}

bool Robot_UI_Layer::CanRedo() const
{
    IFilePanel* p = m_Docs.Find(m_Docs.Active());
    return p && p->IsOpen() && p->CanRedo();
}

void Robot_UI_Layer::Undo()
{
    if (IFilePanel* p = m_Docs.Find(m_Docs.Active()))
        if (p->IsOpen()) p->Undo();
}

void Robot_UI_Layer::Redo()
{
    if (IFilePanel* p = m_Docs.Find(m_Docs.Active()))
        if (p->IsOpen()) p->Redo();
}

// 回退至历史文档并打开对应面板，随后结束导航状态
void Robot_UI_Layer::GoBack()
{
    const std::string path = m_Docs.GoBack();
    if (path.empty()) return;
    OpenProjectFile(path);
    m_Docs.EndNavigation();
}

// 前进至历史文档并打开对应面板，随后结束导航状态
void Robot_UI_Layer::GoForward()
{
    const std::string path = m_Docs.GoForward();
    if (path.empty()) return;
    OpenProjectFile(path);
    m_Docs.EndNavigation();
}

// ----------------------------------------------------------------------------
// 编辑器配置与重命名同步
// ----------------------------------------------------------------------------
// 注入 RuntimeManager 并绑定视频图的启动与停止回调
void Robot_UI_Layer::ConfigureVideoEditor(VideoEditorPanel* panel)
{
    if (!panel)
        return;
    panel->SetRuntimeManager(&m_Runtime);
    panel->SetRuntimeCallbacks(
        [this](const VideoGraph& graph, const std::map<std::string, LiveStream>& streams,
            std::vector<std::string>& errors) {
            return StartVideoGraphFrom(graph, streams, errors);
        },
        [this]() { StopVideoGraph(); });
}

// 根据项目根目录解析新旧流路径并通知关联编辑器
void Robot_UI_Layer::OnStreamRenamed(const std::string& oldName, const std::string& newName)
{
    std::string root;
    if (m_FileManager && m_FileManager->HasRobotPath())
        // 通过 u8path 与 PathToUtf8 保障跨平台 UTF-8 路径处理一致
        root = FileService::PathToUtf8(std::filesystem::u8path(m_FileManager->GetRobotPath()).parent_path());
    if (root.empty())
        return;
    const std::string oldAbs = FileService::PathToUtf8(
        std::filesystem::u8path(root) / std::filesystem::u8path(oldName + ".stream"));
    const std::string newAbs = FileService::PathToUtf8(
        std::filesystem::u8path(root) / std::filesystem::u8path(newName + ".stream"));

    for (auto& p : m_AssetFiles)
        if (p && p->GetKind() == AssetEditorPanel::Kind::Stream && p->Path() == oldAbs)
            p->OnStreamRenamed(newAbs, newName);
    for (auto& v : m_VideoEditors)
        if (v)
            v->OnStreamRenamed(oldName, newName);
}

// 根据项目根目录定位视频文件并同步更新已打开面板路径
void Robot_UI_Layer::OnVideoRenamed(const std::string& oldName, const std::string& newName)
{
    std::string root;
    if (m_FileManager && m_FileManager->HasRobotPath())
        root = FileService::PathToUtf8(std::filesystem::u8path(m_FileManager->GetRobotPath()).parent_path());
    if (root.empty())
        return;
    const std::string oldAbs = FileService::PathToUtf8(
        std::filesystem::u8path(root) / std::filesystem::u8path(oldName + ".video"));
    const std::string newAbs = FileService::PathToUtf8(
        std::filesystem::u8path(root) / std::filesystem::u8path(newName + ".video"));
    for (auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->Path() == oldAbs)
            v->OnFileRenamed(newAbs);
}

// ----------------------------------------------------------------------------
// 面板预热与视图全局控制
// ----------------------------------------------------------------------------
// 遍历目录预创建编辑器面板以隐藏状态缓存并刷新启动页进度
void Robot_UI_Layer::PrewarmGraphPanels(const std::string& dir)
{
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec))
    {
        if (ec || !de.is_regular_file())
            continue;
        // 将 filesystem 路径转为 UTF-8 std::string 兼容多字符编码
        const auto u8 = de.path().u8string();
        const std::string path(u8.begin(), u8.end());

        if (m_Docs.Find(path))
            continue;
        if (IFilePanel* panel = m_Docs.Create(path))
        {
            if (!panel->IsOpen())
                continue;
            // 面板加载完成后立即设为关闭态，仅保留预热实例缓存
            panel->SetOpen(false);
        }
        Walnut::Application::SetSplashProgress(0.9f, TR("Preparing Editors"));
        Walnut::Application::PumpSplash();
    }
}

void Robot_UI_Layer::SetAllYamlVisible(bool show)
{
    m_Docs.SetShowYaml(show);
}

// ----------------------------------------------------------------------------
// 项目异步重载与增量更新
// ----------------------------------------------------------------------------
// 启动后台异步任务加载项目模型、图包并编译输入配置
void Robot_UI_Layer::StartAsyncReload(const std::string& path, bool reloadVideo)
{
    if (path.empty())
        return;
    // 已有异步任务在途时合并后续路径与视频重载标记，不并发启动
    if (m_AsyncReload.valid())
    {
        m_AsyncReloadAgain = true;
        m_AsyncReloadPath = path;
        m_AsyncReloadVideo = m_AsyncReloadVideo || reloadVideo;
        return;
    }
    m_AsyncReloadPath = path;
    m_AsyncReloadVideo = reloadVideo;
    WL_INFO_TAG("WORKSPACE", "async reload start {}", path);
    // 强制使用 launch::async 在独立线程执行模型解析与输入编译
    m_AsyncReload = std::async(std::launch::async, [path]() {
        AsyncProjectData data;
        data.model.Load(path);
        for (const auto& g : data.model.Graphs())
        {
            project::GraphBundle b;
            if (data.model.LoadGraph(g.name, b))
                data.bundles[g.name] = std::move(b);
        }
        for (auto& gb : data.bundles)
        {
            for (const auto& ib : gb.second.inputs)
            {
                input::GraphInput gp;
                std::vector<std::string> ferrs;
                gp.Compile(ib.axes, ib.buttons, ferrs, ib.physical, ib.name,
                    ib.inputType == "custom" ? ib.templateName : ib.inputType,
                    ib.inputType == "custom");
                data.inputs[gb.first][ib.name] = std::move(gp);
            }
        }
        return data;
    });
}

// 非阻塞轮询异步重载结果并在主线程完成状态切换与资源重建
void Robot_UI_Layer::TickAsyncReload()
{
    if (!m_AsyncReload.valid())
        return;
    // 零超时轮询 future 状态，避免阻塞主渲染线程
    if (m_AsyncReload.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;

    AsyncProjectData data = m_AsyncReload.get();
    project::Model model = std::move(data.model);
    m_AsyncReload = std::future<AsyncProjectData>();
    const std::string path = m_AsyncReloadPath;
    // 模型名为空视为加载失败，跳过状态应用并按需触发排队的重试
    if (model.Name().empty())
    {
        WL_ERROR_TAG("WORKSPACE", "异步重载失败：{}", path);
        if (m_AsyncReloadAgain)
        {
            m_AsyncReloadAgain = false;
            const bool reloadVid = m_AsyncReloadVideo;
            m_AsyncReloadVideo = false;
            StartAsyncReload(m_AsyncReloadPath, reloadVid);
        }
        return;
    }

    // 记录非预览驱动实例并在切换项目前先停止全部运行中驱动
    const bool wasPreview = m_Runtime.IsPreview();
    std::vector<std::string> running;
    for (const auto& n : drive::RunningNames())
        if (!drive::IsPreviewNamed(n))
            running.push_back(n);
    for (const auto& n : drive::RunningNames())
        drive::StopNamed(n);

    const auto applyStart = std::chrono::steady_clock::now();
    WL_INFO_TAG("WORKSPACE", "async reload apply {}", path);
    m_WorkspaceModel.SetProject(std::move(model), path);
    if (m_RuntimePanel)
    {
        m_RuntimePanel->SetPreloadedBundles(path, std::move(data.bundles));
        m_RuntimePanel->SetPreloadedInputs(path, std::move(data.inputs));
        m_RuntimePanel->LoadProject(path);
    }
    // 若重载前处于预览模式则恢复预览，否则重连此前运行的驱动
    if (wasPreview)
    {
        if (m_RuntimePanel) m_RuntimePanel->StartPreview();
        m_Runtime.StartPreview(this);
    }
    else if (!running.empty() && m_RuntimePanel)
        m_RuntimePanel->ReconnectNames(running);
    for (auto& gf : m_GraphFiles)
        if (gf && gf->IsOpen())
            gf->ReloadInputs();
    if (m_AsyncReloadVideo) { m_AsyncReloadVideo = false; ReloadVideoResources(); }
    WL_INFO_TAG("WORKSPACE", "async reload applied in {} ms", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - applyStart).count());

    // 本轮应用完成后若存在排队请求则立即启动下一轮异步重载
    if (m_AsyncReloadAgain)
    {
        m_AsyncReloadAgain = false;
        const bool reloadVid = m_AsyncReloadVideo;
        m_AsyncReloadVideo = false;
        StartAsyncReload(m_AsyncReloadPath, reloadVid);
    }
}

// 遍历文档变更并尝试增量热重载，无法热更项标记项目为过期
void Robot_UI_Layer::ApplyDocumentChanges(const std::vector<DocumentChange>& changes)
{
    bool stale = false;
    for (const auto& c : changes)
    {
        // 项目主文件变更直接触发含视频在内的全量异步重载
        if (c.kind == DocumentKind::Rbt)
        {
            StartAsyncReload(c.path, true);
            continue;
        }
        if (c.kind == DocumentKind::Video)
        {
            OnVideoDocumentSaved(c.path);
            continue;
        }
        // 流文档更新后若无对应运行态热更则仍会落入 stale 标记
        if (c.kind == DocumentKind::Stream)
            OnStreamDocumentSaved(c.path);
        if (c.kind == DocumentKind::Protocol && m_RuntimePanel && m_RuntimePanel->ReloadProtocol(c.path))
            continue;
        if (c.kind == DocumentKind::Logic && m_RuntimePanel && m_RuntimePanel->ReloadLogic(c.path))
            continue;
        if (c.kind == DocumentKind::Input && m_RuntimePanel && m_RuntimePanel->ReloadInput(c.path))
            continue;
        stale = true;
    }
    if (stale && m_RuntimePanel)
        m_RuntimePanel->MarkProjectStale();
    WL_INFO_TAG("SAVE", "增量应用：{} 个文档变更{}", (int)changes.size(),
        stale ? "（其余待下次连接）" : "");
}

// 移出并清空待处理变更队列后统一执行增量应用
void Robot_UI_Layer::ApplyPendingDocumentChanges()
{
    if (m_PendingDocChanges.empty())
        return;
    // 先转移并清空队列再应用变更，防止回调重入导致状态混乱
    std::vector<DocumentChange> changes = std::move(m_PendingDocChanges);
    m_PendingDocChanges.clear();
    ApplyDocumentChanges(changes);
}

void Robot_UI_Layer::CloseMissingFilePanels()
{
    m_Docs.CloseMissing();
}
