// ==========================================================================
// AppDocument.cpp — 文档胶水：打开路由、前进后退、撤销重做、保存事件应用、改名同步
// ==========================================================================
#include "App.h"
#include <chrono>
#include "..\ui\panel\RuntimePanel.h"
#include "ConfigManagers.h"

#include "..\io\FileManager.h"
#include "..\plugin\PluginManager.h"
#include "..\ui\panel\ExtensionDetailPanel.h"
#include "..\ui\panel\MonitorWallPanel.h"
#include "..\ui\panel\OptionPanel.h"
#include "..\ui\panel\TerminalPanel.h"
#include "Walnut\Application.h"
#include "..\core\Clipboard.h"
#include "..\core\FileService.h"
#include "..\core\NotificationBus.h"
#include "..\editor\AssetEditor.h"
#include "..\editor\FilePanel.h"
#include "..\editor\LogicEditor.h"
#include "..\editor\ProtocolEditor.h"
#include "..\editor\RbtEditor.h"
#include "..\editor\VideoEditor.h"
#include "..\io\Config.h"
#include "..\io\SaveService.h"
#include "..\runtime\Driver.h"
#include "..\model\Project.h"
#include "..\model\Stream.h"
#include "..\graph\VideoGraph.h"
#include "..\ui\Sidebar.h"
#include "..\ui\Style.h"
#include <filesystem>
#include <set>

void Robot_UI_Layer::OpenProjectFile(const std::string& file)
{
    if (file.empty())
        return;
    m_Docs.Activate(file);
    if (m_Docs.Focus(file))
        return;
    const DocumentManager::Type type = m_Docs.Classify(file);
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

void Robot_UI_Layer::GoBack()
{
    const std::string path = m_Docs.GoBack();
    if (path.empty()) return;
    OpenProjectFile(path);
    m_Docs.EndNavigation();
}

void Robot_UI_Layer::GoForward()
{
    const std::string path = m_Docs.GoForward();
    if (path.empty()) return;
    OpenProjectFile(path);
    m_Docs.EndNavigation();
}

// ---- 工程级视频图：不依赖编辑器窗口，MonitorWallPanel 直接取 Active() ----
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

void Robot_UI_Layer::OnStreamRenamed(const std::string& oldName, const std::string& newName)
{
    std::string root;
    if (m_FileManager && m_FileManager->HasRobotPath())
        root = std::filesystem::path(m_FileManager->GetRobotPath()).parent_path().string();
    if (root.empty())
        return;
    const std::string oldAbs = (std::filesystem::u8path(root) /
        std::filesystem::u8path(oldName + ".stream")).string();
    const std::string newAbs = (std::filesystem::u8path(root) /
        std::filesystem::u8path(newName + ".stream")).string();

    for (auto& p : m_AssetFiles)
        if (p && p->GetKind() == AssetEditorPanel::Kind::Stream && p->Path() == oldAbs)
            p->OnStreamRenamed(newAbs, newName);
    for (auto& v : m_VideoEditors)
        if (v)
            v->OnStreamRenamed(oldName, newName);
}

void Robot_UI_Layer::OnVideoRenamed(const std::string& oldName, const std::string& newName)
{
    std::string root;
    if (m_FileManager && m_FileManager->HasRobotPath())
        root = std::filesystem::path(m_FileManager->GetRobotPath()).parent_path().string();
    if (root.empty())
        return;
    const std::string oldAbs = (std::filesystem::u8path(root) /
        std::filesystem::u8path(oldName + ".video")).string();
    const std::string newAbs = (std::filesystem::u8path(root) /
        std::filesystem::u8path(newName + ".video")).string();
    for (auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->Path() == oldAbs)
            v->OnFileRenamed(newAbs);
}

void Robot_UI_Layer::PrewarmGraphPanels(const std::string& dir)
{
    std::error_code ec;
    for (const auto& de : std::filesystem::directory_iterator(std::filesystem::u8path(dir), ec))
    {
        if (ec || !de.is_regular_file())
            continue;
        const auto u8 = de.path().u8string();
        const std::string path(u8.begin(), u8.end());

        if (m_Docs.Find(path))
            continue;
        if (IFilePanel* panel = m_Docs.Create(path))
        {
            if (!panel->IsOpen())
                continue;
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

// 按文档类型应用保存结果：不再所有保存都全量 ReloadWorkspace
void Robot_UI_Layer::StartAsyncReload(const std::string& path, bool reloadVideo)
{
    if (path.empty())
        return;
    if (m_AsyncReload.valid())
    {
        m_AsyncReloadAgain = true;
        m_AsyncReloadPath = path;
        return;
    }
    m_AsyncReloadPath = path;
    WL_INFO_TAG("WORKSPACE", "async reload start {}", path);
    m_AsyncReload = std::async(std::launch::async, [path]() {
        AsyncProjectData data;
        data.model.Load(path);
        for (const auto& g : data.model.Graphs())
        {
            project::GraphBundle b;
            if (data.model.LoadGraph(g.name, b))
                data.bundles[g.name] = std::move(b);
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
        }
        return data;
    });
}

void Robot_UI_Layer::TickAsyncReload()
{
    if (!m_AsyncReload.valid())
        return;
    if (m_AsyncReload.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;

    AsyncProjectData data = m_AsyncReload.get();
    project::Model model = std::move(data.model);
    m_AsyncReload = std::future<AsyncProjectData>();
    const std::string path = m_AsyncReloadPath;
    if (model.Name().empty())
    {
        WL_ERROR_TAG("WORKSPACE", "异步重载失败：{}", path);
        return;
    }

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

    if (m_AsyncReloadAgain)
    {
        m_AsyncReloadAgain = false;
        StartAsyncReload(m_AsyncReloadPath);
    }
}

void Robot_UI_Layer::ApplyDocumentChanges(const std::vector<DocumentChange>& changes)
{
    bool stale = false;
    for (const auto& c : changes)
    {
        if (c.kind == DocumentKind::Rbt)
        {
            StartAsyncReload(c.path, true);
            continue;
        }
        if (c.kind == DocumentKind::Video)
        {
            // .video 变了：旧管线必须停掉（否则监视墙还放旧图的预览），
            // 需要继续运行时按新连线重启。
            OnVideoDocumentSaved(c.path);
            continue;
        }
        if (c.kind == DocumentKind::Stream)
            OnStreamDocumentSaved(c.path);   // 不 continue：下面仍标记工程待重载（监视墙单路流）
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

void Robot_UI_Layer::ApplyPendingDocumentChanges()
{
    if (m_PendingDocChanges.empty())
        return;
    std::vector<DocumentChange> changes = std::move(m_PendingDocChanges);
    m_PendingDocChanges.clear();
    ApplyDocumentChanges(changes);
}

void Robot_UI_Layer::CloseMissingFilePanels()
{
    // 面板在 Create/Register 时已进入 DocumentManager，无需每帧重建索引
    m_Docs.CloseMissing();
}
