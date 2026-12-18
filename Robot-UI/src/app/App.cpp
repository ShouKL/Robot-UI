// ==========================================================================
// App.cpp — 应用生命周期、主帧循环、窗口外壳（菜单/标题栏/停靠布局）与程序入口
// ==========================================================================
#include "App.h"
#include "..\editor\AssetEditor.h"
#include <implot.h>
#include "ConfigManagers.h"
#include "..\runtime\RobotStateView.h"
#include "..\io\FileManager.h"
#include "..\plugin\PluginManager.h"
#include "..\runtime\ProtocolRuntime.h"
#include "..\ui\panel\ExtensionDetailPanel.h"
#include "..\ui\panel\MonitorWallPanel.h"
#include "..\ui\panel\OptionPanel.h"
#include "..\ui\panel\TerminalPanel.h"
#include "Walnut\Application.h"
#include <cstdlib>
#include "EnvironmentCheck.h"
#include "..\core\Clipboard.h"
#include "..\core\NotificationBus.h"
#include "..\editor\FilePanel.h"
#include "..\editor\LogicEditor.h"
#include "..\editor\ProtocolEditor.h"
#include "..\editor\RbtEditor.h"
#include "..\editor\VideoEditor.h"
#include "..\io\Config.h"
#include "..\io\SaveService.h"
#include "..\io\WorkspaceThumbs.h"
#include "..\model\Project.h"
#include "..\model\Protocol.h"
#include "..\model\Stream.h"
#include "..\graph\VideoGraph.h"
#include "..\runtime\DeviceRegistry.h"
#include "..\runtime\Driver.h"
#include "..\runtime\InputRuntime.h"
#include "..\runtime\TelemetryStore.h"
#include "..\runtime\VideoRuntime.h"
#include "..\ui\Icons.h"
#include "..\ui\Sidebar.h"
#include "..\ui\Style.h"
#include "..\ui\panel\RuntimePanel.h"
#include "Walnut/EntryPoint.h"
#include "Walnut/Image.h"
#include <GLFW/glfw3.h>
#include "..\core\ManagerBase.h"
#include "..\core\Version.h"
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

// 命令行传入的工程入口（双击 .rbt 时由 shell 以 argv[1] 传入）
static std::string g_StartupProjectPath;

// 打开的文件窗口列表：收集（保存到 .kernel）/ 恢复（启动时）。
// 把当前 ImGui 主题传给原生 splash，让启动页和应用配色一致
static void ApplySplashThemeFromStyle()
{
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
    // 深色主题下也给一点可读的明度，避免整个启动页纯黑
    auto floor4 = [](ImVec4 c, float lo) {
        c.x = c.x < lo ? lo : c.x;
        c.y = c.y < lo ? lo : c.y;
        c.z = c.z < lo ? lo : c.z;
        return c;
    };
    if (!light)
    {
        top = floor4(top, 0.17f);
        bottom = floor4(bottom, 0.08f);
    }
    Walnut::Application::SetSplashTheme(
        pack(top), pack(bottom), pack(UI::Color::AccentV4()),
        pack(UI::Color::V4(ImGuiCol_Text)), pack(UI::Color::TextMutedV4()));
}

