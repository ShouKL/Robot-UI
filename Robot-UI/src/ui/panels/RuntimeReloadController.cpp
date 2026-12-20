// ============================================================================
// File   : Robot-UI/src/ui/panels/RuntimeReloadController.cpp
// Module : UI / Panels
// Brief  : 实现 RuntimePanel 工程装载、管线校验及异步热重载逻辑
// Details:
//   - LoadProject 与 RefreshProjectBundles 装载校验管线并初始化输入
//   - QueueLogicReload、ApplyLogicBundle 与 ReloadLogic 热重载逻辑图
//   - ReloadProtocol、ReloadInput 与 TickDocumentReloads 轮询更新
// ============================================================================
#include "ui/panels/RuntimePanel.h"
#include "core/StringUtil.h"
#include "ui/panels/RuntimePanelInternal.h"
#include "model/WorkspaceModel.h"
#include "platform/DirectoryWatcher.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "runtime/input/DeviceRegistry.h"
#include "runtime/input/InputRuntime.h"
#include "Walnut/Core/Log.h"

#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>

namespace fs = std::filesystem;
using namespace runtimepanel_internal;

void RuntimePanel::SetPreloadedInputs(const std::string& rbtPath,
    std::map<std::string, std::map<std::string, input::GraphInput>> inputs)
{
    if (m_PreloadedPath != rbtPath)
        m_PreloadedPath = rbtPath;
    m_PreloadedInputs = std::move(inputs);
}

void RuntimePanel::SetPreloadedBundles(const std::string& rbtPath,
     std::map<std::string, project::GraphBundle> bundles)
 {
     m_PreloadedPath = rbtPath;
     m_PreloadedBundles = std::move(bundles);
 }

