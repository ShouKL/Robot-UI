#pragma once
// ==========================================================================
// RuntimePanel.h — 运行状态面板（新写，替代旧 RobotStatus 面板）
// --------------------------------------------------------------------------
// 功能对照旧面板：
// 连接      —— 显示当前链路的传输方式/目标，Connect / Disconnect
// 发送控制  —— 每条发送帧：命令字、字段数、字节数、是否发送（勾选）
// 传感器    —— 接收帧解析出来的值（键 = 帧名.字段名）
// 图变量    —— 图上 visible 的全局变量当前值
// 数据来源是新的驱动线程（drive::Start / GetStats / GetReceivedValues /
// GetGlobalValues），不再经过旧的管理器。
// ==========================================================================
#include <map>
#include <cstdint>
#include "..\..\model\Project.h"
#include "..\..\runtime\GraphInput.h"
#include <functional>
#include <future>
#include <memory>
#include <map>
#include <memory>
#include <string>
#include <vector>
class RobotStateView;
class LiveStreamManager;
class WorkspaceModel;

class RuntimePanel
{
public:
    // 读清单 + 活动链路，填充发送帧/接收帧/变量/端点
    void LoadProject(const std::string& rbtPath);
    // 提前在后台解析好的图包，LoadProject 只做 UI 侧应用
    void SetPreloadedBundles(const std::string& rbtPath,
        std::map<std::string, project::GraphBundle> bundles);
    void DrawContent();
    void SetPreloadedInputs(const std::string& rbtPath,
        std::map<std::string, std::map<std::string, input::GraphInput>> inputs);
    void PublishChannels();
    void SetReloadRequest(std::function<void()> fn) { m_OnReloadRequest = std::move(fn); }
    void SetInputReloadedCallback(std::function<void(const std::string&)> fn) { m_OnInputReloaded = std::move(fn); }
    void MarkProjectStale() { m_ProjectStale = true; }
    void TickDocumentReloads();
    bool ReloadProtocol(const std::string& path);
    bool ReloadInput(const std::string& path);
    bool ReloadLogic(const std::string& path);
    // 工程加载时声明所有“可能存在”的通道（与是否订阅无关）
    void DeclareProjectChannels(const std::string& onlyPrefix = {});
    // 工作区级 Preview：不依赖是否有 .logic/.video 编辑器窗口
    bool StartPreview();
    void StopPreview();
    bool IsPreviewing() const;
    void SetRobotState(RobotStateView* state) { m_RobotState = state; }
    void SetLiveStreamManager(LiveStreamManager* mgr) { m_LiveStreamMgr = mgr; }
    void SetWorkspaceModel(WorkspaceModel* model) { m_WorkspaceModel = model; }
    // 真实链路停止后通知宿主（用于应用 Live 期间挂起的保存）
    void SetOnRuntimeStopped(std::function<void()> cb) { m_OnRuntimeStopped = std::move(cb); }
    // 面板正在展示的链路（统计/策略/收发都按它取）
    std::string CurPipeline() const;
    // 重载后按名字把原来在跑的链路重新连上（新工程里找不到就跳过）
    void ReconnectNames(const std::vector<std::string>& names);
    std::string m_CurrentPipeline;            // 嵌进侧栏
    // 标题栏“运行整个流程”用，和 RobotStatus 的 Connect/Disconnect 同一套
    void Connect();
    void Disconnect();
    bool IsConnected() const;
    // 当前链路的发送频率（来自工程 bundle）
    int  SendFreqHz() const;
private:
    void DrawWritableControls();
    void DrawDiagnostics();
    void DrawEvents();
    void AddEvent(const std::string& text, int severity = 0);
    void DrawConnections();
    void DrawSendControl();
    void DrawSensor();
    void DrawGraphVariables();
    void DrawInputs();
    void DrawResources();
    void DrawStreams();
    std::string Endpoint() const;          // udp/tcp: host:port；serial: COM
    // 协议文件可能在编辑器里改过而运行面板还持有旧 bundle：连接前从磁盘重读
    bool RefreshProjectBundles();
    void RestartIfRunning();
    std::string              m_ProjectPath;
    std::shared_ptr<class RuntimeDirWatcher> m_Watcher;
    int                      m_PendingEvalPolicy = 0;  // 未连接时先记住，Connect 时应用
    project::GraphBundle     m_Bundle;
    // 工程里的全部链路（1 graph ↔ 1 gamepad）；运行面板按行显示，各自 Start/Stop
    std::vector<project::GraphBundle> m_Pipelines;
    std::string m_PreloadedPath;
    std::map<std::string, project::GraphBundle> m_PreloadedBundles;
    struct InputReloadData { project::InputBound bound; input::GraphInput gp; bool ok = false; };
    struct InputReloadJob { std::string path; std::string pendingPath; std::future<InputReloadData> future; };
    std::unique_ptr<InputReloadJob> m_InputReload;
    struct ProtocolReloadData { proto::Model model; bool ok = false; };
    struct ProtocolReloadJob { std::string path; std::string pendingPath; std::future<ProtocolReloadData> future; };
    std::unique_ptr<ProtocolReloadJob> m_ProtocolReload;
    bool QueueProtocolReload(const std::string& path);
    bool ApplyProtocolModel(const std::string& path, proto::Model pm);
    struct LogicReloadData { project::GraphBundle bundle; bool ok = false; };
    struct LogicReloadJob { std::string path; std::string pendingPath; std::future<LogicReloadData> future; };
    std::unique_ptr<LogicReloadJob> m_LogicReload;
    bool QueueLogicReload(const std::string& path);
    bool ApplyLogicBundle(const std::string& path, project::GraphBundle bundle);
    std::function<void(const std::string&)> m_OnInputReloaded;
    std::map<std::string, std::map<std::string, input::GraphInput>> m_PreloadedInputs;
    bool                     m_Loaded = false;
    bool                     m_ProjectStale = false;
    std::string              m_ProjectName;
    std::string              m_GraphName;
    std::string              m_VideoFile;
    std::vector<project::StreamEntry> m_Streams;
    std::map<std::string, bool> m_FrameOpen;
    // 插件协议数据流：上一次发布的字段值 / 可写字段的写入序号基线。
    std::map<std::string, double> m_ProtocolLastValues;
    std::map<std::string, std::string> m_ProtocolLastText;
    std::map<std::string, uint64_t> m_ProtocolWritableSeq;
    RobotStateView*           m_RobotState = nullptr;
    LiveStreamManager*        m_LiveStreamMgr = nullptr;
    WorkspaceModel*           m_WorkspaceModel = nullptr;
    std::function<void()>     m_OnRuntimeStopped;
    std::function<void()>     m_OnReloadRequest;
    std::vector<std::string> m_Diagnostics;
    struct UiEvent
    {
        double time = 0.0;
        int severity = 0;   // 0=info, 1=warn, 2=error
        std::string text;
    };
    std::vector<UiEvent> m_Events;
    std::map<std::string, int> m_LastLinkStates;
    std::map<std::string, long long> m_LastLinkErrors;
    bool                     m_EStopConfirm = false;
    // 运行指标（每条当前链路的瞬时速率）
    double                   m_MetricsTime = 0.0;
    std::string              m_MetricsLink;
    long long                m_LastFrames = 0;
    long long                m_LastRecv = 0;
    long long                m_LastErrors = 0;
    long long                m_LastEvals = 0;
    long long                m_LastTxBytes = 0;
    long long                m_LastRxBytes = 0;
    std::vector<char>        m_FrameEnabled;   // 与 m_Bundle.frames 对齐
    std::vector<std::string> m_RegisteredConsumers;   // 本次装载注册过的设备消费者（重载时逐个注销）
    std::vector<std::vector<int>> m_FrameEnabledByProto;   // 多协议：每个协议各自的帧开关
};