Robot_UI_Layer::Robot_UI_Layer()
    : m_AboutOpen(false), m_OptionOpen(false),
    m_TerminalOpen(false)
{
    WL_INFO_TAG("APP", "Robot UI initializing...");
    // GLFW 默认把错误打到 stderr。手柄后端不可用时会每帧刷
    // "Glfw Error 65544: Win32: Failed to create interface"：
    // 这条只记一次（InputMapper 也会告警），其余仍按错误记录。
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
    if (std::getenv("ROBOTUI_MONITOR_WALL"))
        m_MonitorWallOpen = true;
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
    // 标题栏工具栏图标（Codicons，见 ui/Icons.h）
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
    // 让插件能统计宿主内置面板的打开数
    m_PluginMgr->SetPanelOpenCounter([this]() -> int
        {
            int n = 0;
            if (m_OptionOpen)        ++n;
            if (m_MonitorWallOpen)   ++n;
            if (m_TerminalOpen)      ++n;
            if (m_AboutOpen)         ++n;
            if (m_ExtensionDetailOpen) ++n;
            return n;
        });
    m_Sidebar->AddManagedWindow("Options", &m_OptionOpen);
    m_Sidebar->AddManagedWindow("Monitor Wall", &m_MonitorWallOpen);
    m_Sidebar->AddManagedWindow("Terminal", &m_TerminalOpen);
    m_Sidebar->SetOpenDetail([this](const std::string& name) {
        m_ExtensionDetailOpen = true;
        if (m_ExtensionDetail)
            m_ExtensionDetail->Open(name);
        });
    m_Sidebar->SetOnWorkspaceChanged([this]() { m_Workspace.Reload(WorkspaceService::Scope::All); });
    m_Sidebar->SetRobotStatusDrawer([this]() {
        if (m_RuntimePanel)
            m_RuntimePanel->DrawContent();
        });
    // 左侧固定栏占位：DockSpace 整体右移，栏本身不可移动/缩放
    Walnut::Application::SetDockspaceLeftInset(Sidebar::TotalWidth);
    auto* rsp = m_ConfigManagers.get();
    m_RuntimePanel->SetLiveStreamManager(rsp->GetLiveStreamManager());
    m_MonitorWall->SetLiveStreamManager(rsp->GetLiveStreamManager());
    // ---- 插件系统初始化 ----
    {
        m_PluginMgr->SetLogicGraphEditor(&rsp->GetLogicGraphEditor());
        m_PluginMgr->SetLiveStreamManager(rsp->GetLiveStreamManager());
        m_PluginMgr->SetRobotState(m_RobotState.get());
    }
    ImPlot::CreateContext();
    WL_INFO_TAG("APP", "ImPlot context created");
    // ---- 原生插件加载（.ruiplug）----
    // 必须放在 ImGui/ImPlot 上下文就绪之后：插件在 initializePlugin() 里会注册
    // ImGui 窗口，构造早期加载会拿到空上下文。
    // 风格主权：插件启用时由 UI Theme 接管；插件被停用时退回宿主默认风格
    // 风格主权：有插件声明 OWNS_STYLE 且启用时，宿主不回退默认风格
    // （否则启动/启停瞬间会闪一下默认样式，等插件自愈 tick 才回来）
    m_PluginMgr->SetPluginsChangedCallback([this]() {
        if (!m_PluginMgr->AnyStyleOwnerEnabled())
        {
            WL_INFO_TAG("PLUGIN", "style ownership: no plugin owns style -> host default");
            UI::ApplyDefaultStyle();
        }
        });
    UI::ApplyDefaultStyle();      // 宿主唯一的默认风格（扫描前先铺底）
    ApplySplashThemeFromStyle();
    Walnut::Application::SetSplashProgress(0.08f, TR("Initializing UI"));
    // 预热 node editor 上下文：第一次开 .logic 的大头在这里
    Walnut::Application::SetSplashProgress(0.12f, TR("Initializing Renderer"));
    Walnut::Application::PumpSplash();
    {
        LogicEditorPanel warm;
    }
    Walnut::Application::PumpSplash();
    Walnut::Application::SetSplashProgress(0.22f, TR("Loading Plugins"));
    m_PluginMgr->ScanPlugins();
    ApplySplashThemeFromStyle();
    WL_INFO_TAG("APP", "Plugin system initialized");
    Walnut::Application::SetSplashProgress(0.32f, TR("Loading Config"));
    timeBeginPeriod(1);  // Windows   → 1ms
    // ---- 快捷键系统初始化（在加载文件之前设置默认值） ----
    m_ShortcutManager.SetFileManager(m_FileManager.get());
    m_ShortcutManager.SetFileCallbacks(
        [this]() { FileNew(); },
        [this]() { FileOpen(); },
        [this]() { FileSave(); },
        [this]() { FileSaveAs(); });
    m_ShortcutManager.SetUndoRedoCallbacks(
        [this]() { Undo(); },
        [this]() { Redo(); });
    m_ShortcutManager.InitPanelRefs(
        &m_OptionOpen,
        &m_RobotStatusOpen,
        &m_TerminalOpen,
        &m_MonitorWallOpen,
        &m_AboutOpen);
    m_OptionPanel->SetShortcutManager(&m_ShortcutManager);
    m_OptionPanel->SetAutosavePtr(&m_UiState.autosave);
    LoadKernelFile(m_FileManager->DeriveKernelPath());
    // 工作区入口：kernel 里记住的路径，没有就用默认工程
    std::string robotPath;
    if (m_FileManager->HasRobotPath() && std::filesystem::exists(m_FileManager->GetRobotPath()))
        robotPath = m_FileManager->GetRobotPath();
    else
        robotPath = FileManager::GetExeDir() + "..\\..\\..\\asset\\file\\default.rbt";
    // kernel 里恢复的 enabled 状态（LoadRobotFile 会覆盖 comm 配置，先存一份）
    // 只有工作区才加载；没有就从默认配置开始（首次运行 / 旧格式残留）
    // 两种都算工作区：旧格式（robot_ui_project）与新格式（project: + graphs/streams）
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
    // 启动环境诊断：warning/info 只写日志，blocking 才提示
    {
        std::string envRoot;
        if (!m_NewProjectPath.empty())
            envRoot = std::filesystem::path(m_NewProjectPath).parent_path().string();
        else if (m_FileManager->HasRobotPath())
            envRoot = std::filesystem::path(m_FileManager->GetRobotPath()).parent_path().string();
        const std::string kernel = m_FileManager->DeriveKernelPath();
        Walnut::Application::SetSplashProgress(0.42f, TR("Checking Environment"));
        Walnut::Application::PumpSplash();
        const envcheck::Report env = envcheck::Run(envRoot, kernel);
        if (env.HasBlocking())
        {
            MessageBoxA(nullptr,
                TR("Environment check found blocking issues. See logs/APP.log.\n\nCheck Vulkan / GStreamer / project files and restart."),
                "Robot UI — Environment Check", MB_OK | MB_ICONERROR);
        }
    }
    // 启动后强制断开所有连接（兜底保护）
    if (m_RobotState) m_RobotState->UnlinkAll();
    // 命令行指定了工程入口 → 覆盖默认配置
    if (!g_StartupProjectPath.empty())
    {
        WL_INFO_TAG("APP", "Opening workspace from command line: {}", g_StartupProjectPath);
        m_Workspace.Open(g_StartupProjectPath);
        g_StartupProjectPath.clear();

    }
    // ---- 恢复上次打开的文件窗口（.kernel 里记着；只恢复属于当前工作区的文件） ----
    if (!m_FileManager->GetRobotPath().empty())
    {
        const std::string root = std::filesystem::path(m_FileManager->GetRobotPath()).parent_path().string();
        // 只恢复属于当前工作区的文件
        for (const auto& f : m_UiState.open_files)
        {
            if (!root.empty() && f.rfind(root, 0) == 0 && std::filesystem::exists(f))
                OpenProjectFile(f);
        }
    }
    // 调试/自动化：启动即打开一个文件（.video / .logic / .protocol / .rbt …）
    if (const char* openFile = std::getenv("ROBOTUI_OPEN_FILE"); openFile && *openFile)
    {
        WL_INFO_TAG("APP", "Opening file from ROBOTUI_OPEN_FILE: {}", openFile);
        OpenProjectFile(openFile);
    }
    // 预热 LogicGraph 首帧
    m_NeedNodeGraphWarmup = false;
    {
        auto& ngMgr = rsp->GetLogicGraphEditor();
        if (ngMgr.GetItemCount() > 0 && ngMgr.GetSelectedGraph())
            m_NeedNodeGraphWarmup = true;
    }
    // ---- 协议（字段级）：不再启动即弹窗（会盖住资源管理器）；从菜单/文件树打开 ----
    // Start gamepad thread AFTER config is loaded (graph evaluator needs data)
    m_Running = true;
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
    WL_INFO_TAG("APP", "Robot UI initialized successfully");
}