// ----------------------------------------------------------------------------
// 工程装载与运行时初始化
// ----------------------------------------------------------------------------
// 装载指定工程文件并初始化目录监听、管线集合、通道声明与输入设备注册
void RuntimePanel::LoadProject(const std::string& rbtPath)
{
    channels::ChannelHub::Get().RemovePrefix("system/");
    m_ProjectPath = rbtPath;
    if (!m_Watcher)
        m_Watcher = std::make_shared<RuntimeDirWatcher>();
    m_Watcher->Start(PathToUtf8(fs::u8path(rbtPath).parent_path()));
    m_Bundle = project::GraphBundle{};
    m_Loaded = false;
    m_FrameEnabled.clear();
    m_Diagnostics.clear();
    project::Model fallback;
    const project::Model* source = nullptr;
    // 路径一致时优先复用内存中的 WorkspaceModel，避免重复读盘
    if (m_WorkspaceModel && m_WorkspaceModel->Path() == rbtPath)
        source = &m_WorkspaceModel->Project();
    else
    {
        if (rbtPath.empty() || !fallback.Load(rbtPath))
            return;
        source = &fallback;
    }
    const project::Model& pm = *source;
    m_ProjectName = pm.Name();
    m_VideoFile = pm.VideoFile();
    m_Streams = pm.Streams();
    for (const auto& g : pm.Graphs())
        if (g.name == pm.ActiveGraph())
            m_GraphName = g.name;
    const bool preloaded = m_PreloadedPath == rbtPath && !m_PreloadedBundles.empty();
    if (preloaded)
    {
        const auto it = m_PreloadedBundles.find(pm.ActiveGraph());
        if (it == m_PreloadedBundles.end())
            return;
        m_Bundle = it->second;
    }
    else if (!pm.LoadGraph(pm.ActiveGraph(), m_Bundle))
        return;
    WL_INFO_TAG("RUNTIME", "使用图文件: {}", m_Bundle.graphFile);
    m_Loaded = true;
    m_FrameEnabled.assign(m_Bundle.frames.size(), 1);
    for (size_t i = 0; i < m_Bundle.frames.size(); ++i)
        m_FrameEnabled[i] = m_Bundle.frames[i].enabled ? 1 : 0;
    WL_INFO_TAG("RUNTIME", "运行状态面板装载 '{}'：发送 {} 帧 / 接收 {} 帧",
        m_Bundle.name, (int)m_Bundle.frames.size(), (int)m_Bundle.rxFrames.size());
    {
        for (const auto& c : m_RegisteredConsumers)
            input::DeviceRegistry::Get().Unregister(c);
        m_RegisteredConsumers.clear();
        std::vector<project::GraphBundle>& all = m_Pipelines;
        all.clear();
        all.push_back(m_Bundle);
        for (const auto& g : pm.Graphs())
        {
            if (g.name == pm.ActiveGraph())
                continue;
            if (preloaded)
            {
                const auto pit = m_PreloadedBundles.find(g.name);
                if (pit != m_PreloadedBundles.end())
                    all.push_back(pit->second);
                continue;
            }
            project::GraphBundle b;
            if (pm.LoadGraph(g.name, b))
                all.push_back(std::move(b));
        }
        std::vector<std::string> verrs, vwarns;
        m_PreloadedPath.clear();
        m_PreloadedBundles.clear();
        project::ValidatePipelines(all, verrs, vwarns);
        channels::ChannelHub::Get().RemovePrefix(SystemRoot(m_Bundle) + "/");
        DeclareProjectChannels();
        m_Diagnostics.clear();
        for (const auto& e : m_Bundle.errors)   m_Diagnostics.push_back("[E] " + e);
        for (const auto& w : m_Bundle.warnings) m_Diagnostics.push_back("[W] " + w);
        for (const auto& e : verrs)  m_Diagnostics.push_back("[E] " + e);
        for (const auto& w : vwarns) m_Diagnostics.push_back("[W] " + w);
        for (const auto& e : verrs)  WL_ERROR_TAG("INPUT", "{}", e);
        for (const auto& w : vwarns) WL_WARN_TAG("INPUT", "{}", w);
        for (const auto& b : all)
        {
            if (!b.inputs.empty())
            {
                for (const auto& ib : b.inputs)
                {
                    input::PadSource s2;
                    s2.kind = ib.source.kind;
                    s2.index = ib.source.index;
                    m_RegisteredConsumers.push_back(b.name + "/" + ib.name);
                    input::DeviceRegistry::Get().Register(s2, b.name + "/" + ib.name);
                }
            }
        }
        input::DeviceRegistry::Get().LogSharingPlan();
        // 重建管线输入前先清空 InputRuntime 旧状态并逐一重新编译注入
        input::InputRuntime::Get().Reset();
        for (const auto& b : all)
        {
            if (!b.inputs.empty())
            {
                int total = 0;
                for (const auto& ib : b.inputs)
                {
                    input::GraphInput gp2;
                    bool pre = false;
                    const auto pit = m_PreloadedInputs.find(b.name);
                    if (pit != m_PreloadedInputs.end())
                    {
                        const auto iit = pit->second.find(ib.name);
                        if (iit != pit->second.end()) { gp2 = iit->second; pre = true; }
                    }
                    std::vector<std::string> ferrs;
                    if (!pre)
                    {
                        gp2.Compile(ib.axes, ib.buttons, ferrs, ib.physical, ib.name,
                            ib.inputType == "custom" ? ib.templateName : ib.inputType,
                            ib.inputType == "custom");
                    }
                    for (const auto& fe : ferrs)
                        WL_ERROR_TAG("INPUT", "链路 {} 输入 {}: {}", b.name, ib.name, fe);
                    input::PadSource s2;
                    s2.kind = ib.source.kind;
                    s2.index = ib.source.index;
                    total += (int)gp2.Count();
                    input::InputRuntime::Get().Add(b.name, ib.name, s2, std::move(gp2));
                }
                WL_INFO_TAG("INPUT", "链路 {}: {} 份输入 / {} 个字段已编译",
                    b.name, (int)b.inputs.size(), total);
            }
        }
        // 检测到 ROBOTUI_DRIVE_ALL 环境变量时自动启动全部链路驱动
        if (std::getenv("ROBOTUI_DRIVE_ALL"))
        {
            for (const auto& p : m_Pipelines)
            {
                const std::string ep = (p.transport == "serial")
                    ? p.comPort
                    : (p.host + ":" + std::to_string(p.remotePort));
                if (drive::StartNamed(p.name, p, ep))
                    WL_INFO_TAG("RUNTIME", "[auto] 已启动 '{}' -> {}", p.name, ep);
            }
        }
    }
}

