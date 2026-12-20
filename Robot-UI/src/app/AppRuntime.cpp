// ============================================================================
// File   : Robot-UI/src/app/AppRuntime.cpp
// Module : App / Runtime
// Brief  : 实现视频图运行时控制、仿真启停切换与后台手柄输入采集循环
// Details:
//   - 通过 StreamsSignature 对比流配置差异，在文档保存时刷新并按需重启视频图
//   - 实现视频图启停与 ToggleSimulate/ToggleVideoRun 仿真及流运行状态切换
//   - 通过互斥队列执行 UI 动作，并在 InputRoutine 中按采样频率周期下发驱动映射
// ============================================================================
#include "app/App.h"
#include "ui/editors/LogicEditor.h"
#include "ui/editors/VideoEditor.h"
#include "ui/panels/RuntimePanel.h"
#include "app/ConfigManagers.h"
#include "runtime/bus/RobotStateView.h"
#include "runtime/comm/DriveRuntime.h"
#include "platform/FileService.h"
#include "platform/RecentFileService.h"
#include "plugin/PluginManager.h"
#include "ui/panels/SidebarPanel.h"
#include "ui/panels/PluginDetailPanel.h"
#include "ui/panels/MonitorWallPanel.h"
#include "ui/panels/SettingsPanel.h"
#include "ui/panels/TerminalPanel.h"
#include "Walnut\Application.h"
#include "core/NotificationBus.h"
#include "model/ProjectModel.h"
#include "model/StreamModel.h"
#include "model/VideoGraphModel.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/input/DeviceRegistry.h"
#include "runtime/input/InputRuntime.h"
#include "runtime/bus/TelemetryStore.h"
#include "runtime/video/VideoRuntime.h"
#include "ui/common/Style.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <thread>

