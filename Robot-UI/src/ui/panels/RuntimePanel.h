// ============================================================================
// File   : Robot-UI/src/ui/panels/RuntimePanel.h
// Module : UI / Panels
// Brief  : 声明 RuntimePanel 类及其运行控制、热重载任务与状态数据成员
// Details:
//   - 声明 RuntimePanel 的工程加载、预览连接、通道发布及热重载公开接口
//   - 定义 InputReloadJob、ProtocolReloadJob、LogicReloadJob 与 UiEvent 结构
//   - 持有 GraphBundle、RuntimeDirWatcher 及外部状态与流管理器指针
// ============================================================================
#pragma once

#include <cstdint>
#include "model/ProjectModel.h"
#include "runtime/input/GraphInput.h"
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <vector>
class RobotStateView;
class LiveStreamManager;
class WorkspaceModel;

// 运行时控制面板，负责项目加载、文档热重载、通信控制与界面绘制
class RuntimePanel
{
public:

    // ----------------------------------------------------------------------------
    // 公开控制与重载接口
    // ----------------------------------------------------------------------------
    // 从指定 rbtPath 加载项目配置与管线资源
    void LoadProject(const std::string& rbtPath);
    // 预先设置各路径对应的 GraphBundle 缓存映射
    void SetPreloadedBundles(const std::string& rbtPath,
        std::map<std::string, project::GraphBundle> bundles);
    // 绘制运行时面板主体界面并处理用户交互
    void DrawContent();
    // 预先设置按路径与名称索引的 GraphInput 缓存映射
    void SetPreloadedInputs(const std::string& rbtPath,
        std::map<std::string, std::map<std::string, input::GraphInput>> inputs);
    // 发布当前项目的运行时数据通道
    void PublishChannels();
    void SetReloadRequest(std::function<void()> fn) { m_OnReloadRequest = std::move(fn); }
    void SetInputReloadedCallback(std::function<void(const std::string&)> fn) { m_OnInputReloaded = std::move(fn); }
    void MarkProjectStale() { m_ProjectStale = true; }
    // 轮询并应用已完成的输入、协议与逻辑文档异步重载结果
    void TickDocumentReloads();
    // 重新加载指定路径的协议定义文件
    bool ReloadProtocol(const std::string& path);
    // 重新加载指定路径的输入配置文件
    bool ReloadInput(const std::string& path);
    // 重新加载指定路径的逻辑图文件
    bool ReloadLogic(const std::string& path);
    // 声明项目数据通道，支持通过 onlyPrefix 过滤目标前缀
    void DeclareProjectChannels(const std::string& onlyPrefix = {});
    // 启动预览模式并返回是否成功启动
    bool StartPreview();
    // 停止当前运行的预览模式
    void StopPreview();
    bool IsPreviewing() const;
    void SetRobotState(RobotStateView* state) { m_RobotState = state; }
    void SetLiveStreamManager(LiveStreamManager* mgr) { m_LiveStreamMgr = mgr; }
    void SetWorkspaceModel(WorkspaceModel* model) { m_WorkspaceModel = model; }
    void SetOnRuntimeStopped(std::function<void()> cb) { m_OnRuntimeStopped = std::move(cb); }
    std::string CurPipeline() const;
    // 按名称列表重连指定的通信链路
    void ReconnectNames(const std::vector<std::string>& names);
    std::string m_CurrentPipeline;
    // 建立当前选定管线的通信连接
    void Connect();
    // 断开当前活动的通信连接
    void Disconnect();
    bool IsConnected() const;
    int  SendFreqHz() const;
private:

    // ----------------------------------------------------------------------------
    // 私有子面板绘制与内部调度
    // ----------------------------------------------------------------------------
    void DrawWritableControls();
    void DrawDiagnostics();
    void DrawEvents();
    // 记录一条带严重级别的运行时界面事件日志
    void AddEvent(const std::string& text, int severity = 0);
    void DrawConnections();
    void DrawSendControl();
    void DrawSensor();
    void DrawGraphVariables();
    void DrawInputs();
    void DrawResources();
    void DrawStreams();
    std::string Endpoint() const;
    // 刷新项目关联的 GraphBundle 数据并更新管线状态
    bool RefreshProjectBundles();
    // 若运行时正在运行则执行重启以应用最新变更
    void RestartIfRunning();