// ----------------------------------------------------------------------------
// 图与协议异步热重载
// ----------------------------------------------------------------------------
// 发起逻辑图文件的异步后台加载任务，若已有任务在途则合并覆盖挂起路径
bool RuntimePanel::QueueLogicReload(const std::string& path)
{
    // 在途期间仅保留最新 pendingPath，防止高频保存引发并发解析冲突
    if (m_LogicReload)
    {
        m_LogicReload->pendingPath = path;
        return true;
    }
    auto job = std::make_unique<LogicReloadJob>();
    job->path = path;
    job->future = std::async(std::launch::async, [path]() {
        LogicReloadData data;
        std::vector<std::string> errs;
        data.ok = project::LoadGraphFile(path, data.bundle, errs);
        return data;
    });
    m_LogicReload = std::move(job);
    return true;
}

// 将异步加载完成的图节点与全局变量增量同步至匹配管线并刷新图通道
bool RuntimePanel::ApplyLogicBundle(const std::string& path, project::GraphBundle fresh)
{
    const auto applyStart = std::chrono::steady_clock::now();
    const std::string file = PathToUtf8(fs::u8path(path).filename());
    bool any = false;
    for (auto& p : m_Pipelines)
    {
        // 通过 UTF-8 文件名而非完整路径匹配管线，兼容相对或等价路径引用
        if (PathToUtf8(fs::u8path(p.graphFile).filename()) != file)
            continue;
        p.nodes = fresh.nodes;
        p.links = fresh.links;
        p.globals = fresh.globals;
        p.errors = fresh.errors;
        p.warnings = fresh.warnings;
        any = true;
    }
    if (!m_Pipelines.empty())
    {
        m_Bundle.nodes = m_Pipelines.front().nodes;
        m_Bundle.links = m_Pipelines.front().links;
        m_Bundle.globals = m_Pipelines.front().globals;
    }
    if (!any)
        return false;
    DeclareProjectChannels(SystemRoot(m_Bundle) + "/graph/");
    WL_INFO_TAG("RUNTIME", "图增量更新: {} ({} ms)", file,
        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - applyStart).count());
    return true;
}

bool RuntimePanel::ReloadLogic(const std::string& path)
{
    return QueueLogicReload(path);
}

// 异步解析协议配置文件并提取协议类型，在途期间仅记录最新挂起路径
bool RuntimePanel::QueueProtocolReload(const std::string& path)
{
    if (m_ProtocolReload)
    {
        m_ProtocolReload->pendingPath = path;
        return true;
    }
    auto job = std::make_unique<ProtocolReloadJob>();
    job->path = path;
    job->future = std::async(std::launch::async, [path]() {
        ProtocolReloadData data;
        data.ok = data.model.Load(path);
        // 单独解析 YAML 的 type 字段，缺失或异常时统一回退为 raw 协议
        try
        {
            std::ifstream ifs(fs::u8path(path), std::ios::binary);
            if (ifs.is_open())
            {
                const YAML::Node root = YAML::Load(ifs);
                if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
                {
                    const std::string t = root["type"].as<std::string>();
                    const std::string lower = rui::ToLower(t);
                    data.type = (lower.empty() || lower == "raw") ? "raw" : t;
                }
            }
        }
        catch (const std::exception& e)
        {
            WL_WARN_TAG("RUNTIME", "Protocol reload parse failed ({}): {}", path, e.what());
        }
        return data;
    });
    m_ProtocolReload = std::move(job);
    return true;
}