Robot_UI_Layer::~Robot_UI_Layer()
{
    WL_INFO_TAG("APP", "Robot UI shutting down...");
    StopVideoGraph();
    // ---- 先断开所有硬件连接，并停掉所有后台服务 ----
    m_Services.Shutdown();
    // ---- 自动保存 .kernel ----
    if (m_FileManager)
        SaveKernelFile(m_FileManager->DeriveKernelPath());
    m_Running = false;
    if (m_InputThread.joinable())
    {
        m_InputThread.join();
        WL_INFO_TAG("APP", "Input thread joined");
    }
    // 停掉设备采样线程（必须在 GLFW 销毁前）
    WL_INFO_TAG("APP", "device threads stopped");
    // 先释放缩略图纹理/隐藏面板，再让 Vulkan/ImGui 退出；否则设备销毁后
    // Walnut::Image 析构会报 VUID-vkDestroyDevice 子对象未销毁，甚至 vector 越界。
    WorkspaceThumbs::Get().Clear();
    m_ProtoEditors.clear();
    m_RbtPanels.clear();
    m_AssetFiles.clear();
    m_GraphFiles.clear();
    // 视频图运行时：先停管线再让编辑器析构（纹理/Walnut::Image 要在渲染层还活着时释放）
    m_VideoEditors.clear();
    WL_INFO_TAG("APP", "editors closed");
    // 关窗阶段：先停插件（可能有后台线程），再让面板析构
    protocol_runtime::Manager::Get().StopAll();
    if (m_PluginMgr) { m_PluginMgr.reset(); WL_INFO_TAG("APP", "plugins unloaded"); }
    // 注意：不要在这里 ImPlot::DestroyContext()。此时 ImGui 上下文可能已被
    // Walnut 关闭，ImPlot 断言会直接 abort。进程退出时一并回收即可。
}

// ---- 文件操作（菜单入口） ----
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
    if (m_Sidebar) m_Sidebar->ReleaseIcons();
    if (m_OptionPanel) m_OptionPanel->ReleaseIcons();
    if (m_PluginMgr) m_PluginMgr->ReleaseTextures();
    WorkspaceThumbs::Get().Clear();
    // 编辑器都在设备销毁前显式析构；否则它们持有的纹理/ImGui 状态会拖到后面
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

// ---- 快捷键处理（委托给 ShortcutManager） ----
// 快捷键系统已提取到 ShortcutManager.h / .cpp
// m_ShortcutManager 在构造函数中注入依赖
// 宿主面板默认停靠到主工作区：避免浮动窗口压住左侧栏。
// ImGuiCond_Once = 每次启动第一次打开时生效；用户之后仍可自由拖出。
static void DockHostPanelOnce()
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    // GetID() 在「没有当前窗口」时会隐式创建 Debug##Default，
    // 那样窗口栈就多一层，帧末断言。所以必须先确认有当前窗口。
    if (!ctx || !ctx->CurrentWindow)
        return;
    ImGui::SetNextWindowDockID(ImGui::GetID("MyDockspace"), ImGuiCond_FirstUseEver);
}

// ---------------- 收纳盒布局的保存 / 恢复 ----------------
// 编码：S <0=水平|1=垂直> <ratio> 表示分屏；L 表示叶子，随后是窗口标题
static void SaveNode(ImGuiDockNode* node, std::vector<std::string>& out)
{
    if (!node) return;
    if (node->IsSplitNode())
    {
        char buf[64];
        const int axis = (node->SplitAxis == ImGuiAxis_Y) ? 1 : 0;
        float ratio = 0.5f;
        if (node->ChildNodes[0] && node->Size.x + node->Size.y > 0.0f)
        {
            const float total = (axis == 0) ? node->Size.x : node->Size.y;
            const float first = (axis == 0) ? node->ChildNodes[0]->Size.x : node->ChildNodes[0]->Size.y;
            if (total > 1.0f) ratio = first / total;
        }
        std::snprintf(buf, sizeof(buf), "S %d %.3f", axis, ratio);
        out.push_back(buf);
        SaveNode(node->ChildNodes[0], out);
        SaveNode(node->ChildNodes[1], out);
        return;
    }
    out.push_back("L");
    for (int i = 0; i < node->Windows.Size; ++i)
        if (node->Windows[i] && node->Windows[i]->Name)
            out.push_back(node->Windows[i]->Name);
}

// 返回下一个待解析的下标
static std::vector<std::pair<std::string, ImGuiID>> g_RestoreMap;

static std::vector<std::pair<std::string, ImGuiID>> g_PendingDock;

// 用节点 ID 递归重建（不能用 GetNode 查，Finish 之前查不到）
static int RestoreNode(ImGuiID nodeId, const std::vector<std::string>& in, int idx)
{
    if (idx >= (int)in.size())
        return idx;
    const std::string& line = in[idx];
    if (line[0] == 'S')
    {
        int axis = 0;
        float ratio = 0.5f;
        if (std::sscanf(line.c_str(), "S %d %f", &axis, &ratio) != 2)
        {
            axis = 0;
            ratio = 0.5f;
        }
        if (ratio < 0.1f) ratio = 0.1f;
        if (ratio > 0.9f) ratio = 0.9f;
        ImGuiID first = 0, second = 0;
        const ImGuiDir dir = (axis == 1) ? ImGuiDir_Up : ImGuiDir_Left;
        ImGui::DockBuilderSplitNode(nodeId, dir, ratio, &first, &second);
        idx = RestoreNode(first, in, idx + 1);
        idx = RestoreNode(second, in, idx);
        return idx;
    }
    // 叶子：记录窗口 → 该叶子节点 ID
    ++idx;
    while (idx < (int)in.size() && in[idx][0] != 'S' && in[idx][0] != 'L')
    {
        g_RestoreMap.emplace_back(in[idx], nodeId);
        ++idx;
    }
    return idx;
}

