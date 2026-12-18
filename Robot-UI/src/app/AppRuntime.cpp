// ==========================================================================
// AppRuntime.cpp — 运行时协调：链路/视频图启停、仿真开关、手柄采样线程、UI 动作分发
// ==========================================================================
#include "App.h"
#include "..\editor\LogicEditor.h"
#include "..\editor\VideoEditor.h"
#include "..\ui\panel\RuntimePanel.h"
#include "ConfigManagers.h"
#include "..\runtime\RobotStateView.h"
#include "..\runtime\Driver.h"
#include "..\io\FileManager.h"
#include "..\plugin\PluginManager.h"
#include "..\ui\Sidebar.h"
#include "..\ui\panel\ExtensionDetailPanel.h"
#include "..\ui\panel\MonitorWallPanel.h"
#include "..\ui\panel\OptionPanel.h"
#include "..\ui\panel\TerminalPanel.h"
#include "Walnut\Application.h"
#include "..\core\NotificationBus.h"
#include "..\model\Project.h"
#include "..\model\Stream.h"
#include "..\graph\VideoGraph.h"
#include "..\runtime\ChannelHub.h"
#include "..\runtime\DeviceRegistry.h"
#include "..\runtime\Driver.h"
#include "..\runtime\InputRuntime.h"
#include "..\runtime\TelemetryStore.h"
#include "..\runtime\VideoRuntime.h"
#include "..\ui\Style.h"
#include "..\ui\panel\RuntimePanel.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <thread>

namespace
{
    // 工程清单里记的路径与编辑器里拿到的路径，可能是相对/绝对、大小写或斜杠不同，
    // 统一成规范绝对路径再比较（Windows 大小写不敏感）。
    std::wstring NormalizePathForCompare(const std::string& path)
    {
        std::error_code ec;
        const std::filesystem::path q = std::filesystem::u8path(path);
        std::filesystem::path abs = std::filesystem::weakly_canonical(q, ec);
        if (ec)
            abs = std::filesystem::absolute(q, ec).lexically_normal();
        std::wstring w = abs.wstring();
        for (auto& c : w)
            c = (wchar_t)std::towlower(c);
        return w;
    }
    bool SamePath(const std::string& a, const std::string& b)
    {
        if (a.empty() || b.empty())
            return false;
        std::error_code ec;
        if (std::filesystem::equivalent(std::filesystem::u8path(a), std::filesystem::u8path(b), ec) && !ec)
            return true;
        return NormalizePathForCompare(a) == NormalizePathForCompare(b);
    }
    // 正在用的 .stream 参数指纹：只取会进管线的字段，用于判断保存后要不要重启
    std::string StreamsSignature(const VideoGraph& graph,
        const std::map<std::string, LiveStream>& streams)
    {
        std::string sig;
        for (const auto& n : graph.nodes)
        {
            if (n.type != VideoNodeType::Stream || n.stream.empty())
                continue;
            sig += n.stream;
            sig += '|';
            const auto it = streams.find(n.stream);
            if (it == streams.end())
            {
                sig += "<missing>\n";
                continue;
            }
            const LiveStream& ls = it->second;
            sig += ls.GetUrl();
            sig += '|';
            sig += ls.GetTransportName();
            sig += '|';
            sig += std::to_string(ls.latency);
            sig += '|';
            sig += ls.GetDecoderName();
            sig += '|';
            sig += ls.GetCodecName();
            for (const auto& kv : ls.props)
            {
                sig += '|';
                sig += kv.first;
                sig += '=';
                sig += kv.second;
            }
            sig += '\n';
        }
        return sig;
    }
}

bool Robot_UI_Layer::IsProjectVideoPath(const std::string& path) const
{
    return !m_VideoGraphPath.empty() && SamePath(path, m_VideoGraphPath);
}