// 将重载后的协议模型应用到匹配管线及主配置并刷新运行时参数与通道
bool RuntimePanel::ApplyProtocolModel(const std::string& path, proto::Model pm, const std::string& protocolType)
{
    const auto applyStart = std::chrono::steady_clock::now();
    const std::string file = PathToUtf8(fs::u8path(path).filename());
    std::string ns;
    const proto::LinkConfig& link = pm.Link();
    auto apply = [&](std::vector<project::ProtocolBound>& protocols, bool configureRuntime)
    {
        bool any = false;
        for (auto& pb : protocols)
        {
            if (PathToUtf8(fs::u8path(pb.file).filename()) != file)
                continue;
            if (!pb.key.empty()) ns = pb.key;
            pb.type = protocolType.empty() ? "raw" : protocolType;
            pb.transport = link.transport;
            pb.host = link.host;
            pb.remotePort = link.remotePort;
            pb.localPort = link.localPort;
            pb.sendFreqHz = link.sendFreqHz;
            pb.retryCount = link.retryCount;
            pb.connectRetry = link.connectRetry;
            pb.sendRetry = link.sendRetry;
            pb.comPort = link.comPort;
            pb.baudRate = link.baudRate;
            pb.dataBits = link.dataBits;
            pb.stopBits = link.stopBits;
            pb.parity = link.parity;
            pb.frames.clear();
            pb.rxFrames.clear();
            // raw 协议按 RX/TX 分类帧列表，非 raw 协议则加载宿主字段并配置运行时
            if (pb.type == "raw")
            {
                pb.profile = hostprofile::Profile{};
                for (const auto& f : pm.Frames())
                {
                    if (f.dir == "RX") pb.rxFrames.push_back(f);
                    else pb.frames.push_back(f);
                }
            }
            else
            {
                pb.profile = hostprofile::Profile{};
                std::string profileError;
                if (!hostprofile::LoadFromProtocol(path, pb.profile, &profileError))
                    WL_WARN_TAG("RUNTIME", "宿主字段加载失败 {}: {}", path, profileError);
                if (configureRuntime)
                {
                    const std::string protoPath = pb.sourcePath.empty() ? path : pb.sourcePath;
                    protocol_runtime::Manager::Get().ConfigureFromProfile(
                        pb.type, protoPath, pb.key, pb.profile);
                }
            }
            any = true;
        }
        return any;
    };
    bool any = false;
    for (auto& p : m_Pipelines)
        any = apply(p.protocols, true) || any;
    // 仅当 m_Pipelines 为空时才由 m_Bundle 配置运行时，避免重复注册
    any = apply(m_Bundle.protocols, m_Pipelines.empty()) || any;
    if (!m_Pipelines.empty() && !m_Bundle.protocols.empty())
    {
        const auto& front = m_Bundle.protocols.front();
        m_Bundle.protocolType = front.type;
        m_Bundle.transport = front.transport;
        m_Bundle.host = front.host;
        m_Bundle.remotePort = front.remotePort;
        m_Bundle.localPort = front.localPort;
        m_Bundle.sendFreqHz = front.sendFreqHz;
        m_Bundle.retryCount = front.retryCount;
        m_Bundle.connectRetry = front.connectRetry;
        m_Bundle.sendRetry = front.sendRetry;
        m_Bundle.comPort = front.comPort;
        m_Bundle.baudRate = front.baudRate;
        m_Bundle.dataBits = front.dataBits;
        m_Bundle.stopBits = front.stopBits;
        m_Bundle.parity = front.parity;
        m_Bundle.frames = front.frames;
        m_Bundle.rxFrames = front.rxFrames;
        if (!m_Bundle.frames.empty()) m_Bundle.frame = m_Bundle.frames.front();
    }
    if (!any)
        return false;
    m_FrameEnabled.resize(m_Bundle.frames.size(), 1);
    if (ns.empty()) ns = PathToUtf8(fs::u8path(file).stem());
    DeclareProjectChannels(SystemRoot(m_Bundle) + "/protocol/" + ns + "/");
    WL_INFO_TAG("RUNTIME", "协议增量更新: {} ({} ms)", file,
        (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - applyStart).count());
    return true;
}

bool RuntimePanel::ReloadProtocol(const std::string& path)
{
    return QueueProtocolReload(path);
}

// ----------------------------------------------------------------------------
// 输入配置热重载与帧调度
// ----------------------------------------------------------------------------
// 异步加载并编译输入映射文件，若已有重载任务在途则覆盖记录挂起路径
bool RuntimePanel::ReloadInput(const std::string& path)
{
    if (m_InputReload)
    {
        m_InputReload->pendingPath = path;
        return true;
    }
    auto job = std::make_unique<InputReloadJob>();
    job->path = path;
    job->future = std::async(std::launch::async, [path]() {
        InputReloadData data;
        if (!project::LoadInputBound(path, data.bound))
            return data;
        std::vector<std::string> errs;
        data.gp.Compile(data.bound.axes, data.bound.buttons, errs, data.bound.physical,
            data.bound.name,
            data.bound.inputType == "custom" ? data.bound.templateName : data.bound.inputType,
            data.bound.inputType == "custom");
        data.ok = true;
        return data;
    });
    m_InputReload = std::move(job);
    return true;
}