void Robot_UI_Layer::OpenLogFolder()
{
    char exePath[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::string dir(exePath);
    const auto slash = dir.find_last_of('\\');
    if (slash != std::string::npos) dir = dir.substr(0, slash);
    dir += "\\logs";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    // 先尝试打开目录；本机 shell 关联被拦截，失败时退而复制路径
    std::string cmd = "cmd /c start \"\" \"" + dir + "\"";
    const int rc = std::system(cmd.c_str());
    if (rc == 0)
    {
        WL_INFO_TAG("APP", "open log folder: {}", dir);
        return;
    }
    ImGui::SetClipboardText(dir.c_str());
    WL_WARN_TAG("APP", "打开目录被系统拒绝（rc={}），已复制路径到剪贴板: {}", rc, dir);
}

// 宿主面板的 Begin/End 平衡检查（Debug 定位用）
static int g_HostStackBefore = 0;

static const char* g_HostPanelName = nullptr;

static void HostStackCheck(const char* name, bool begin)
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx) return;
    if (begin)
    {
        g_HostPanelName = name;
        g_HostStackBefore = ctx->CurrentWindowStack.Size;
    }
    else if (g_HostPanelName == name)
    {
        const int after = ctx->CurrentWindowStack.Size;
        if (after != g_HostStackBefore)
            WL_ERROR_TAG("APP", "WindowStackBalance host: '{}' {} -> {}", name, g_HostStackBefore, after);
        g_HostPanelName = nullptr;
    }
}