    // ----------------------------------------------------------------------------
    // 工程配置与异步热重载任务
    // ----------------------------------------------------------------------------
    std::string              m_ProjectPath;
    std::shared_ptr<class RuntimeDirWatcher> m_Watcher;
    int                      m_PendingEvalPolicy = 0;
    project::GraphBundle     m_Bundle;
    std::vector<project::GraphBundle> m_Pipelines;
    std::string m_PreloadedPath;
    std::map<std::string, project::GraphBundle> m_PreloadedBundles;
    // 异步输入重载任务的输出结果，包含绑定配置、图输入与成功标志
    struct InputReloadData { project::InputBound bound; input::GraphInput gp; bool ok = false; };
    // 异步输入重载作业句柄，追踪当前路径、待处理路径与 future
    struct InputReloadJob { std::string path; std::string pendingPath; std::future<InputReloadData> future; };
    std::unique_ptr<InputReloadJob> m_InputReload;
    // 异步协议重载任务的输出结果，包含 proto::Model 与协议类型
    struct ProtocolReloadData { proto::Model model; std::string type = "raw"; bool ok = false; };
    // 异步协议重载作业句柄，追踪当前路径、待处理路径与 future
    struct ProtocolReloadJob { std::string path; std::string pendingPath; std::future<ProtocolReloadData> future; };
    std::unique_ptr<ProtocolReloadJob> m_ProtocolReload;
    // 将指定路径的协议重载任务加入异步队列
    bool QueueProtocolReload(const std::string& path);
    // 将加载完成的 proto::Model 与协议类型应用到当前面板
    bool ApplyProtocolModel(const std::string& path, proto::Model pm, const std::string& protocolType);
    // 异步逻辑重载任务的输出结果，包含 GraphBundle 与成功标志
    struct LogicReloadData { project::GraphBundle bundle; bool ok = false; };
    // 异步逻辑重载作业句柄，追踪当前路径、待处理路径与 future
    struct LogicReloadJob { std::string path; std::string pendingPath; std::future<LogicReloadData> future; };
    std::unique_ptr<LogicReloadJob> m_LogicReload;
    // 将指定路径的逻辑图重载任务加入异步队列
    bool QueueLogicReload(const std::string& path);
    // 将加载完成的 GraphBundle 应用到当前面板
    bool ApplyLogicBundle(const std::string& path, project::GraphBundle bundle);
    std::function<void(const std::string&)> m_OnInputReloaded;
    std::map<std::string, std::map<std::string, input::GraphInput>> m_PreloadedInputs;

    // ----------------------------------------------------------------------------
    // 运行时状态与交互事件缓存
    // ----------------------------------------------------------------------------
    bool                     m_Loaded = false;
    bool                     m_ProjectStale = false;
    std::string              m_ProjectName;
    std::string              m_GraphName;
    std::string              m_VideoFile;
    std::vector<project::StreamEntry> m_Streams;
    std::map<std::string, bool> m_FrameOpen;
    std::map<std::string, double> m_ProtocolLastValues;
    std::map<std::string, std::string> m_ProtocolLastText;
    std::map<std::string, uint64_t> m_ProtocolWritableSeq;
    RobotStateView*           m_RobotState = nullptr;
    LiveStreamManager*        m_LiveStreamMgr = nullptr;
    WorkspaceModel*           m_WorkspaceModel = nullptr;
    std::function<void()>     m_OnRuntimeStopped;
    std::function<void()>     m_OnReloadRequest;
    std::vector<std::string> m_Diagnostics;
    // 面板内部界面事件条目，记录时间戳、严重级别与文本内容
    struct UiEvent
    {
        double time = 0.0;
        int severity = 0;
        std::string text;
    };
    std::vector<UiEvent> m_Events;
    std::map<std::string, int> m_LastLinkStates;
    std::map<std::string, long long> m_LastLinkErrors;
    bool                     m_EStopConfirm = false;
    std::vector<char>        m_FrameEnabled;
    std::vector<std::string> m_RegisteredConsumers;
    std::vector<std::vector<int>> m_FrameEnabledByProto;
};