bool Robot_UI_Layer::RefreshVideoGraphFromSource()
{
    // 1) 打开中的 .video 编辑器：内存里的图才是最新（自动保存有防抖，磁盘可能落后）
    for (auto& v : m_VideoEditors)
    {
        if (!v || !v->IsOpen() || v->Path().empty())
            continue;
        if (!IsProjectVideoPath(v->Path()))
            continue;
        m_VideoGraph = v->Graph();
        // 顺手落盘：磁盘和实际运行的内容保持一致，下次冷启动不会又读到旧图
        if (v->IsDirty() && !v->SaveNow())
            WL_WARN_TAG("VIDEO", "编辑器里的 .video 保存失败，按内存内容运行: {}", v->Path());
        WL_INFO_TAG("APP", "视频图以打开中的编辑器为准: {} 节点 / {} 连线",
            (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
        return true;
    }
    // 2) 没有打开的编辑器：重新读工程的 .video
    if (m_VideoGraphPath.empty())
        return false;
    std::vector<std::string> errors;
    VideoGraph fresh;
    if (!fresh.LoadFile(m_VideoGraphPath, &errors))
    {
        // 读不出来就不再拿旧图跑，避免监视墙继续显示已经不存在的连线
        m_VideoGraph = VideoGraph{};
        for (const auto& e : errors)
            WL_WARN_TAG("VIDEO", "{}: {}", m_VideoGraphPath, e);
        return false;
    }
    m_VideoGraph = std::move(fresh);
    WL_INFO_TAG("APP", "视频图 {}: {} 节点 / {} 连线", m_VideoGraphPath,
        (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
    return true;
}

std::string Robot_UI_Layer::VideoStreamFileFor(const std::string& name) const
{
    if (name.empty())
        return {};
    // .rbt 里有 名字→文件 映射就用它，否则按 .video 同目录 <名字>.stream 找（和 .video 编辑器一致）
    if (!m_NewProjectPath.empty())
    {
        const project::Model& pm = m_WorkspaceModel.Project();
        for (const auto& se : pm.Streams())
            if (se.name == name && !se.streamFile.empty())
                return (std::filesystem::u8path(pm.Dir()) /
                    std::filesystem::u8path(se.streamFile)).string();
    }
    if (m_VideoGraphPath.empty())
        return {};
    return (std::filesystem::u8path(m_VideoGraphPath).parent_path() /
        std::filesystem::u8path(name + ".stream")).string();
}

void Robot_UI_Layer::RefreshVideoStreams()
{
    if (m_VideoGraphPath.empty())
        return;
    int refreshed = 0;
    for (const auto& n : m_VideoGraph.nodes)
    {
        if (n.type != VideoNodeType::Stream || n.stream.empty())
            continue;
        const std::string path = VideoStreamFileFor(n.stream);
        LiveStream ls;
        if (!LoadStreamFile(path, ls))
        {
            WL_WARN_TAG("VIDEO", "刷新 .stream 失败，沿用打开工程时的缓存: {}", path);
            continue;
        }
        std::snprintf(ls.name, sizeof(ls.name), "%s", n.stream.c_str());
        m_VideoStreams[n.stream] = ls;
        ++refreshed;
    }
    if (refreshed > 0)
        WL_INFO_TAG("VIDEO", "视频图 .stream 已按磁盘刷新（{} 路）", refreshed);
}

void Robot_UI_Layer::OnVideoDocumentSaved(const std::string& path)
{
    if (!IsProjectVideoPath(path))
        return;     // 不是工程正在用的那张 .video
    const bool wasRunning = IsVideoGraphRunning();
    const std::string running = wasRunning ? m_RunningVideoGraph : std::string();
    // 以最新内容为准（编辑器可能又改了，自动保存还没跟上）
    if (!RefreshVideoGraphFromSource())
    {
        if (wasRunning)
        {
            StopVideoGraph();
            WL_WARN_TAG("VIDEO", "{} 读取失败，已停止视频图", path);
        }
        return;
    }
    const std::string fresh = m_VideoGraph.ToText();
    if (!wasRunning)
    {
        WL_INFO_TAG("APP", "视频图已更新为 {} 节点 / {} 连线（下次运行生效）",
            (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
        return;
    }
    if (fresh == running)
        return;     // 内容和在跑的一样（只挪了节点/重复保存），不打断管线
    // 图变了：旧管线必须停（否则监视墙继续放旧预览），再按新内容重启；
    // 新图不可运行时保持停止，监视墙不再显示旧图标。
    StopVideoGraph();
    WL_INFO_TAG("VIDEO", "视频图已改变，旧管线已停（{} 节点 / {} 连线）",
        (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
    StartVideoGraph();
}

void Robot_UI_Layer::OnStreamDocumentSaved(const std::string& path)
{
    if (m_VideoGraph.Empty())
        return;
    // 只关心图里引用到的 .stream
    bool used = false;
    for (const auto& n : m_VideoGraph.nodes)
        if (n.type == VideoNodeType::Stream && SamePath(VideoStreamFileFor(n.stream), path))
        {
            used = true;
            break;
        }
    if (!used)
        return;
    const bool wasRunning = IsVideoGraphRunning();
    const std::string before = wasRunning ? m_RunningVideoStreams : std::string();
    RefreshVideoStreams();
    const std::string after = StreamsSignature(m_VideoGraph, m_VideoStreams);
    if (!wasRunning)
    {
        WL_INFO_TAG("APP", "视频图 .stream 已更新（下次运行生效）");
        return;
    }
    if (after == before)
        return;     // 只是重复保存/改了不参与管线的字段，不打断管线
    if (m_Runtime.IsPreview())
    {
        // 本地预览的源是图标，改 .stream 不影响当前管线；下次运行会重读
        WL_INFO_TAG("APP", "视频图 .stream 已更新（预览模式不重启管线）");
        return;
    }
    // 联机运行用的是真实 rtspsrc：参数变了必须重建管线
    StopVideoGraph();
    WL_INFO_TAG("VIDEO", "视频图 .stream 已改变，按新参数重启");
    StartVideoGraph();
}

void Robot_UI_Layer::StartVideoGraph()
{
    // 工程打开时缓存的 m_VideoGraph 可能已经过期（刚在编辑器里连/断了线），
    // 启动前一律重新取一次，否则文件明明有连线却按 0 连线去展开。
    RefreshVideoGraphFromSource();
    // .stream 同理：改了 url/latency/decoder 后要按磁盘重读，才能在这次运行里生效
    RefreshVideoStreams();
    if (m_VideoGraph.Empty())
    {
        if (m_VideoGraphPath.empty())
            WL_WARN_TAG("VIDEO", "没有可运行的 .video（工程未声明 video: 或加载失败）");
        else
            WL_WARN_TAG("VIDEO", "{} 里没有节点，视频图不启动", m_VideoGraphPath);
        return;
    }
    std::vector<std::string> errors;
    if (!StartVideoGraphFrom(m_VideoGraph, m_VideoStreams, errors))
    {
        for (const auto& e : errors)
            WL_ERROR_TAG("VIDEO", "启动失败: {}", e);
        return;
    }
    WL_INFO_TAG("VIDEO", "工程级视频图已启动（{} 节点 / {} 路流）",
        (int)m_VideoGraph.nodes.size(), (int)m_VideoStreams.size());
    if (m_VideoRuntime)
        WL_INFO_TAG("VIDEO", "pipeline={}", m_VideoRuntime->DumpPipeline());
}

bool Robot_UI_Layer::StartVideoGraphFrom(const VideoGraph& graph,
    const std::map<std::string, LiveStream>& streams,
    std::vector<std::string>& errors)
{
    StopVideoGraph();
    m_VideoRuntime = std::make_unique<VideoRuntime>();
    if (!m_VideoRuntime->Start(graph, streams, errors))
    {
        m_VideoRuntime.reset();
        return false;
    }
    // 记下正在跑的图/流参数：保存事件回来时能判断“其实没变”，不必停/起管线
    m_RunningVideoGraph = graph.ToText();
    m_RunningVideoStreams = StreamsSignature(graph, streams);
    return true;
}

void Robot_UI_Layer::StopVideoGraph()
{
    m_RunningVideoGraph.clear();
    m_RunningVideoStreams.clear();
    if (!m_VideoRuntime)
        return;
    m_VideoRuntime->Stop();
    m_VideoRuntime.reset();
    WL_INFO_TAG("VIDEO", "工程级视频图已停止");
}

bool Robot_UI_Layer::IsVideoGraphRunning() const
{
    return m_VideoRuntime && m_VideoRuntime->IsRunning();
}

bool Robot_UI_Layer::IsSimulatingAny() const
{
    if (m_Runtime.IsPreview())
        return true;
    for (const auto& g : m_GraphFiles)
        if (g && g->IsOpen() && g->IsSimulating())
            return true;
    for (const auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->IsPreviewRunning())
            return true;
    return false;
}

bool Robot_UI_Layer::IsFlowRunning() const
{
    if (m_Runtime.IsPreview())
        return false;
    for (const auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->IsPreviewRunning())
            return false;
    return (m_RuntimePanel && m_RuntimePanel->IsConnected()) || IsVideoGraphRunning();
}

void Robot_UI_Layer::ExecuteUiAction(int action)
{
    // 图求值线程中触发的“运行/连接/保存”动作不能当场执行：
    // 先入队，下一帧 UI 线程处理，避免在 Evaluate 内改图状态。
    if (action >= (int)UiActionId::Simulate && action <= (int)UiActionId::Save)
    {
        if (m_PendingUiActions.size() < 16)
            m_PendingUiActions.push_back(action);
        return;
    }
    switch ((UiActionId)action)
    {
    case UiActionId::Explorer:      if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Explorer); break;
    case UiActionId::Extensions:    if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Extensions); break;
    case UiActionId::RobotStatus:   if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::RobotStatus); break;
    case UiActionId::Windows:       if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Windows); break;
    case UiActionId::Terminal:      m_TerminalOpen = !m_TerminalOpen; break;
    case UiActionId::MonitorWallPanel:   m_MonitorWallOpen = !m_MonitorWallOpen; break;
    case UiActionId::Yaml:          SetAllYamlVisible(!m_Docs.ShowYaml()); break;
    case UiActionId::Fullscreen:
        if (HWND hwnd = GetActiveWindow())
            ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        break;
    case UiActionId::ResetLayout:   RequestLayoutReset(); break;
    case UiActionId::NextCamera:
        if (auto* mgr = m_ConfigManagers ? m_ConfigManagers->GetLiveStreamManager() : nullptr)
        {
            const int n = mgr->GetItemCount();
            if (n > 0) mgr->SelectItem((mgr->GetSelectedIndex() + 1) % n);
        }
        break;
    default: break;
    }
}

void Robot_UI_Layer::ProcessPendingUiActions()
{
    if (m_PendingUiActions.empty())
        return;
    std::vector<int> pending;
    pending.swap(m_PendingUiActions);
    for (int action : pending)
    {
        switch ((UiActionId)action)
        {
        case UiActionId::Simulate:      ToggleSimulate(); break;
        case UiActionId::Flow:          ToggleVideoRun(); break;
        case UiActionId::ConnectAll:
            if (m_RuntimePanel) m_RuntimePanel->Connect();
            StartVideoGraph();
            break;
        case UiActionId::EmergencyStop:
            StopVideoGraph();
            if (m_RuntimePanel) m_RuntimePanel->Disconnect();
            break;
        case UiActionId::Save:          FileSave(); break;
        default: break;
        }
    }
}

void Robot_UI_Layer::ToggleVideoRun()
{
    // Preview → Live：先完整停掉预览，包括工作区级 drive / video
    if (m_Runtime.IsPreview())
    {
        if (m_RuntimePanel)
            m_RuntimePanel->StopPreview();
        StopVideoGraph();
        for (auto& g : m_GraphFiles)
            if (g && g->IsOpen() && g->IsSimulating())
            {
                g->ToggleSimulate();
                g->SetDrivePreview(false);
            }
        for (auto& v : m_VideoEditors)
            if (v && v->IsOpen() && v->IsPreviewRunning())
                v->ToggleRun();
        m_Runtime.Stop();
    }
    const bool connected = m_RuntimePanel && m_RuntimePanel->IsConnected();
    const bool video = IsVideoGraphRunning();
    if (connected || video)
    {
        if (connected)
            m_RuntimePanel->Disconnect();
        if (video)
            StopVideoGraph();
        m_Runtime.Stop();
        WL_INFO_TAG("APP", "联机运行已停止");
        ApplyPendingDocumentChanges();
        return;
    }
    // 保险：编辑器级预览（没有经过工具栏）也要先停
    for (auto& g : m_GraphFiles)
        if (g && g->IsOpen() && g->IsSimulating())
        {
            g->ToggleSimulate();
            g->SetDrivePreview(false);
        }
    for (auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->IsPreviewRunning())
            v->ToggleRun();
    if (m_RuntimePanel)
        m_RuntimePanel->Connect();
    StartVideoGraph();
    m_Runtime.Set(RuntimeManager::Mode::Live);
    WL_INFO_TAG("APP", "联机运行已启动（真实连接 + 工程视频图）");
}

void Robot_UI_Layer::ToggleSimulate()
{
    // 工作区级 Preview 不再依赖“有没有打开 logic/video 编辑器”
    if (IsFlowRunning())
    {
        if (m_RuntimePanel)
            m_RuntimePanel->Disconnect();
        StopVideoGraph();
    }

    const bool any = IsSimulatingAny();
    if (any)
    {
        if (m_RuntimePanel)
            m_RuntimePanel->StopPreview();
        StopVideoGraph();
        for (auto& g : m_GraphFiles)
            if (g && g->IsOpen() && g->IsSimulating())
            {
                g->ToggleSimulate();
                g->SetDrivePreview(false);
            }
        for (auto& v : m_VideoEditors)
            if (v && v->IsOpen() && v->IsPreviewRunning())
                v->ToggleRun();
        m_Runtime.Stop();
        WL_INFO_TAG("APP", "本地预览已停止");
        return;
    }

    bool started = false;
    if (m_RuntimePanel && m_RuntimePanel->StartPreview())
        started = true;
    // 必须先进入 Preview，VideoRuntime 展开 source 时才会走图标源
    m_Runtime.StartPreview(this);
    // 模拟也走 video 图；源由 Stream 在 Preview 下切成图标，video 只负责处理
    StartVideoGraph();
    for (auto& g : m_GraphFiles)
        if (g && g->IsOpen() && !g->IsSimulating())
        {
            g->ToggleSimulate();
            g->SetDrivePreview(!started);   // RuntimePanel 已启动时不重复启动
        }
    // 模拟不启动 .video 预览，视频统一走 ImageVideoSource
    bool anyPreview = false;
    for (const auto& n : drive::RunningNames())
        if (drive::IsPreviewNamed(n)) { anyPreview = true; break; }
    if (started || IsVideoGraphRunning() || anyPreview ||
        (m_RuntimePanel && m_RuntimePanel->IsPreviewing()))
        m_Runtime.StartPreview(this);
    else
        m_Runtime.Stop();
    WL_INFO_TAG("APP", "本地预览已启动（工作区级，不发送数据），globalMode={}", RuntimeManager::GlobalMode());
}

void Robot_UI_Layer::InputRoutine()
{
    WL_INFO_TAG("GAMEPAD", "Input routine started");
    unsigned int iteration = 0;
    while (m_Running)
    {
        ++iteration;
        try
        {
            auto t0 = std::chrono::steady_clock::now();
            {
                // 把实时手柄值喂给【每一条正在运行的链路】：
                // 值来自 InputRuntime 按 .input 编译好的字段（与链路一一对应）。
                // 这样两条链路各拿各的字段，互不影响。
                if (!m_DriveSineInjection)
                {
                    // 只喂已完成握手/打开端口的链路；TCP 还在 connect 时喂键没有意义，
                    // 也会让日志看起来像"点连接立马就有手柄值"。
                    for (const auto& pipe : drive::ConnectedNames())
                    {
                        std::map<std::string, float> fields;
                        if (!input::InputRuntime::Get().Apply(pipe, fields) || fields.empty())
                            continue;
                        std::map<std::string, double> kv;
                        for (const auto& f : fields)
                            kv[f.first] = (double)f.second;
                        drive::SetKeyMapNamed(pipe, kv);
                    }
                }
            }
            int freqHz = m_RobotState ? m_RobotState->GetSendFreqHz() : 100;
            if (freqHz < 1) freqHz = 1;
            auto target = t0 + std::chrono::microseconds(1000000 / freqHz);
            auto now = std::chrono::steady_clock::now();
            if (now < target) {
                auto remain = target - now;
                if (freqHz >= 200)
                    while (std::chrono::steady_clock::now() < target) YieldProcessor();
                else
                    std::this_thread::sleep_for(remain);
            }
            // 如果本帧超时，不补 sleep，直接进入下一帧
        } // try
        catch (const std::exception& e)
        {
            WL_ERROR_TAG("GAMEPAD", "Exception in loop #{}: {}", iteration, e.what());
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        catch (...)
        {
            WL_ERROR_TAG("GAMEPAD", "Unknown exception in loop #{}", iteration);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    WL_INFO_TAG("GAMEPAD", "Input routine stopped");
}