// 部件改名 → 改写所有配置里的同名引用（.rconfig 里的 robot/gamepad/graph）
// 切换到某套配置：按名字选中 robot / gamepad / graph。
// 通信集合仍由 graph 的 comm_refs 决定（现有 RobotStatus 同步逻辑负责推导）。
void Robot_UI_Layer::OnUIRender()
{
    // 关窗阶段别再画：此时后续可能已在销毁 Vulkan/ImGui/面板数据，
    // 再绘制会踩到已释放的 vector（表现为退出时 "vector subscript out of range"）
    if (GLFWwindow* win = Walnut::Application::Get().GetWindowHandle())
        if (glfwWindowShouldClose(win))
            return;
    ProcessPendingUiActions();
    filepanel::BeginFocusFrame();
    // 上一帧未被消费的剪贴板请求不能残留
    filepanel::ClipboardRequestRef() = filepanel::ClipboardRequest::None;
    filepanel::ClipboardTargetRef().clear();
    filepanel::ClipboardTextRef().clear();
    filepanel::ClipboardResultRef() = {};
    if (filepanel::HadFocusLastFrame())
        if (IFilePanel* focusedPanel = filepanel::Focused())
            if (focusedPanel->IsOpen())
                m_Docs.SetActive(focusedPanel->PanelPath());
    // 统一导航快捷键：Alt+Left / Alt+Right。文本输入时不抢键。
    {
        ImGuiIO& io = ImGui::GetIO();
        if (!io.WantTextInput && io.KeyAlt)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow))
                GoBack();
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow))
                GoForward();
        }
        // 常见第二套 Redo：Ctrl+Shift+Z；若用户已把 Redo 绑到该组合则走绑定，避免双触发
        {
            const ShortcutBinding& rb = m_ShortcutManager.GetBinding(ShortcutManager::ACT_REDO);
            const bool boundToAltRedo = rb.IsValid() && rb.key == ImGuiKey_Z &&
                rb.ctrl && rb.shift && !rb.alt;
            if (!boundToAltRedo && !io.WantTextInput && io.KeyCtrl && io.KeyShift &&
                ImGui::IsKeyPressed(ImGuiKey_Z))
                Redo();
        }
        // Undo/Redo 由 App 统一分发，快捷键与图标走同一个 Undo()/Redo()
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
        // 剪贴板统一入口：App 只负责识别和路由，具体选择仍由文档面板处理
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
        m_MonitorWallOpen = true;   // 调试：强制打开监视墙
    if (m_Sidebar)
        Walnut::Application::SetDockspaceLeftInset(m_Sidebar->VisibleWidth());

    static bool s_SidebarDockBuilt = false;
    filepanel::SetStructureLocked(IsFlowRunning());
    CloseMissingFilePanels();
    // 所有文档窗口统一从 DocumentManager 绘制；关闭只隐藏，保留复用
    for (IFilePanel* panel : m_Docs.Panels())
        if (panel && panel->IsOpen())
            panel->Draw(nullptr);
    {
        filepanel::ClipboardResult result;
        while (filepanel::TakeClipboardResult(result))
            NotificationBus::Get().Post(result.ok ? NotificationBus::Level::Info
                : NotificationBus::Level::Warning, result.message);
    }
    // 统一自动保存：所有面板共用同一个调度器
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
    // 统一保存事件：由编辑器发 DocumentChange，宿主一帧合并后按影响域应用
    std::vector<DocumentChange> docChanges;
    DocumentChange docChange;
    while (docevents::TakeSavedChange(docChange))
        docChanges.push_back(std::move(docChange));
    if (!docChanges.empty())
    {
        if (IsFlowRunning())
        {
            // Live 中保存不改真实链路；停止后统一应用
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
    // 驱动线程：ROBOTUI_DRIVE=host:port（无手柄环境再加 ROBOTUI_DRIVE_SINE=1）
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
                // 自动化：ROBOTUI_DRIVE_PREVIEW=1 走与“模拟”相同的预览路径，
                // 只求值 logic（typed 协议不启动连接通道）。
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
                    const std::string pipeName = gb.name;
                    const std::string padName = gb.inputs.empty()
                        ? std::string() : (gb.inputs.front().name + ".");
                    std::thread([pipeName, padName]() {
                        const double t0 = (double)GetTickCount64() / 1000.0;
                        while (!drive::RunningNames().empty())
                        {
                            const double t = (double)GetTickCount64() / 1000.0 - t0;
                            const double s = std::sin(t * 2.0 * 3.14159265);
                            drive::SetKeyNamed(pipeName, padName + "LSX", s);
                            drive::SetKeyNamed(pipeName, padName + "LSY", -s);
                            drive::SetKeyNamed(pipeName, padName + "LB", (s > 0) ? 1.0 : 0.0);
                            std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        }
                        }).detach();
                }
            }
        }
    }
    static int enterStack = -1;
    {
        ImGuiContext* ctx = ImGui::GetCurrentContext();
        enterStack = ctx ? ctx->CurrentWindowStack.Size : -1;
    }
    if (m_Sidebar && m_Sidebar->ConsumeFileOpen() && !m_Sidebar->SelectedFile().empty())
        OpenProjectFile(m_Sidebar->SelectedFile());
    // ---- 重置布局：当场生效 ----
    if (m_LayoutResetRequested)
    {
        m_LayoutResetRequested = false;
        // 保留：左侧栏（常驻）、Terminal
        // 关闭：其余宿主面板 + 所有插件窗口
        m_OptionOpen = false;
        m_MonitorWallOpen = false;
        m_AboutOpen = false;
        m_TerminalOpen = true;     // 终端保留
        if (m_PluginMgr)
            for (const auto& w : m_PluginMgr->GetWindowTitles())
                m_PluginMgr->SetWindowOpen(w.c_str(), false);
        WL_INFO_TAG("APP", "layout reset: sidebar + terminal kept, others closed");
    }
    // Option 只在“窗口获得焦点”或“正在录制快捷键”时暂停全局快捷键；
    // 打开但焦点在画布时，快捷键应正常工作。
    const bool optionFocused = m_OptionOpen && m_OptionPanel && m_OptionPanel->IsWindowFocused();
    if (!optionFocused && m_OptionPanel && m_OptionPanel->IsCapturingShortcut())
        m_OptionPanel->CancelShortcutCapture();
    const bool capturingShortcut = m_OptionPanel && m_OptionPanel->IsCapturingShortcut();
    if (m_OptionPanel)
        m_ShortcutManager.SetCapturing(optionFocused || capturingShortcut);
    static bool s_OptionWasOpen = false;
    if (!m_OptionOpen && s_OptionWasOpen && m_OptionPanel)
    {
        m_OptionPanel->CancelShortcutCapture();
        ImGui::ClearActiveID();
    }
    s_OptionWasOpen = m_OptionOpen;
    m_ShortcutManager.Process();
    // 全局编辑快捷键：优先给"当前聚焦的文件面板"，否则走工作区撤销
    if (!m_ShortcutManager.IsCapturing() &&
        ImGui::GetIO().KeyCtrl && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive())
    {
        IFilePanel* fp = filepanel::Focused();
        const bool shift = ImGui::GetIO().KeyShift;
        if (fp && ImGui::IsKeyPressed(ImGuiKey_W))
            fp->Close();
        // Ctrl+Shift+S：聚焦面板的"另存为"
        if (fp && shift && ImGui::IsKeyPressed(ImGuiKey_S))
            fp->SaveAs();
    }
    // F2 请求：把侧栏切到 Robot Status（不再有独立窗口）
    if (m_RobotStatusOpen)
    {
        m_RobotStatusOpen = false;
        if (m_Sidebar)
            m_Sidebar->ShowView(Sidebar::View::RobotStatus);
    }
    // 左侧固定栏（活动栏 + 资源管理器 / 扩展 / Robot Status / 窗口）
    if (m_Sidebar)
        m_Sidebar->Draw(nullptr);
    if (m_Sidebar)
        Walnut::Application::SetDockspaceLeftInset(m_Sidebar->VisibleWidth());
    // ShortcutTrigger 的"触发即发送一帧"依赖旧连接池，已随 RobotStatus 移除；
    // 新链路由 drive:: 按链接频率整帧发送，不再需要单帧触发。
    auto* liveStreamMgr = m_ConfigManagers->GetLiveStreamManager();
    // 手柄值不再由 mapper 轮询硬件：DeviceRegistry 采样 + GraphInput 编译后，
    // 由下面的 InputRuntime 统一写入各 mapper（ApplyFields）。
    // 设备注册表：GLFW 后端的采样必须在主线程做（XInput 后端在自己的线程里）
    // 键盘 / GLFW 手柄的采样必须拿到主窗口（OnUIRender 里没有当前上下文）
    input::DeviceRegistry::SetMainWindow(Walnut::Application::Get().GetWindowHandle());
    input::DeviceRegistry::Get().PumpMainThread();
    // 每帧唯一一次输入求值：编辑器、ChannelHub、插件都读同一份 InputFrame
    input::InputRuntime::Get().Tick();
    // 字段值统一由 InputRuntime 求（唯一来源），分发给 .logic 文件窗口；
    // 手柄面板（资产编辑器）在自己的 DrawInputMapper 里自取，不需要这里推。
    {
        std::map<std::string, float> fields;
        input::InputRuntime::Get().ApplyFirst(fields);
        // 手柄/输入字段只用于 Inputs；协议遥测由 TelemetryStore 单独提供。
        for (auto& gf : m_GraphFiles)
            if (gf && gf->IsOpen())
                gf->FeedFields(fields);
    }

    if (m_AboutOpen)
    {
        ImGui::SetNextWindowSize(ImVec2(420, 420), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(TR("About"), &m_AboutOpen,
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
        {
            ImVec2 windowSize = ImGui::GetWindowSize();
            float buttonHeight = 30.0f;
            float padding = 10.0f;
            // ---- 内容区域（可滚动子区域）----
            ImGui::BeginChild("AboutContent", ImVec2(0, windowSize.y - buttonHeight - padding * 3), false, ImGuiWindowFlags_AlwaysVerticalScrollbar);
            {
                // ---- 标题 & 版本 ----
                ImGui::PushFont(ImGui::GetIO().Fonts->Fonts[0]);
                ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), TR("Robot UI"));
                ImGui::PopFont();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", ROBOTUI_VERSION_DISPLAY);
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                // ---- 构建信息 ----
                if (ImGui::CollapsingHeader(TR("Build"), ImGuiTreeNodeFlags_DefaultOpen))
                {
                    ImGui::Text("Version:    %s", ROBOTUI_VERSION_DISPLAY);
#if defined(WL_DEBUG)
                    ImGui::Text(TR("Config:     Debug"));
#elif defined(WL_RELEASE)
                    ImGui::Text(TR("Config:     Release"));
#elif defined(WL_DIST)
                    ImGui::Text(TR("Config:     Distribution"));
#else
                    ImGui::Text(TR("Config:     Unknown"));
#endif
                    ImGui::Text("Built:      %s %s", __DATE__, __TIME__);
#ifdef _MSC_VER
                    ImGui::Text("Compiler:   MSVC %d.%02d", _MSC_VER / 100, _MSC_VER % 100);
#elif defined(__GNUC__)
                    ImGui::Text("Compiler:   GCC %d.%d.%d", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#elif defined(__clang__)
                    ImGui::Text("Compiler:   Clang %d.%d.%d", __clang_major__, __clang_minor__, __clang_patchlevel__);
#endif
                    ImGui::Text(TR("Platform:   Windows x64"));
                }
                ImGui::Spacing();
                // ---- 图形后端 ----
                if (ImGui::CollapsingHeader(TR("Graphics")))
                {
                    ImGui::Text(TR("Backend:    Vulkan"));
                    VkPhysicalDeviceProperties props = {};
                    vkGetPhysicalDeviceProperties(Walnut::Application::GetPhysicalDevice(), &props);
                    ImGui::Text("GPU:        %s", props.deviceName);
                    ImGui::Text("Vulkan:     %d.%d.%d",
                        VK_API_VERSION_MAJOR(props.apiVersion),
                        VK_API_VERSION_MINOR(props.apiVersion),
                        VK_API_VERSION_PATCH(props.apiVersion));
                    ImGui::Text("Driver:     %d.%d.%d",
                        VK_API_VERSION_MAJOR(props.driverVersion),
                        VK_API_VERSION_MINOR(props.driverVersion),
                        VK_API_VERSION_PATCH(props.driverVersion));
                }
                ImGui::Spacing();
                // ---- 依赖与致谢 ----
                if (ImGui::CollapsingHeader(TR("Third-Party")))
                {
                    ImGui::BulletText("Dear ImGui (docking branch)");
                    ImGui::BulletText("ImPlot v0.16");
                    ImGui::BulletText("imgui-node-editor");
                    ImGui::BulletText("GLFW 3.x");
                    ImGui::BulletText("Vulkan SDK");
                    ImGui::BulletText("yaml-cpp");
                    ImGui::BulletText("spdlog");
                    ImGui::BulletText("glm");
                    ImGui::BulletText("stb_image");
                    ImGui::BulletText("Walnut (application framework)");
                    ImGui::BulletText("ImTerm (terminal emulator)");
                }
                ImGui::Spacing();
                // ---- 资源链接 ----
                if (ImGui::CollapsingHeader(TR("Resources")))
                {
                    ImGui::Text(TR("Wiki: "));
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f), "github.com/ShouKL/Robot-UI/wiki");
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::SetTooltip("Click to open in browser");
                        if (ImGui::IsMouseClicked(0))
                            ShellExecuteA(nullptr, "open", "https://github.com/ShouKL/Robot-UI/wiki/README.md", nullptr, nullptr, SW_SHOWNORMAL);
                    }
                }
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::TextDisabled("(c) 2025-2026  Robot UI Team");
            }
            ImGui::EndChild();
            // ---- 底部固定 Close 按钮 ----
            ImGui::SetCursorPosY(windowSize.y - buttonHeight - padding);
            if (ImGui::Button(TR("Close"), ImVec2(-1, buttonHeight)))
                m_AboutOpen = false;
        }
        ImGui::End();
    }
    if (m_OptionOpen && m_OptionPanel) {
        DockHostPanelOnce();
        HostStackCheck("Options", true);
        m_OptionPanel->DrawOptionPanel(&m_OptionOpen);
        HostStackCheck("Options", false);

    }
    // ---- MonitorWallPanel 必须在 Status 前运行（Update 检测错误 → 自动重连 → Status UI 即时反映） ----
    if (m_MonitorWallOpen && m_MonitorWall)
    {
        if (std::getenv("ROBOTUI_MONITOR_WALL"))
            ImGui::SetNextWindowFocus();
        {
            auto* lsm = m_ConfigManagers ? m_ConfigManagers->GetLiveStreamManager() : nullptr;
            m_MonitorWall->SetActiveStreamIndex(lsm ? lsm->GetSelectedIndex() : 0);
        }
        DockHostPanelOnce();
        HostStackCheck("MonitorWallPanel", true);
        m_MonitorWall->Draw(&m_MonitorWallOpen);
        HostStackCheck("MonitorWallPanel", false);
    }
    // ---- LiveStream TCP 意外断连自动重连（不受 MonitorWallPanel 开关影响） ----
    {
        auto* lsm = m_ConfigManagers->GetLiveStreamManager();
        if (lsm) {
            for (int i = 0; i < lsm->GetItemCount(); ++i) {
                auto* s = lsm->GetDeviceByIndex(i);
                if (s && s->IsUnexpectedDisconnect()) {
                    WL_INFO_TAG("APP", "LiveStream auto-reconnect: {} — reconnecting", s->name);
                    s->TryOpen(std::max(0, s->retry));
                }
            }
        }
    }
    // Robot Status 现在嵌在左侧固定栏里绘制（见 Sidebar 的第三个图标）
    // Terminal / Output (merged into one panel)
    if (m_TerminalPanel)
    {
        DockHostPanelOnce();
        HostStackCheck("Terminal", true);
        m_TerminalPanel->Draw(&m_TerminalOpen);
        HostStackCheck("Terminal", false);
    }
    // 机器人配置集合（一套 = robot + gamepad + graph）
    // 已移除独立窗口：切换"当前链路"改在资源管理器里点链路（单击设为当前，双击打开图）
    // ---- 收纳盒记忆：关掉盒子 → 里面窗口全关；再打开 → 复原 ----
    static int  toolboxRestoreGrace = 0;       // 复原后的宽限帧数
    static bool toolboxLayoutRestored = false;   // 本次打开是否已重建布局
    static std::set<std::string> toolboxDockRequested;
    // 基线对比：多出来的窗口就是没闭合的那个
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
    // ---- 插件系统渲染 ----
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
        // 调试：5s 停用（验证真正卸载），9s 重新启用
        if (!m_UnloadTestName.empty())
        {
            const double t = glfwGetTime() - m_UnloadTestStart;
            if (!m_UnloadTestDone && t > 5.0)
            {
                m_UnloadTestDone = true;
                m_PluginMgr->DisablePlugin(m_UnloadTestName);
                WL_INFO_TAG("PLUGIN", "unload test: disabled '{}'", m_UnloadTestName);
            }
            else if (m_UnloadTestDone && !m_UnloadTestEnabled && t > 9.0)
            {
                m_UnloadTestEnabled = true;
                m_PluginMgr->EnablePlugin(m_UnloadTestName);
                WL_INFO_TAG("PLUGIN", "unload test: re-enabled '{}'", m_UnloadTestName);
            }
        }
        m_PluginMgr->OnUpdate(ImGui::GetIO().DeltaTime);
        protocol_runtime::Manager::Get().Tick(ImGui::GetIO().DeltaTime);
        m_PluginMgr->OnUIRender();
    }
    // 扩展详情窗口（从侧栏扩展列表点开）
    if (m_ExtensionDetailOpen && m_ExtensionDetail)
    {
        m_ExtensionDetail->Draw(&m_ExtensionDetailOpen);
    }
    // 未被任何面板消费的剪贴板请求不能跨帧残留
    filepanel::ClipboardRequestRef() = filepanel::ClipboardRequest::None;
    filepanel::ClipboardTargetRef().clear();
    filepanel::ClipboardTextRef().clear();
}