// 每帧轮询异步重载任务完成状态，在主线程安全应用变更并触发挂起队列
void RuntimePanel::TickDocumentReloads()
{
    // 采用零超时轮询 future 避免阻塞主线程，并在完成后顺延调度挂起路径
    if (m_LogicReload &&
        m_LogicReload->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        LogicReloadData data = m_LogicReload->future.get();
        const std::string path = m_LogicReload->path;
        const std::string pending = m_LogicReload->pendingPath;
        m_LogicReload.reset();
        if (data.ok)
            ApplyLogicBundle(path, std::move(data.bundle));
        if (!pending.empty())
            QueueLogicReload(pending);
    }
    if (m_ProtocolReload &&
        m_ProtocolReload->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        ProtocolReloadData data = m_ProtocolReload->future.get();
        const std::string path = m_ProtocolReload->path;
        const std::string pending = m_ProtocolReload->pendingPath;
        m_ProtocolReload.reset();
        if (data.ok)
            ApplyProtocolModel(path, std::move(data.model), data.type);
        if (!pending.empty())
            QueueProtocolReload(pending);
    }
    if (!m_InputReload)
        return;
    if (m_InputReload->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;

    InputReloadData data = m_InputReload->future.get();
    const std::string path = m_InputReload->path;
    const std::string pending = m_InputReload->pendingPath;
    m_InputReload.reset();
    if (!data.ok)
    {
        if (!pending.empty())
            ReloadInput(pending);
        return;
    }

    const std::string file = PathToUtf8(fs::u8path(path).filename());
    const auto inputStart = std::chrono::steady_clock::now();
    bool any = false;
    std::string changedInput;
    for (auto& p : m_Pipelines)
    {
        for (auto& ib : p.inputs)
        {
            if (PathToUtf8(fs::u8path(ib.file).filename()) != file)
                continue;
            const std::string oldName = ib.name;
            const std::string oldFile = ib.file;
            const project::PadSourceSpec oldSrc = ib.source;
            ib = data.bound;
            ib.file = oldFile;
            changedInput = ib.name;
            input::GraphInput gp = data.gp;
            input::PadSource s2;
            s2.kind = ib.source.kind;
            s2.index = ib.source.index;
            // 输入名称或物理源变化时需先注销旧绑定再写入新映射，防止残留监听
            if (oldName != ib.name)
                input::InputRuntime::Get().Remove(p.name, oldName);
            if (!input::InputRuntime::Get().Replace(p.name, ib.name, s2, gp))
                input::InputRuntime::Get().Add(p.name, ib.name, s2, std::move(gp));
            if (oldName != ib.name || oldSrc.kind != ib.source.kind || oldSrc.index != ib.source.index)
            {
                input::DeviceRegistry::Get().Unregister(p.name + "/" + oldName);
                input::DeviceRegistry::Get().Register(s2, p.name + "/" + ib.name);
            }
            any = true;
        }
    }
    if (any)
    {
        if (!m_Pipelines.empty())
            m_Bundle.inputs = m_Pipelines.front().inputs;
        DeclareProjectChannels(SystemRoot(m_Bundle) + "/input/" + changedInput + "/");
        if (m_OnInputReloaded)
            m_OnInputReloaded(path);
        WL_INFO_TAG("RUNTIME", "输入增量更新: {} ({} ms)", file,
            (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - inputStart).count());
    }
    if (!pending.empty())
        ReloadInput(pending);
}

// ----------------------------------------------------------------------------
// 工程配置全量重读
// ----------------------------------------------------------------------------
// 从磁盘重新加载工程文件并全量刷新所有管线及当前活动图包
bool RuntimePanel::RefreshProjectBundles()
{
    if (m_ProjectPath.empty())
        return false;
    project::Model pm;
    if (!pm.Load(m_ProjectPath))
        return false;
    bool any = false;
    for (auto& p : m_Pipelines)
    {
        project::GraphBundle fresh;
        if (pm.LoadGraph(p.name, fresh))
        {
            p = std::move(fresh);
            any = true;
        }
    }
    project::GraphBundle active;
    bool activeOk = pm.LoadGraph(pm.ActiveGraph(), active);
    // 活动图重读失败时回退使用首条管线数据兜底，维持面板可用状态
    if (!activeOk && !m_Pipelines.empty())
    {
        active = m_Pipelines.front();
        activeOk = true;
    }
    if (activeOk)
    {
        m_Bundle = std::move(active);
        m_Loaded = true;
        any = true;
    }
    if (any)
        WL_INFO_TAG("RUNTIME", "协议配置已从磁盘重读（{} 条链路）", (int)m_Pipelines.size());
    return any;
}