// ----------------------------------------------------------------------------
// 内部路径与流签名辅助
// ----------------------------------------------------------------------------
namespace
{
    // 将 UTF-8 路径转为规范化小写宽字符串以便进行不区分大小写的比较
    std::wstring NormalizePathForCompare(const std::string& path)
    {
        std::error_code ec;
        const std::filesystem::path q = std::filesystem::u8path(path);
        std::filesystem::path abs = std::filesystem::weakly_canonical(q, ec);
        // 目标路径不存在时降级为绝对路径并做词法归一化
        if (ec)
            abs = std::filesystem::absolute(q, ec).lexically_normal();
        std::wstring w = abs.wstring();
        for (auto& c : w)
            c = (wchar_t)std::towlower(c);
        return w;
    }
    // 判断两条 UTF-8 路径是否指向同一底层文件
    bool SamePath(const std::string& a, const std::string& b)
    {
        if (a.empty() || b.empty())
            return false;
        std::error_code ec;
        if (std::filesystem::equivalent(std::filesystem::u8path(a), std::filesystem::u8path(b), ec) && !ec)
            return true;
        return NormalizePathForCompare(a) == NormalizePathForCompare(b);
    }
    inline std::string PathToUtf8(const std::filesystem::path& p) { return FileService::PathToUtf8(p); }
    // 序列化视频图引用到的各路流关键配置作为热重载变更指纹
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

// ----------------------------------------------------------------------------
// 工程视频图与流配置同步
// ----------------------------------------------------------------------------
bool Robot_UI_Layer::IsProjectVideoPath(const std::string& path) const
{
    return !m_VideoGraphPath.empty() && SamePath(path, m_VideoGraphPath);
}

// 优先从打开中的视频编辑器或磁盘文件重新加载工程级 VideoGraph
bool Robot_UI_Layer::RefreshVideoGraphFromSource()
{
    for (auto& v : m_VideoEditors)
    {
        if (!v || !v->IsOpen() || v->Path().empty())
            continue;
        if (!IsProjectVideoPath(v->Path()))
            continue;
        m_VideoGraph = v->Graph();
        // 若对应 .video 存在未保存修改则先尝试落盘，失败时仍按内存内容运行
        if (v->IsDirty() && !v->SaveNow())
            WL_WARN_TAG("VIDEO", "编辑器里的 .video 保存失败，按内存内容运行: {}", v->Path());
        WL_INFO_TAG("APP", "视频图以打开中的编辑器为准: {} 节点 / {} 连线",
            (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
        return true;
    }
    if (m_VideoGraphPath.empty())
        return false;
    std::vector<std::string> errors;
    VideoGraph fresh;
    if (!fresh.LoadFile(m_VideoGraphPath, &errors))
    {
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

// 解析指定视频流名称对应的 .stream 文件绝对路径
std::string Robot_UI_Layer::VideoStreamFileFor(const std::string& name) const
{
    if (name.empty())
        return {};
    // 优先从 ProjectModel 映射表中查找流文件路径，否则回退到同目录同名文件
    if (!m_NewProjectPath.empty())
    {
        const project::Model& pm = m_WorkspaceModel.Project();
        for (const auto& se : pm.Streams())
            if (se.name == name && !se.streamFile.empty())
                return PathToUtf8(std::filesystem::u8path(pm.Dir()) /
                    std::filesystem::u8path(se.streamFile));
    }
    if (m_VideoGraphPath.empty())
        return {};
    return PathToUtf8(std::filesystem::u8path(m_VideoGraphPath).parent_path() /
        std::filesystem::u8path(name + ".stream"));
}

// 按当前 VideoGraph 引用的流节点从磁盘刷新 LiveStream 缓存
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
        // 单路 .stream 加载失败时沿用工程打开时的缓存避免中断整体流程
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

// 响应工程 .video 保存事件并在拓扑变化时热重启运行中的视频管线
void Robot_UI_Layer::OnVideoDocumentSaved(const std::string& path)
{
    if (!IsProjectVideoPath(path))
        return;
    const bool wasRunning = IsVideoGraphRunning();
    const std::string running = wasRunning ? m_RunningVideoGraph : std::string();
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
        return;
    StopVideoGraph();
    WL_INFO_TAG("VIDEO", "视频图已改变，旧管线已停（{} 节点 / {} 连线）",
        (int)m_VideoGraph.nodes.size(), (int)m_VideoGraph.links.size());
    StartVideoGraph();
}

// 响应 .stream 保存事件，仅在流参数指纹变化且非预览模式时重启管线
void Robot_UI_Layer::OnStreamDocumentSaved(const std::string& path)
{
    if (m_VideoGraph.Empty())
        return;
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
        return;
    // 预览模式下忽略在线管线重启以避免干扰本地调试状态
    if (m_Runtime.IsPreview())
    {
        WL_INFO_TAG("APP", "视频图 .stream 已更新（预览模式不重启管线）");
        return;
    }
    StopVideoGraph();
    WL_INFO_TAG("VIDEO", "视频图 .stream 已改变，按新参数重启");
    StartVideoGraph();
}

// ----------------------------------------------------------------------------
// 视频图管线启停控制
// ----------------------------------------------------------------------------
// 刷新视频图与流配置并启动工程级 VideoRuntime 管线
void Robot_UI_Layer::StartVideoGraph()
{
    RefreshVideoGraphFromSource();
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

// 停止旧管线并用给定的图和流配置重建并启动 VideoRuntime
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
    // 记录当前运行的图文本与流指纹供后续保存时做增量变更比对
    m_RunningVideoGraph = graph.ToText();
    m_RunningVideoStreams = StreamsSignature(graph, streams);
    return true;
}

// 清空运行态指纹并停止且释放 VideoRuntime 实例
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

// ----------------------------------------------------------------------------
// 运行状态查询与 UI 动作调度
// ----------------------------------------------------------------------------
// 检查全局或任一打开的逻辑图与视频编辑器是否处于预览模拟状态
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

// 判断是否处于真实联机或工程级视频图运行状态并排除所有预览模式
bool Robot_UI_Layer::IsFlowRunning() const
{
    if (m_Runtime.IsPreview())
        return false;
    for (const auto& v : m_VideoEditors)
        if (v && v->IsOpen() && v->IsPreviewRunning())
            return false;
    return (m_RuntimePanel && m_RuntimePanel->IsConnected()) || IsVideoGraphRunning();
}

// 从任意线程向 UI 动作队列投递指令并限制队列上限为 64
void Robot_UI_Layer::ExecuteUiAction(int action)
{
    std::lock_guard<std::mutex> lock(m_PendingUiActionsMutex);
    if (m_PendingUiActions.size() < 64)
        m_PendingUiActions.push_back(action);
}

// 在主线程消费待处理的 UI 动作队列并分发到对应面板或运行时控制
void Robot_UI_Layer::ProcessPendingUiActions()
{
    std::vector<int> pending;
    // 在锁内交换队列以缩短持锁时间并避免执行动作时发生死锁
    {
        std::lock_guard<std::mutex> lock(m_PendingUiActionsMutex);
        if (m_PendingUiActions.empty())
            return;
        pending.swap(m_PendingUiActions);
    }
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
        case UiActionId::Explorer:      if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Explorer); break;
        case UiActionId::Extensions:    if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Extensions); break;
        case UiActionId::RobotStatus:   if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::RobotStatus); break;
        case UiActionId::Windows:       if (m_Sidebar) m_Sidebar->ShowView(Sidebar::View::Windows); break;
        case UiActionId::Terminal:         m_Windows.Toggle("terminal"); break;
        case UiActionId::MonitorWallPanel: m_Windows.Toggle("monitor_wall"); break;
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
}

// ----------------------------------------------------------------------------
// 联机与预览模式切换
// ----------------------------------------------------------------------------
// 在真实联机运行与停止状态间切换，启动前先清理所有预览状态
void Robot_UI_Layer::ToggleVideoRun()
{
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
        // 停止联机后立即应用运行期间挂起的文档变更
        ApplyPendingDocumentChanges();
        return;
    }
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

// 切换工作区级本地预览模式，启动前先断开真实联机并关闭工程视频图
void Robot_UI_Layer::ToggleSimulate()
{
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
    m_Runtime.StartPreview(this);
    StartVideoGraph();
    for (auto& g : m_GraphFiles)
        if (g && g->IsOpen() && !g->IsSimulating())
        {
            g->ToggleSimulate();
            // 仅当 RuntimePanel 未能接管预览时才由逻辑图开启驱动本地预览
            g->SetDrivePreview(!started);
        }
    bool anyPreview = false;
    for (const auto& n : drive::RunningNames())
        if (drive::IsPreviewNamed(n)) { anyPreview = true; break; }
    // 再次核对各子系统实际预览状态，若均未启动成功则回退为停止态
    if (started || IsVideoGraphRunning() || anyPreview ||
        (m_RuntimePanel && m_RuntimePanel->IsPreviewing()))
        m_Runtime.StartPreview(this);
    else
        m_Runtime.Stop();
    WL_INFO_TAG("APP", "本地预览已启动（工作区级，不发送数据），globalMode={}", RuntimeManager::GlobalMode());
}

// ----------------------------------------------------------------------------
// 高频输入采集线程主循环
// ----------------------------------------------------------------------------
// 后台线程主循环，按设定发送频率将输入设备状态映射并写入驱动通道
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
                // 启用正弦波测试注入时跳过真实输入映射以避免通道写冲突
                if (!m_DriveSineInjection)
                {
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
                // 发送频率不低于 200Hz 时改用 YieldProcessor 自旋等待以保证定时精度
                if (freqHz >= 200)
                    while (std::chrono::steady_clock::now() < target) YieldProcessor();
                else
                    std::this_thread::sleep_for(remain);
            }
        }
        // 捕获循环内异常并休眠 100ms 退避，防止后台线程退出或高频刷日志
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