// --- Entry Point ---
// 标题栏工具栏的小图标（矢量绘制，无纹理依赖）
//   kind: 0=新建 1=打开 2=保存
// 标题栏工具栏的小图标（矢量绘制，模仿 codicon 风格，不依赖纹理）
//   kind: 0=新建 1=打开 2=保存 3=回退 4=前进 5=撤销 6=重做
static bool TitlebarIconButton(const char* id, int kind, const char* tooltip, bool enabled = true)
{
    ImGui::PushID(id);
    const float box = 22.0f;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    bool clicked = false;
    if (enabled)
        clicked = ImGui::InvisibleButton("##tb", ImVec2(box, 18.0f));
    else
        ImGui::Dummy(ImVec2(box, 18.0f));
    const bool hovered = enabled && ImGui::IsItemHovered();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = !enabled ? IM_COL32(105, 105, 105, 255)
        : (hovered ? IM_COL32(238, 238, 238, 255) : IM_COL32(185, 185, 185, 255));
    if (hovered)
        dl->AddRectFilled(min, max, IM_COL32(255, 255, 255, 24), 3.0f);
    const float cx = (min.x + max.x) * 0.5f;
    const float cy = (min.y + max.y) * 0.5f;
    const float r = 5.5f;
    switch (kind)
    {
    case 0:   // 新建：加号
        dl->AddLine(ImVec2(cx - r, cy), ImVec2(cx + r, cy), col, 1.4f);
        dl->AddLine(ImVec2(cx, cy - r), ImVec2(cx, cy + r), col, 1.4f);
        break;
    case 1:   // 打开：文件夹
        dl->AddRect(ImVec2(cx - r, cy - r + 1.5f), ImVec2(cx + r, cy + r - 1.0f), col, 1.5f, 0, 1.3f);
        dl->AddLine(ImVec2(cx - r, cy - r + 1.5f), ImVec2(cx - r + 3.0f, cy - r - 2.0f), col, 1.3f);
        break;
    case 2:   // 保存：软盘
        dl->AddRect(ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), col, 1.0f, 0, 1.3f);
        dl->AddRectFilled(ImVec2(cx - 2.0f, cy - r), ImVec2(cx + 2.0f, cy - 1.0f), col, 0.5f);
        dl->AddRect(ImVec2(cx - 3.0f, cy + 1.0f), ImVec2(cx + 3.0f, cy + r), col, 0.5f);
        break;
    case 3:   // 回退：左箭头
        dl->AddLine(ImVec2(cx + r, cy), ImVec2(cx - r + 1.0f, cy), col, 1.4f);
        dl->AddLine(ImVec2(cx - r + 1.0f, cy), ImVec2(cx - r + 4.0f, cy - 3.0f), col, 1.4f);
        dl->AddLine(ImVec2(cx - r + 1.0f, cy), ImVec2(cx - r + 4.0f, cy + 3.0f), col, 1.4f);
        break;
    case 4:   // 前进：右箭头
        dl->AddLine(ImVec2(cx - r, cy), ImVec2(cx + r - 1.0f, cy), col, 1.4f);
        dl->AddLine(ImVec2(cx + r - 1.0f, cy), ImVec2(cx + r - 4.0f, cy - 3.0f), col, 1.4f);
        dl->AddLine(ImVec2(cx + r - 1.0f, cy), ImVec2(cx + r - 4.0f, cy + 3.0f), col, 1.4f);
        break;
    case 5:   // 撤销：向左上方弯的箭头
        dl->PathClear();
        dl->PathArcTo(ImVec2(cx, cy + 1.0f), r - 1.0f, 3.14159f, 4.71239f, 12);
        dl->PathStroke(col, 0, 1.4f);
        dl->AddLine(ImVec2(cx - r + 1.0f, cy + 1.0f), ImVec2(cx - r + 1.0f, cy - 3.0f), col, 1.4f);
        dl->AddLine(ImVec2(cx - r + 1.0f, cy + 1.0f), ImVec2(cx - r + 4.0f, cy + 1.0f), col, 1.4f);
        break;
    default:  // 重做：向右上方弯的箭头
        dl->PathClear();
        dl->PathArcTo(ImVec2(cx, cy + 1.0f), r - 1.0f, 3.14159f, 1.5708f, 12);
        dl->PathStroke(col, 0, 1.4f);
        dl->AddLine(ImVec2(cx + r - 1.0f, cy + 1.0f), ImVec2(cx + r - 1.0f, cy - 3.0f), col, 1.4f);
        dl->AddLine(ImVec2(cx + r - 1.0f, cy + 1.0f), ImVec2(cx + r - 4.0f, cy + 1.0f), col, 1.4f);
        break;
    }
    if (hovered && tooltip)
    {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted(TR(tooltip));
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return clicked;
}

// 用 Codicon 纹理画的工具栏按钮（与侧栏图标同一套光栅化流程）
static bool TitlebarImageButton(const char* id, Walnut::Image* icon, const char* tooltip, bool enabled = true, const char* fallback = nullptr, bool active = false, float iconSize = 14.0f)
{
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    bool clicked = false;
    if (enabled)
        clicked = ImGui::InvisibleButton("##tb", ImVec2(22.0f, 18.0f));
    else
        ImGui::Dummy(ImVec2(22.0f, 18.0f));
    // 禁用状态也要能悬浮出名字：hovered 不与 enabled 绑定
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active)
        dl->AddRectFilled(min, max, UI::Color::Accent(), 3.0f);
    else if (hovered)
        dl->AddRectFilled(min, max, IM_COL32(255, 255, 255, 28), 3.0f);
    // 可用时亮一些（与侧栏图标接近），不可用时压暗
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

Walnut::Application* Walnut::CreateApplication(int argc, char** argv)
{
    Walnut::Log::Init();
    // R2 迁移工具（无界面）：ROBOTUI_STREAM_MIGRATE=<in.stream>|<out.stream>
    // 打开旧 .stream → 按新格式写回，用于批量迁移与回归验证。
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
    // R3 视频图工具（无界面）：ROBOTUI_VIDEO_TEST=<graph.video>[|<streams dir>]
    // 加 ROBOTUI_VIDEO_TEST_RUN=1 会真的启动 3 秒并打印每个 sink 的帧数。
    if (const char* vt = std::getenv("ROBOTUI_VIDEO_TEST"))
    {
        const std::string spec(vt);
        const size_t bar = spec.find('|');
        const std::string file = bar == std::string::npos ? spec : spec.substr(0, bar);
        std::string dir = bar == std::string::npos ? std::string() : spec.substr(bar + 1);
        if (dir.empty())
            dir = std::filesystem::u8path(file).parent_path().string();
        VideoGraph graph;
        std::vector<std::string> errors;
        bool ok = graph.LoadFile(file, &errors);
        if (ok)
        {
            // 序列化往返：ToText → LoadFromText 后节点/连线数必须一致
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
            const auto sp = std::filesystem::u8path(dir) / (n.stream + ".stream");
            LiveStream ls;
            if (LoadStreamFile(sp.string(), ls))
            {
                std::snprintf(ls.name, sizeof(ls.name), "%s", n.stream.c_str());
                streams[n.stream] = ls;
            }
            else
            {
                errors.push_back("加载 .stream 失败: " + sp.string());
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
    // 双击 .rbt（或命令行）时第一个参数即工程入口
    if (argc > 1 && argv && argv[1] && argv[1][0])
        g_StartupProjectPath = argv[1];
    Walnut::ApplicationSpecification spec;
    spec.Name = "Robot UI";
    spec.Version = ROBOTUI_VERSION_DISPLAY;
    spec.CustomTitlebar = true;
    spec.CenterWindow = true;
    spec.IconPath = FileManager::GetExeDir() + "..\\..\\..\\asset\\picture\\Kernel.png";
    Walnut::Application* app = new Walnut::Application(spec);
    WL_INFO_TAG("APP", "Robot UI application created");
    std::shared_ptr<Robot_UI_Layer> uiLayer = std::make_shared<Robot_UI_Layer>();
    app->PushLayer(uiLayer);
    app->SetShutdownCallback([uiLayer]() { uiLayer->ReleaseTitlebarIcons(); });
    // 标题栏第二行：回退/前进 | 新建/打开/保存 | 撤销/重做（工具栏图标行）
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
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("fwd", uiLayer->ToolbarIcon(1), "前进", uiLayer->CanGoForward()))
            uiLayer->GoForward();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        if (TitlebarImageButton("new", uiLayer->ToolbarIcon(6), tipNew.c_str()))
            uiLayer->FileNew();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("open", uiLayer->ToolbarIcon(2), tipOpen.c_str()))
            uiLayer->FileOpen();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("save", uiLayer->ToolbarIcon(3), tipSave.c_str()))
            uiLayer->FileSave();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        if (TitlebarImageButton("undo", uiLayer->ToolbarIcon(4), tipUndo.c_str(), canUndoAny()))
            undoAny();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        if (TitlebarImageButton("redo", uiLayer->ToolbarIcon(5), tipRedo.c_str(), canRedoAny()))
            redoAny();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        const bool simRunning = uiLayer->IsSimulatingAny();
        if (TitlebarImageButton("simulate", uiLayer->ToolbarIcon(simRunning ? 9 : 7),
            simRunning ? "停止本地预览" : "本地预览（不发送数据）", true,
            simRunning ? "停止" : "预览"))
            uiLayer->ToggleSimulate();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        const bool flowRunning = uiLayer->IsFlowRunning();
        if (TitlebarImageButton("runvideo", uiLayer->ToolbarIcon(flowRunning ? 9 : 8),
            flowRunning ? "停止联机运行" : "联机运行（真实连接 + 工程视频图）", true,
            flowRunning ? "停止" : "联机"))
            uiLayer->ToggleVideoRun();
        hovered = hovered || ImGui::IsItemHovered();
        ImGui::SameLine();
        ImGui::Dummy(ImVec2(6.0f, 18.0f));
        ImGui::SameLine();
        {
            const bool on = uiLayer->IsYamlVisible();
            if (TitlebarImageButton("yaml", uiLayer->ToolbarIcon(10),
                "所有文件显示/隐藏 YAML", true, nullptr, on, 17.0f))
                uiLayer->SetAllYamlVisible(!on);
            hovered = hovered || ImGui::IsItemHovered();
        }
        ImGui::PopStyleVar(2);
        return hovered;
        });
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
            if (ImGui::BeginMenu(TR("Edit")))
            {
                if (ImGui::MenuItem(TR("Undo"), hUndo.c_str()))
                {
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
                    uiLayer->GetShowMonitorWall() = true;
                ImGui::EndMenu();
            }
            if (ImGui::BeginMenu(TR("Help")))
            {
                if (ImGui::MenuItem(TR("About"), hAbout.c_str()))
                {
                    uiLayer->ShowAbout();
                }
                ImGui::EndMenu();
            }
        });
    return app;
}
