// ==========================================================================
// RuntimePanel.cpp — 运行状态面板：连接、发送控制、传感器、图变量
// ==========================================================================
#include "RuntimePanel.h"
#include "..\..\io\SaveService.h"
#include "..\..\core\NotificationBus.h"
#include "..\..\model\WorkspaceModel.h"
#include "..\..\model\Stream.h"
#include "..\Style.h"
#include "Walnut/Core/Log.h"
#include "..\..\runtime\Driver.h"
#include "..\..\runtime\DeviceRegistry.h"
#include "..\..\runtime\InputRuntime.h"
#include "..\..\runtime\RobotStateView.h"
#include "..\..\runtime\ChannelHub.h"
#include "..\..\runtime\TelemetryStore.h"
#include "..\..\runtime\VideoRuntime.h"
#include "..\..\runtime\ProtocolRuntime.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
namespace fs = std::filesystem;
#include <implot.h>
#include <map>
#include <filesystem>
#include <string>
#include <vector>
#include <atomic>
#include <cwctype>
#include <thread>
#include <windows.h>
// ==========================================================================
// 运行状态面板 —— 版式照旧 RobotStatus 面板：
//   Active Items / 连接（Connect All） / Send Control / Actuator / Sensor / Graph Variables
// 数据换成新驱动线程（drive::*），不再经过旧管理器。
// ==========================================================================
namespace
{
    std::string ProtocolChannelPath(const std::string& id)
    {
        std::string out = id;
        for (char& c : out)
            if (c == '.')
                c = '/';
        return out;
    }

    const char* TransportLabel(const std::string& t)
    {
        if (t == "tcp")    return "TCP";
        if (t == "serial") return "SERIAL";
        return "UDP";
    }
    bool HasEndpoint(const project::GraphBundle& b)
    {
        if (b.transport == "serial")
            return !b.comPort.empty();
        return !b.host.empty() && b.remotePort > 0;
    }
    std::string SystemRoot(const project::GraphBundle& b)
    {
        return b.name.empty() ? std::string("system") : b.name;
    }
    std::string LinkKey(const project::GraphBundle& b)
    {
        return !b.protocolKey.empty() ? b.protocolKey : b.name;
    }
    // ROV.Motion.Angle -> ROV/Motion/Angle（只拆前两段，字段名里的点保留）
    std::string FieldPath(const std::string& key)
    {
        const size_t d1 = key.find('.');
        if (d1 == std::string::npos) return key;
        const size_t d2 = key.find('.', d1 + 1);
        if (d2 == std::string::npos) return key;
        std::string out = key;
        out[d1] = '/';
        out[d2] = '/';
        return out;
    }
    const char* LinkStateText(drive::LinkState state)
    {
        switch (state)
        {
        case drive::LinkState::Connecting: return TR("Connecting...");
        case drive::LinkState::Connected:  return TR("Connected");
        case drive::LinkState::Closing:    return TR("Closing...");
        case drive::LinkState::Failed:     return TR("Failed");
        default:                           return TR("Idle");
        }
    }
    ImVec4 LinkStateColor(drive::LinkState state)
    {
        switch (state)
        {
        case drive::LinkState::Connected:  return UI::Color::SuccessV4();
        case drive::LinkState::Connecting:
        case drive::LinkState::Closing:    return UI::Color::WarningV4();
        case drive::LinkState::Failed:     return UI::Color::DangerV4();
        default:                           return UI::Color::TextMutedV4();
        }
    }
    std::string ValueText(const proto::FieldRow& f, double v)
    {
        for (const auto& e : f.enums)
            if ((double)e.value == v) return e.label;
        if (f.scalar == proto::ScalarType::Bool)
        {
            if (v != 0.0 && !f.trueLabel.empty()) return f.trueLabel;
            if (v == 0.0 && !f.falseLabel.empty()) return f.falseLabel;
        }
        char buf[64] = {};
        std::snprintf(buf, sizeof(buf), "%.*f", std::max(0, f.decimals), v);
        return buf;
    }

    bool IsVisibleField(const proto::FieldRow& f)
    {
        return f.visible && f.source == proto::FieldSource::Writable;
    }
} // namespace

class RuntimeDirWatcher
{
public:
    ~RuntimeDirWatcher() { Stop(); }

    void Start(const std::string& dir)
    {
        Stop();
        if (dir.empty())
            return;
        const std::wstring wdir = std::filesystem::path(dir).wstring();
        m_Dir = CreateFileW(wdir.c_str(), FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (m_Dir == INVALID_HANDLE_VALUE)
            return;
        m_Stop = false;
        m_Thread = std::thread([this] { Loop(); });
    }

    void Stop()
    {
        m_Stop = true;
        if (m_Dir != INVALID_HANDLE_VALUE)
        {
            CancelIoEx(m_Dir, nullptr);
            CloseHandle(m_Dir);
            m_Dir = INVALID_HANDLE_VALUE;
        }
        if (m_Thread.joinable())
            m_Thread.join();
    }

    bool ConsumeChange()
    {
        if (!m_Dirty.load())
            return false;
        if (SaveService::LastWriteMs() > 0 && NowMs() - SaveService::LastWriteMs() < 500) { m_Dirty = false; return false; }
        const long long last = m_LastMs.load();
        const long long now = NowMs();
        if (now - last < 200)
            return false;
        m_Dirty = false;
        return true;
    }

private:
    static long long NowMs()
    {
        using namespace std::chrono;
        return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    }

    static bool Relevant(const wchar_t* name, DWORD chars)
    {
        std::wstring s(name, name + chars);
        const size_t dot = s.find_last_of(L'.');
        if (dot == std::wstring::npos)
            return false;
        std::wstring ext = s.substr(dot);
        for (wchar_t& c : ext) c = (wchar_t)::towlower(c);
        return ext == L".rbt" || ext == L".protocol" || ext == L".logic"
            || ext == L".input" || ext == L".stream";
    }

    void Loop()
    {
        std::vector<BYTE> buf(64 * 1024);
        while (!m_Stop.load())
        {
            DWORD bytes = 0;
            if (!ReadDirectoryChangesW(m_Dir, buf.data(), (DWORD)buf.size(), TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
                &bytes, nullptr, nullptr))
                break;
            if (bytes == 0)
                continue;
            BYTE* p = buf.data();
            for (;;)
            {
                auto* info = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(p);
                const DWORD chars = info->FileNameLength / sizeof(wchar_t);
                if (Relevant(info->FileName, chars))
                {
                    m_LastMs = NowMs();
                    m_Dirty = true;
                }
                if (info->NextEntryOffset == 0)
                    break;
                p += info->NextEntryOffset;
            }
        }
    }

    HANDLE m_Dir = INVALID_HANDLE_VALUE;
    std::thread m_Thread;
    std::atomic<bool> m_Stop{ false };
    std::atomic<bool> m_Dirty{ false };
    std::atomic<long long> m_LastMs{ 0 };
};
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
 
 
void RuntimePanel::LoadProject(const std::string& rbtPath)
{
    channels::ChannelHub::Get().RemovePrefix("system/");
    m_ProjectPath = rbtPath;
    if (!m_Watcher)
        m_Watcher = std::make_shared<RuntimeDirWatcher>();
    m_Watcher->Start(fs::u8path(rbtPath).parent_path().string());
    m_Bundle = project::GraphBundle{};
    m_Loaded = false;
    m_FrameEnabled.clear();
    m_Diagnostics.clear();
    project::Model fallback;
    const project::Model* source = nullptr;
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
    // ---- 链路约定校验（1 graph ↔ 1 gamepad）+ 物理设备注册（允许读共享）----
    {
        // 重载/切换工作区：先注销上一次注册的消费者（没有消费者的设备会被停掉）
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
            // 每份输入各自注册物理设备（同一设备被多条链路读是允许的）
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
        // ---- 第 2 步：字段编译（缺映射在加载期就报错，不再运行期给 0）----
        input::InputRuntime::Get().Reset();
        for (const auto& b : all)
        {
            if (!b.inputs.empty())
            {
                // 每份输入各自编译：字段名带"设备."前缀，互不覆盖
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
        // 无 UI 环境下自测：ROBOTUI_DRIVE_ALL=1 时把全部链路一起启动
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
bool RuntimePanel::QueueLogicReload(const std::string& path)
{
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

bool RuntimePanel::ApplyLogicBundle(const std::string& path, project::GraphBundle fresh)
{
    const auto applyStart = std::chrono::steady_clock::now();
    const std::string file = fs::u8path(path).filename().string();
    bool any = false;
    for (auto& p : m_Pipelines)
    {
        if (fs::u8path(p.graphFile).filename().string() != file)
            continue;
        p.nodes = std::move(fresh.nodes);
        p.links = std::move(fresh.links);
        p.globals = std::move(fresh.globals);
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
        return data;
    });
    m_ProtocolReload = std::move(job);
    return true;
}

bool RuntimePanel::ApplyProtocolModel(const std::string& path, proto::Model pm)
{
    const auto applyStart = std::chrono::steady_clock::now();
    const std::string file = fs::u8path(path).filename().string();
    std::string ns;
    auto apply = [&](std::vector<project::ProtocolBound>& protocols)
    {
        bool any = false;
        for (auto& pb : protocols)
        {
            if (fs::u8path(pb.file).filename().string() != file)
                continue;
            if (!pb.key.empty()) ns = pb.key;
            pb.frames.clear();
            pb.rxFrames.clear();
            if (pb.type == "raw")
            {
                for (const auto& f : pm.Frames())
                {
                    if (f.dir == "RX") pb.rxFrames.push_back(f);
                    else pb.frames.push_back(f);
                }
            }
            else
            {
                // typed 协议的 read / writable 与 comm/插件设置同在该 .protocol 内。
                pb.profile = hostprofile::Profile{};
                std::string profileError;
                if (!hostprofile::LoadFromProtocol(path, pb.profile, &profileError))
                    WL_WARN_TAG("RUNTIME", "宿主字段加载失败 {}: {}", path, profileError);
            }
            any = true;
        }
        return any;
    };
    bool any = false;
    for (auto& p : m_Pipelines)
        any = apply(p.protocols) || any;
    any = apply(m_Bundle.protocols) || any;
    if (!m_Pipelines.empty() && !m_Bundle.protocols.empty())
    {
        m_Bundle.frames = m_Bundle.protocols.front().frames;
        m_Bundle.rxFrames = m_Bundle.protocols.front().rxFrames;
        if (!m_Bundle.frames.empty()) m_Bundle.frame = m_Bundle.frames.front();
    }
    if (!any)
        return false;
    m_FrameEnabled.resize(m_Bundle.frames.size(), 1);
    if (ns.empty()) ns = fs::u8path(file).stem().string();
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

bool RuntimePanel::ReloadInput(const std::string& path)
{
    // 只排队；YAML 解析和 GraphInput::Compile 在后台线程完成。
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

void RuntimePanel::TickDocumentReloads()
{
    if (m_LogicReload &&
        m_LogicReload->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        LogicReloadData data = m_LogicReload->future.get();
        const std::string path = m_LogicReload->path;
        const std::string pending = m_LogicReload->pendingPath;
        m_LogicReload.reset();
        if (data.ok)
            ApplyLogicBundle(path, std::move(data.bundle));
        if (!pending.empty() && pending != path)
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
            ApplyProtocolModel(path, std::move(data.model));
        if (!pending.empty() && pending != path)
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
        return;

    const std::string file = fs::u8path(path).filename().string();
    const auto inputStart = std::chrono::steady_clock::now();
    bool any = false;
    std::string changedInput;
    for (auto& p : m_Pipelines)
    {
        for (auto& ib : p.inputs)
        {
            if (fs::u8path(ib.file).filename().string() != file)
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
    if (!pending.empty() && pending != path)
        ReloadInput(pending);
}
bool RuntimePanel::RefreshProjectBundles()
{
    if (m_ProjectPath.empty())
        return false;
    project::Model pm;
    if (!pm.Load(m_ProjectPath))
        return false;
    bool any = false;
    // 逐条链路重读协议/输入引用（不改设备注册，避免连接前停采样）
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
std::string RuntimePanel::CurPipeline() const
{
    if (!m_CurrentPipeline.empty())
        return m_CurrentPipeline;
    const auto names = drive::RunningNames();
    return names.empty() ? std::string() : names.front();
}
std::string RuntimePanel::Endpoint() const
{
    if (m_Bundle.transport == "serial")
        return m_Bundle.comPort;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%s:%d", m_Bundle.host.c_str(), m_Bundle.remotePort);
    return buf;
}
void RuntimePanel::ReconnectNames(const std::vector<std::string>& names)
{
    for (const auto& n : names)
    {
        if (drive::IsRunningNamed(n))
            continue;
        const project::GraphBundle* target = nullptr;
        for (const auto& b : m_Pipelines)
            if (b.name == n) { target = &b; break; }
        if (!target)
        {
            WL_WARN_TAG("RUNTIME", "重载后找不到链路 '{}'，未自动重连", n);
            continue;
        }
        const std::string ep = (target->transport == "serial")
            ? target->comPort
            : (target->host + ":" + std::to_string(target->remotePort));
        if (!HasEndpoint(*target))
            continue;
        if (drive::StartNamed(target->name, *target, ep))
            WL_INFO_TAG("RUNTIME", "重载后已重连 '{}' -> {}", target->name, ep);
    }
}
bool RuntimePanel::StartPreview()
{
    if (m_ProjectStale)
    {
        LoadProject(m_ProjectPath);
        m_ProjectStale = false;
    }
    if (!m_Loaded || m_Bundle.name.empty())
        return false;
    if (drive::IsPreviewNamed(m_Bundle.name))
        return true;
    if (drive::IsRunningNamed(m_Bundle.name))
        return false;   // Live 正在跑，不能同时 Preview
    return drive::StartNamed(m_Bundle.name, m_Bundle, std::string(), true);
}
void RuntimePanel::StopPreview()
{
    if (!m_Bundle.name.empty() && drive::IsPreviewNamed(m_Bundle.name))
        drive::StopNamed(m_Bundle.name);
}
bool RuntimePanel::IsPreviewing() const
{
    return !m_Bundle.name.empty() && drive::IsPreviewNamed(m_Bundle.name);
}
void RuntimePanel::Connect()
{
    if (m_ProjectStale)
    {
        LoadProject(m_ProjectPath);
        m_ProjectStale = false;
    }
    if (!m_Loaded)
        return;
    // Live 连接前先结束同名的预览运行时，否则预览的 Connected 会阻止真实连接
    if (drive::IsPreviewNamed(m_Bundle.name))
        drive::StopNamed(m_Bundle.name);
    const drive::LinkState state = drive::GetLinkStateNamed(m_Bundle.name);
    if (state == drive::LinkState::Connecting
        || state == drive::LinkState::Connected || state == drive::LinkState::Closing)
        return;
    // 协议编辑器可能刚改过 transport/host/port：连接前拿磁盘上的最新值，
    // 否则会继续用打开工程时的旧 bundle（表现为改成 TCP 仍按 SERIAL 连接）
    RefreshProjectBundles();
    for (size_t i = 0; i < m_Bundle.frames.size() && i < m_FrameEnabled.size(); ++i)
        m_Bundle.frames[i].enabled = m_FrameEnabled[i] != 0;
    const std::string ep = Endpoint();
    if (!HasEndpoint(m_Bundle))
    {
        WL_WARN_TAG("RUNTIME", "没有连接目标（协议里的 host/port 或串口名）");
        return;
    }
    if (drive::StartNamed(m_Bundle.name, m_Bundle, ep))
    {
        drive::SetEvalPolicyNamed(m_Bundle.name, (drive::EvalPolicy)m_PendingEvalPolicy);
        WL_INFO_TAG("RUNTIME", "驱动已启动 {} ({})", ep, TransportLabel(m_Bundle.transport));
    }
    if (m_LiveStreamMgr)
        m_LiveStreamMgr->ConnectAll();
}
void RuntimePanel::Disconnect()
{
    if (m_LiveStreamMgr)
        m_LiveStreamMgr->DisconnectAll();
    const bool wasLive = drive::IsRunningNamed(m_Bundle.name)
        && !drive::IsPreviewNamed(m_Bundle.name);
    if (drive::IsRunningNamed(m_Bundle.name))
    {
        drive::StopNamed(m_Bundle.name);
        WL_INFO_TAG("RUNTIME", "已断开");
    }
    if (wasLive && m_OnRuntimeStopped)
        m_OnRuntimeStopped();
}
bool RuntimePanel::IsConnected() const
{
    return drive::GetLinkStateNamed(m_Bundle.name) == drive::LinkState::Connected
        && !drive::IsPreviewNamed(m_Bundle.name);
}
void RuntimePanel::RestartIfRunning()
{
    if (!drive::IsRunningNamed(m_Bundle.name))
        return;
    drive::StopNamed(m_Bundle.name);
}
namespace
{
    void SectionTitle(const char* title, const char* note = nullptr)
    {
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Text, UI::Color::TextMutedV4());
        ImGui::TextUnformatted(title);
        ImGui::PopStyleColor();
        if (note && *note)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", note);
        }
        ImGui::Separator();
    }
    void StatusText(const char* text, const ImVec4& color)
    {
        ImGui::TextColored(color, "%s", text);
    }
    const char* GlobalTypeName(int type)
    {
        switch (type)
        {
        case 1: return "Int";
        case 2: return "Bool";
        case 3: return "Enum";
        default: return "Float";
        }
    }
    const char* StreamStateText(StreamState s)
    {
        switch (s)
        {
        case StreamState::Connecting: return TR("Connecting...");
        case StreamState::Connected:  return TR("Connected");
        case StreamState::Closing:    return TR("Closing...");
        case StreamState::Failed:     return TR("Failed");
        default:                      return TR("Idle");
        }
    }
    ImVec4 StreamStateColor(StreamState s)
    {
        switch (s)
        {
        case StreamState::Connected:  return UI::Color::SuccessV4();
        case StreamState::Connecting:
        case StreamState::Closing:    return UI::Color::WarningV4();
        case StreamState::Failed:     return UI::Color::DangerV4();
        default:                      return UI::Color::TextMutedV4();
        }
    }
    std::string ByteText(long long bytes)
    {
        char buf[48] = {};
        if (bytes >= 1024 * 1024)
            std::snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else if (bytes >= 1024)
            std::snprintf(buf, sizeof(buf), "%.1f KB", (double)bytes / 1024.0);
        else
            std::snprintf(buf, sizeof(buf), "%lld B", bytes);
        return buf;
    }
    std::string AgeText(double seconds)
    {
        if (seconds < 0.0)
            return "--";
        char buf[32] = {};
        if (seconds < 1.0)
            std::snprintf(buf, sizeof(buf), "%.0f ms", seconds * 1000.0);
        else
            std::snprintf(buf, sizeof(buf), "%.1f s", seconds);
        return buf;
    }
    bool DrawSignalTable(const std::vector<proto::Frame>& frames,
        const std::map<std::string, double>& values,
        const std::string& prefix,
        const std::map<std::string, double>* ages = nullptr)
    {
        for (const auto& f : frames)
        {
            ImGui::PushID((prefix + "/" + f.name).c_str());
            const bool open = ImGui::TreeNodeEx(f.name.c_str(),
                ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                "%s", f.name.c_str());
            if (open)
            {
                bool anyField = false;
                for (const auto& fld : f.fields)
                {
                    if (!IsVisibleField(fld))
                        continue;
                    anyField = true;
                    const std::string key = (prefix.empty() ? std::string() : prefix + ".")
                        + f.name + "." + fld.name;
                    const auto it = values.find(key);
                    ImGui::TextDisabled("%s", fld.name.c_str());
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
                    if (it == values.end())
                        ImGui::TextDisabled("--");
                    else
                        ImGui::Text("%.3f", it->second);
                    if (ages)
                    {
                        ImGui::SameLine(ImGui::GetContentRegionMax().x - 48.0f);
                        const auto ai = ages->find(key);
                        const double age = ai == ages->end() ? -1.0 : ai->second;
                        ImGui::TextColored(age > 1.0 ? UI::Color::DangerV4() : UI::Color::TextMutedV4(),
                            "%s", AgeText(age).c_str());
                    }
                }
                if (!anyField)
                    ImGui::TextDisabled("%s", TR("(no runtime fields)"));
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
        return true;
    }
}
void RuntimePanel::DrawContent()
{
    TickDocumentReloads();
    if (m_Watcher && m_Watcher->ConsumeChange() && m_OnReloadRequest)
        m_OnReloadRequest();
    if (!m_Loaded)
    {
        ImGui::TextDisabled("%s", TR("No project open (or active link incomplete)"));
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 6.0f));
    DrawWritableControls();
    DrawDiagnostics();
    DrawEvents();
    DrawConnections();
    DrawStreams();
    DrawSendControl();
    DrawSensor();
    DrawGraphVariables();
    DrawInputs();
    DrawResources();
    ImGui::PopStyleVar();
    if (m_EStopConfirm)
    {
        ImGui::OpenPopup(TR("Emergency Stop"));
        m_EStopConfirm = false;
    }
    if (ImGui::BeginPopupModal(TR("Emergency Stop"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted(TR("Stop all links immediately?"));
        ImGui::Spacing();
        if (ImGui::Button(TR("Stop All"), ImVec2(110.0f, 0.0f)))
        {
            for (const auto& p : m_Pipelines)
                drive::StopNamed(p.name);
            if (m_RobotState)
                m_RobotState->UnlinkAll();
            AddEvent(TR("Emergency Stop"), 2);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"), ImVec2(110.0f, 0.0f)))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
int RuntimePanel::SendFreqHz() const
{
    return m_Bundle.sendFreqHz > 0 ? m_Bundle.sendFreqHz : 100;
}
void RuntimePanel::DeclareProjectChannels(const std::string& onlyPrefix)
{
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    auto clearPrefix = [&](auto& values) {
        for (auto it = values.begin(); it != values.end();)
        {
            if (onlyPrefix.empty() || it->first.rfind(onlyPrefix, 0) == 0)
                it = values.erase(it);
            else
                ++it;
        }
    };
    clearPrefix(m_ProtocolLastValues);
    clearPrefix(m_ProtocolLastText);
    clearPrefix(m_ProtocolWritableSeq);
    std::set<std::string> frameIds;
    std::set<std::string> declared;
    const std::string sys = SystemRoot(m_Bundle);
    const auto declare = [&](const std::string& id, channels::Type type,
        channels::Kind kind, const std::string& unit, const std::string& desc, float hz = 0.0f, bool readOnly = true, const proto::FieldRow* field = nullptr, const std::map<std::string, std::string>* attrs = nullptr)
        {
            if (!onlyPrefix.empty() && id.rfind(onlyPrefix, 0) != 0)
                return;
            channels::ChannelMeta meta;
            meta.id = id;
            meta.type = type;
            meta.kind = kind;
            meta.unit = unit;
            meta.description = desc;
            meta.nominalHz = hz;
            meta.readOnly = readOnly;
            if (field)
            {
                meta.hasRange = field->hasRange;
                meta.rangeMin = field->rangeMin;
                meta.rangeMax = field->rangeMax;
                meta.step = field->step;
                meta.decimals = field->decimals;
                for (const auto& e : field->enums)
                    meta.enums.push_back({ e.value, e.label });
                meta.trueLabel = field->trueLabel;
                meta.falseLabel = field->falseLabel;
            }
            if (attrs) meta.attributes = *attrs;
            if (id.rfind(sys + "/protocol/", 0) == 0)
                frameIds.insert(id);
            declared.insert(id);
            hub.Declare(meta);
        };
    const auto declareFrameFields = [&](const std::string& link, const std::string& ns,
        const std::vector<proto::Frame>& frames, bool rx, float hz)
        {
            for (const auto& frame : frames)
            {
                const std::string base = sys + "/protocol/" + ns + "/" + frame.name + "/";
                for (const auto& field : frame.fields)
                    declare(base + field.name, channels::Type::F64, channels::Kind::Gauge,
                        field.unit, rx ? "接收帧字段" : "发送帧字段", hz, true, &field);
            }
        };
    for (const auto& p : m_Pipelines)
    {
        const std::string base = sys + "/link/" + LinkKey(p) + "/";
        declare(base + "tx_frames", channels::Type::I64, channels::Kind::Counter, {}, "发送帧数（累计）");
        declare(base + "rx_frames", channels::Type::I64, channels::Kind::Counter, {}, "接收帧数（累计）");
        declare(base + "errors", channels::Type::I64, channels::Kind::Counter, {}, "错误数（累计）");
        declare(base + "tx_bytes", channels::Type::I64, channels::Kind::Counter, {}, "发送字节（累计）");
        declare(base + "rx_bytes", channels::Type::I64, channels::Kind::Counter, {}, "接收字节（累计）");
        declare(base + "state", channels::Type::String, channels::Kind::Gauge, {}, "链路状态");
        declare(base + "last_tx_age", channels::Type::F64, channels::Kind::Gauge, "s", "距上次发送");
        declare(base + "last_rx_age", channels::Type::F64, channels::Kind::Gauge, "s", "距上次接收");
        declare(base + "response_ms", channels::Type::F64, channels::Kind::Gauge, "ms", "响应时间");
        declare(base + "jitter_ms", channels::Type::F64, channels::Kind::Gauge, "ms", "抖动");
        declare(base + "event/error", channels::Type::Event, channels::Kind::Event, {}, "链路错误事件");
        // 完整发送帧（原始字节）
        auto declareFrameBytes = [&](const std::vector<proto::Frame>& frames)
            {
                for (const auto& frame : frames)
                {
                    std::map<std::string, std::string> attrs;
                    attrs["size"] = std::to_string(proto::Model::FrameSize(frame));
                    attrs["enabled"] = frame.enabled ? "1" : "0";
                    attrs["direction"] = "TX";
                    declare(sys + "/link/" + LinkKey(p) + "/" + frame.name + "/frame",
                        channels::Type::Bytes, channels::Kind::Gauge, {}, "完整发送帧", 0.0f, true, nullptr, &attrs);
                }
            };
        if (!p.protocols.empty())
            for (const auto& pb : p.protocols)
                if (pb.type.empty() || pb.type == "raw")
                    declareFrameBytes(pb.frames);
        else declareFrameBytes(p.frames);
        const float hz = (float)(p.sendFreqHz > 0 ? p.sendFreqHz : 100);
        if (!p.protocols.empty())
        {
            for (const auto& pb : p.protocols)
            {
                const std::string ns = !pb.key.empty() ? pb.key : p.protocolKey;
                if (ns.empty())
                    continue;
                if (pb.type.empty() || pb.type == "raw")
                {
                    declareFrameFields(p.name, ns, pb.rxFrames, true, hz);
                    declareFrameFields(p.name, ns, pb.frames, false, hz);
                    for (const auto& frame : pb.frames)
                        for (const auto& field : frame.fields)
                            if (field.source == proto::FieldSource::Writable)
                            {
                                declare(sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name, channels::Type::F64,
                                    channels::Kind::Gauge, field.unit, "可写字段（插件/数据流控制）", 0.0f, false, &field);
                                hub.EnsureWritableDefault(sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name, field.defaultValue);
                            }
                }
                // 插件协议：字段与可写字段都由宿主 Protocol 层声明。
                // 命名只用协议文件名（ns），不再插入协议类型；变量直接挂在文件名下。
                if (!pb.type.empty() && pb.type != "raw" && !pb.sourcePath.empty())
                {
                    auto binding = protocol_runtime::Manager::Get().ConfigureFromProfile(
                        pb.type, pb.sourcePath, ns, pb.profile);
                    if (binding)
                    {
                        const std::string protoBase = sys + "/protocol/" + ns + "/";
                        for (const auto& f : binding->fields)
                        {
                            channels::Type ct = channels::Type::F64;
                            if (f.valueType == RUI_VALUE_BOOL)
                                ct = channels::Type::Bool;
                            else if (f.valueType == RUI_VALUE_STRING)
                                ct = channels::Type::String;
                            else if (f.valueType == RUI_VALUE_I64)
                                ct = channels::Type::I64;
                            declare(protoBase + ProtocolChannelPath(f.id), ct,
                                channels::Kind::Gauge, f.unit, f.name, 0.0f, true);
                        }
                        for (const auto& a : binding->actions)
                        {
                            const std::string id = protoBase + ProtocolChannelPath(a.id);
                            if (!onlyPrefix.empty() && id.rfind(onlyPrefix, 0) != 0)
                                continue;
                            declare(id, channels::Type::F64, channels::Kind::Gauge, {},
                                a.description.empty() ? a.name : a.description, 0.0f, false);
                            hub.EnsureWritableDefault(id, 0.0);
                            channels::Snapshot snap;
                            if (hub.Latest(id, snap))
                                m_ProtocolWritableSeq[id] = snap.sequence;
                        }
                        WL_INFO_TAG("PROTO", "声明宿主协议字段 '{}': {} 个字段 / {} 个可写",
                            ns, (int)binding->fields.size(), (int)binding->actions.size());
                    }
                }
            }
        }
        else if (!p.protocolKey.empty())
        {
            declareFrameFields(p.name, p.protocolKey, p.rxFrames, true, hz);
            declareFrameFields(p.name, p.protocolKey, p.frames, false, hz);
            for (const auto& frame : p.frames)
                for (const auto& field : frame.fields)
                    if (field.source == proto::FieldSource::Writable)
                    {
                        const std::string id = sys + "/protocol/" + p.protocolKey + "/" + frame.name + "/" + field.name;
                        declare(id, channels::Type::F64, channels::Kind::Gauge,
                            field.unit, "可写字段（插件/数据流控制）", 0.0f, false, &field);
                        hub.EnsureWritableDefault(id, field.defaultValue);
                    }
        }
    }
    // ---- 输入设备：帧序号 + 每个轴/按键 ----
    for (const auto& ib : m_Bundle.inputs)
    {
        if (ib.name.empty()) continue;
        const std::string base = sys + "/input/" + ib.name + "/";
        declare(base + "frame/sequence", channels::Type::I64, channels::Kind::Counter, {}, "输入帧序号（累计）");
        declare(base + "frame/timestamp", channels::Type::F64, channels::Kind::Gauge, "s", "输入帧时间戳");
        for (const auto& k : ib.axes)
        {
            std::string id = k;
            for (char& c : id) if (c == '.') c = '/';
            declare(base + id, channels::Type::F64, channels::Kind::Gauge, {}, "输入轴");
        }
        for (const auto& k : ib.buttons)
        {
            std::string id = k;
            for (char& c : id) if (c == '.') c = '/';
            declare(base + id, channels::Type::F64, channels::Kind::Gauge, {}, "输入按键");
        }
    }
    // ---- 图传 ----
    for (const auto& s : m_Streams)
    {
        const std::string base = sys + "/stream/" + s.name + "/";
        declare(base + "state", channels::Type::String, channels::Kind::Gauge, {}, "流状态");
        declare(base + "fps", channels::Type::I64, channels::Kind::Gauge, "fps", "流帧率");
        declare(base + "last_error", channels::Type::String, channels::Kind::Gauge, {}, "流最后错误");
    }
    // ---- 视频输出端 ----
    if (m_LiveStreamMgr)
    {
        for (int i = 0; i < m_LiveStreamMgr->GetItemCount(); ++i)
        {
            const LiveStream* s = m_LiveStreamMgr->GetDeviceByIndex(i);
            if (!s) continue;
            declare(sys + "/video/sink/" + std::string(s->name) + "/fps", channels::Type::F64,
                channels::Kind::Gauge, "fps", "视频输出帧率");
        }
    }
    // ---- 图全局变量 ----
    for (const auto& gv : m_Bundle.globals)
    {
        if (!gv.visible)
            continue;
        channels::ChannelMeta meta;
        meta.id = sys + "/graph/" + gv.name;
        meta.type = gv.type == 2 ? channels::Type::Bool : channels::Type::F64;
        meta.kind = channels::Kind::Gauge;
        meta.description = "图全局变量";
        for (size_t i = 0; i < gv.enumLabels.size(); ++i)
            meta.enums.push_back({ (int)i, gv.enumLabels[i] });
        hub.Declare(meta);
    }
    // ---- 机器人传感器 ----
    declare(sys + "/robot/mode", channels::Type::String, channels::Kind::Gauge, {}, "机器人模式");
    declare(sys + "/robot/linked", channels::Type::Bool, channels::Kind::Gauge, {}, "链路已连接");
    declare(sys + "/robot/connections", channels::Type::I64, channels::Kind::Gauge, {}, "连接数");
    declare(sys + "/perf/ui_fps", channels::Type::F64, channels::Kind::Gauge, "fps", "UI 帧率");
    declare(sys + "/perf/frame_ms", channels::Type::F64, channels::Kind::Gauge, "ms", "UI 帧时间");
    declare(sys + "/video/running", channels::Type::Bool, channels::Kind::Gauge, {}, "视频图运行中");
    declare(sys + "/video/fps", channels::Type::F64, channels::Kind::Gauge, "fps", "视频总帧率");
    declare(sys + "/video/frames", channels::Type::I64, channels::Kind::Counter, {}, "预览帧总数");
    if (onlyPrefix.empty())
        hub.ReconcilePrefix(sys + "/protocol/", frameIds);
    else
        hub.ReconcilePrefix(onlyPrefix, declared);
}
void RuntimePanel::PublishChannels()
{
    TickDocumentReloads();
    if (m_Watcher && m_Watcher->ConsumeChange() && m_OnReloadRequest)
        m_OnReloadRequest();
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    const std::string sys = SystemRoot(m_Bundle);
    // 元数据约定：Gauge=瞬时值，Counter=累计值（消费方求导成速率），Event=离散事件。
    for (const auto& p : m_Pipelines)
    {
        const std::string base = sys + "/link/" + LinkKey(p) + "/";
        const drive::Stats st = drive::GetStatsNamed(p.name);
        hub.PublishI64(base + "tx_frames", st.frames, {},
            { channels::Kind::Counter, "发送帧数（累计）", 0.0f });
        hub.PublishI64(base + "rx_frames", st.recv, {},
            { channels::Kind::Counter, "接收帧数（累计）", 0.0f });
        hub.PublishI64(base + "errors", st.errors, {},
            { channels::Kind::Counter, "错误数（累计）", 0.0f });
        hub.PublishI64(base + "tx_bytes", st.txBytes, {},
            { channels::Kind::Counter, "发送字节（累计）", 0.0f });
        hub.PublishI64(base + "rx_bytes", st.rxBytes, {},
            { channels::Kind::Counter, "接收字节（累计）", 0.0f });
        channels::ChannelMeta stateMeta{ channels::Kind::Gauge, "链路状态", 0.0f };
        stateMeta.attributes["send_freq_hz"] = std::to_string(p.sendFreqHz);
        stateMeta.attributes["transport"] = TransportLabel(p.transport);
        stateMeta.attributes["endpoint"] = Endpoint();
        hub.PublishString(base + "state", LinkStateText(drive::GetLinkStateNamed(p.name)), stateMeta);
        if (st.lastTxAge >= 0.0)
            hub.PublishF64(base + "last_tx_age", st.lastTxAge, "s",
                { channels::Kind::Gauge, "距上次发送（秒）", 0.0f });
        if (st.lastRxAge >= 0.0)
            hub.PublishF64(base + "last_rx_age", st.lastRxAge, "s",
                { channels::Kind::Gauge, "距上次接收（秒）", 0.0f });
        if (st.responseMs >= 0.0)
            hub.PublishF64(base + "response_ms", st.responseMs, "ms",
                { channels::Kind::Gauge, "响应时间", 0.0f });
        if (st.jitterMs >= 0.0)
            hub.PublishF64(base + "jitter_ms", st.jitterMs, "ms",
                { channels::Kind::Gauge, "抖动", 0.0f });
        hub.PublishF64(base + "tx_rate", st.txRate, "Hz",
            { channels::Kind::Gauge, "发送速率", 0.0f });
        hub.PublishF64(base + "rx_rate", st.rxRate, "Hz",
            { channels::Kind::Gauge, "接收速率", 0.0f });
        hub.PublishF64(base + "error_rate", st.errorRate, "%",
            { channels::Kind::Gauge, "错误率", 0.0f });
        hub.PublishF64(base + "eval_rate", st.evalRate, "Hz",
            { channels::Kind::Gauge, "求值速率", 0.0f });
        hub.PublishF64(base + "tx_kbps", st.txKbps, "KB/s",
            { channels::Kind::Gauge, "发送码率", 0.0f });
        hub.PublishF64(base + "rx_kbps", st.rxKbps, "KB/s",
            { channels::Kind::Gauge, "接收码率", 0.0f });
        // 每条数据帧的链路级统计
        for (const auto& fb : drive::GetFrameBytesNamed(p.name))
            hub.PublishBytes(sys + "/link/" + LinkKey(p) + "/" + fb.name + "/frame",
                fb.bytes.data(), (uint32_t)fb.bytes.size(),
                { channels::Kind::Gauge, "完整发送帧", 0.0f });
        const float linkHz = (float)std::max(0.0, st.rxRate > 0.0 ? st.rxRate : st.txRate);
        for (const auto& kv : drive::GetReceivedValuesNamed(p.name))
            hub.PublishF64(sys + "/protocol/" + FieldPath(kv.first), kv.second, "",
                { channels::Kind::Gauge, "接收帧字段", linkHz });
        for (const auto& kv : drive::GetOutputValuesNamed(p.name))
        {
            std::string key = kv.first;
            // typed 协议的 Logic 输出目标是 Protocol 的可写字段，不是 raw 字段；
            // 它们由上面的可写通道逻辑处理，不能再作为只读字段发布。
            auto isTypedOutput = [&](const std::string& value) {
                for (const auto& pb : p.protocols)
                    if (!pb.type.empty() && pb.type != "raw" &&
                        value.rfind(pb.key + ".", 0) == 0)
                        return true;
                return false;
            };
            if (isTypedOutput(key))
                continue;
            if (!p.protocolKey.empty() && key.rfind(p.protocolKey + ".", 0) != 0)
                key = p.protocolKey + "." + key;
            if (isTypedOutput(key))
                continue;
            hub.PublishF64(sys + "/protocol/" + FieldPath(key), kv.second, "",
                { channels::Kind::Gauge, "发送帧字段", linkHz });
        }
        // ---- 插件协议字段/可写字段：由宿主 Protocol 层发布与转发 ----
        for (const auto& pb : p.protocols)
        {
            if (pb.type.empty() || pb.type == "raw" || pb.sourcePath.empty())
                continue;
            auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
            if (!binding)
                continue;
            const std::string protocolBase = sys + "/protocol/" +
                (!pb.key.empty() ? pb.key : p.protocolKey) + "/";
            const auto values = protocol_runtime::Manager::Get().Values(pb.sourcePath);
            const auto texts = protocol_runtime::Manager::Get().TextValues(pb.sourcePath);
            for (const auto& f : binding->fields)
            {
                const std::string id = protocolBase + ProtocolChannelPath(f.id);
                if (f.valueType == RUI_VALUE_STRING)
                {
                    const auto it = texts.find(f.id);
                    if (it == texts.end())
                        continue;
                    auto last = m_ProtocolLastText.find(id);
                    if (last != m_ProtocolLastText.end() && last->second == it->second)
                        continue;
                    m_ProtocolLastText[id] = it->second;
                    hub.PublishString(id, it->second,
                        { channels::Kind::Gauge, f.name, 0.0f });
                    if (std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE"))
                        WL_INFO_TAG("PROTO", "数据流发布 {}={}", id, it->second);
                    continue;
                }
                const auto it = values.find(f.id);
                if (it == values.end())
                    continue;
                auto last = m_ProtocolLastValues.find(id);
                if (last != m_ProtocolLastValues.end() && last->second == it->second)
                    continue;
                m_ProtocolLastValues[id] = it->second;
                const channels::ChannelMeta meta{ channels::Kind::Gauge, f.name, 0.0f };
                if (f.valueType == RUI_VALUE_BOOL)
                    hub.PublishBool(id, it->second != 0.0, meta);
                else if (f.valueType == RUI_VALUE_I64)
                    hub.PublishI64(id, (int64_t)std::llround(it->second), f.unit, meta);
                else
                    hub.PublishF64(id, it->second, f.unit, meta);
                if (std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE"))
                    WL_INFO_TAG("PROTO", "数据流发布 {}={}", id, it->second);
            }
            for (const auto& a : binding->actions)
            {
                const std::string id = protocolBase + ProtocolChannelPath(a.id);
                channels::Snapshot snap;
                if (!hub.Latest(id, snap))
                    continue;
                auto baseline = m_ProtocolWritableSeq.find(id);
                if (baseline == m_ProtocolWritableSeq.end())
                {
                    m_ProtocolWritableSeq[id] = snap.sequence;
                    continue;
                }
                if (snap.sequence <= baseline->second)
                    continue;
                baseline->second = snap.sequence;
                double value = 0.0;
                if (snap.type == channels::Type::F64 &&
                    snap.data.size() >= sizeof(double))
                    std::memcpy(&value, snap.data.data(), sizeof(double));
                else if (snap.type == channels::Type::I64 &&
                    snap.data.size() >= sizeof(int64_t))
                {
                    int64_t v = 0;
                    std::memcpy(&v, snap.data.data(), sizeof(v));
                    value = (double)v;
                }
                else if (snap.type == channels::Type::Bool && !snap.data.empty())
                    value = snap.data[0] ? 1.0 : 0.0;
                if (protocol_runtime::Manager::Get().IsRunning(pb.sourcePath))
                {
                    if (std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE"))
                        WL_INFO_TAG("PROTO", "可写字段写入 {}={} -> {}", id, value, a.id);
                    protocol_runtime::Manager::Get().QueueAction(pb.sourcePath,
                        a.id, value);
                }
            }
        }
        // 错误 → 事件（只在变化时发，避免刷屏）
        static std::map<std::string, std::string> s_LastError;
        if (!st.lastError.empty() && s_LastError[p.name] != st.lastError)
        {
            hub.PublishEvent(base + "event/error", st.lastError,
                { channels::Kind::Event, "链路错误事件", 0.0f });
            s_LastError[p.name] = st.lastError;
        }
        else if (st.lastError.empty())
        {
            s_LastError[p.name].clear();
        }
    }
    if (m_LiveStreamMgr)
    {
        for (int i = 0; i < m_LiveStreamMgr->GetItemCount(); ++i)
        {
            const LiveStream* s = m_LiveStreamMgr->GetDeviceByIndex(i);
            if (!s) continue;
            const std::string base = sys + "/stream/" + std::string(s->name) + "/";
            channels::ChannelMeta smeta{ channels::Kind::Gauge, "流状态", 0.0f };
            smeta.attributes["width"] = std::to_string(s->GetWidth());
            smeta.attributes["height"] = std::to_string(s->GetHeight());
            hub.PublishString(base + "state", StreamStateText(s->State()), smeta);
            hub.PublishI64(base + "fps", s->GetFPS(), "fps",
                { channels::Kind::Gauge, "流帧率", 0.0f });
            if (!s->GetLastErrorMsg().empty())
                hub.PublishString(base + "last_error", s->GetLastErrorMsg(),
                    { channels::Kind::Gauge, "流最后错误", 0.0f });
        }
    }
    if (m_RobotState)
    {
        hub.PublishBool(sys + "/robot/linked", m_RobotState->IsLinked(),
            { channels::Kind::Gauge, "链路已连接", 0.0f });
        hub.PublishI64(sys + "/robot/connections", m_RobotState->GetConnectionCount(), "",
            { channels::Kind::Gauge, "连接数", 0.0f });
    }
    // 视频运行时
    const VideoRuntime* video = VideoRuntime::Active();
    hub.PublishBool(sys + "/video/running", video && video->IsRunning(),
        { channels::Kind::Gauge, "视频图运行中", 0.0f });
    if (video && video->IsRunning())
    {
        static std::map<std::string, std::pair<long long, double>> s_VideoPrev;
        static long long s_VideoFrames = 0;
        static double    s_VideoTime = 0.0;
        const double now = ImGui::GetTime();
        long long total = 0;
        for (const auto& sink : video->Sinks())
        {
            if (sink.role != "preview")
                continue;
            const long long count = video->PreviewFrameCount(sink.name);
            total += count;
            auto& prev = s_VideoPrev[sink.name];
            if (prev.second > 0.0 && now > prev.second)
            {
                const double fps = (double)(count - prev.first) / (now - prev.second);
                hub.PublishF64(sys + "/video/sink/" + sink.name + "/fps", fps, "fps",
                    { channels::Kind::Gauge, "预览帧率", 0.0f });
            }
            prev = { count, now };
        }
        if (s_VideoTime > 0.0 && now > s_VideoTime)
            hub.PublishF64(sys + "/video/fps",
                (double)(total - s_VideoFrames) / (now - s_VideoTime), "fps",
                { channels::Kind::Gauge, "视频总帧率", 0.0f });
        hub.PublishI64(sys + "/video/frames", total, "",
            { channels::Kind::Counter, "预览帧总数", 0.0f });
        s_VideoFrames = total;
        s_VideoTime = now;
    }
    // 主机性能
    const ImGuiIO& io = ImGui::GetIO();
    hub.PublishF64(sys + "/perf/ui_fps", io.Framerate, "fps",
        { channels::Kind::Gauge, "UI 帧率", 0.0f });
    hub.PublishF64(sys + "/perf/frame_ms",
        io.Framerate > 0.0f ? 1000.0 / (double)io.Framerate : 0.0, "ms",
        { channels::Kind::Gauge, "UI 帧时间", 0.0f });
    input::InputRuntime::Get().PublishChannels(hub, m_Bundle.name);
    const std::string cur = CurPipeline();
    if (!cur.empty())
    {
        for (const auto& gv : drive::GetGlobalValuesNamed(cur))
        {
            const std::string base = sys + "/graph/" + gv.name;
            if (gv.type == 2)
                hub.PublishBool(base, gv.value >= 0.5,
                    { channels::Kind::Gauge, "图全局变量", 0.0f });
            else
                hub.PublishF64(base, gv.value, "",
                    { channels::Kind::Gauge, "图全局变量", 0.0f });
        }
    }
}
void RuntimePanel::AddEvent(const std::string& text, int severity)
{
    UiEvent e;
    e.time = ImGui::GetTime();
    e.severity = severity;
    e.text = text;
    m_Events.push_back(std::move(e));
    if (m_Events.size() > 64)
        m_Events.erase(m_Events.begin());
    NotificationBus::Get().Post(
        severity >= 2 ? NotificationBus::Level::Error :
        severity == 1 ? NotificationBus::Level::Warning : NotificationBus::Level::Info,
        text);
}

void RuntimePanel::DrawEvents()
{
    SectionTitle(TR("EVENTS"), std::to_string(m_Events.size()).c_str());
    if (m_Events.empty())
    {
        ImGui::TextDisabled("%s", TR("No runtime events yet."));
        return;
    }
    ImGui::BeginChild("##events", ImVec2(0.0f, 104.0f), true);
    const double now = ImGui::GetTime();
    const int begin = (int)m_Events.size() - 1;
    const int end = std::max(0, begin - 12);
    for (int i = begin; i >= end; --i)
    {
        const UiEvent& e = m_Events[(size_t)i];
        const ImVec4 col = e.severity >= 2 ? UI::Color::DangerV4()
            : e.severity == 1 ? UI::Color::WarningV4() : UI::Color::TextMutedV4();
        ImGui::TextColored(col, "%s  %s", AgeText(now - e.time).c_str(), e.text.c_str());
    }
    ImGui::EndChild();
}

void RuntimePanel::DrawDiagnostics()
{
    char note[48] = {};
    std::snprintf(note, sizeof(note), "%d", (int)m_Diagnostics.size());
    SectionTitle(TR("DIAGNOSTICS"), note);
    if (m_Diagnostics.empty())
    {
        ImGui::TextColored(UI::Color::SuccessV4(), "%s", TR("No issues detected."));
        return;
    }
    ImGui::BeginChild("##diagnostics", ImVec2(0.0f, 108.0f), true);
    for (const auto& d : m_Diagnostics)
        ImGui::TextWrapped("%s", d.c_str());
    ImGui::EndChild();
}

void RuntimePanel::DrawWritableControls()
{
    const std::string sys = SystemRoot(m_Bundle);
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    const auto values = hub.WritableValues();
    SectionTitle(TR("WRITABLE"));
    static std::map<std::string, double> s_Edit;
    auto row = [&](const std::string& ns, const proto::Frame& frame, const proto::FieldRow& field)
        {
            const std::string id = sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name;
            const auto it = values.find(id);
            const double cur = it == values.end() ? field.defaultValue : it->second;
            double& w = s_Edit[id];
            ImGui::PushID(id.c_str());
            ImGui::TextDisabled("%s", field.name.c_str());
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 190.0f);
            ImGui::TextColored(UI::Color::InfoV4(), "%s", ValueText(field, cur).c_str());
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 120.0f);
            if (!field.enums.empty())
            {
                std::vector<const char*> names;
                int current = 0;
                for (size_t i = 0; i < field.enums.size(); ++i)
                {
                    names.push_back(field.enums[i].label.c_str());
                    if ((double)field.enums[i].value == w) current = (int)i;
                }
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::Combo("##we", &current, names.data(), (int)names.size()))
                    w = (double)field.enums[(size_t)current].value;
            }
            else if (field.scalar == proto::ScalarType::Bool)
            {
                bool b = w != 0.0;
                if (ImGui::Checkbox("##wb", &b))
                    w = b ? 1.0 : 0.0;
            }
            else
            {
                float v = (float)w;
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputFloat("##w", &v, 0.0f, 0.0f, "%.2f"))
                    w = (double)v;
                if (field.hasRange)
                    w = std::max(field.rangeMin, std::min(field.rangeMax, w));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(TR("Write")))
            {
                std::string err;
                if (field.scalar == proto::ScalarType::Bool)
                {
                    const uint8_t b = w != 0.0 ? 1 : 0;
                    if (!hub.Write(id, channels::Type::Bool, &b, 1, &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
                else
                {
                    const double dv = w;
                    if (!hub.Write(id, channels::Type::F64, &dv, (uint32_t)sizeof(double), &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
            }
            ImGui::PopID();
        };
    bool any = false;
    for (const auto& p : m_Pipelines)
    {
        auto drawProto = [&](const std::string& ns, const std::vector<proto::Frame>& frames)
            {
                if (ns.empty()) return;
                ImGui::TextDisabled("%s", ns.c_str());
                for (const auto& frame : frames)
                {
                    bool has = false;
                    for (const auto& f : frame.fields)
                        if (f.source == proto::FieldSource::Writable) { has = true; break; }
                    if (!has) continue;
                    if (ImGui::TreeNodeEx((ns + "/" + frame.name).c_str(),
                        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth,
                        "%s", frame.name.c_str()))
                    {
                        for (const auto& f : frame.fields)
                            if (f.source == proto::FieldSource::Writable)
                            {
                                any = true;
                                row(ns, frame, f);
                            }
                        ImGui::TreePop();
                    }
                }
            };
        if (!p.protocols.empty())
            for (const auto& pb : p.protocols)
                drawProto(!pb.key.empty() ? pb.key : p.protocolKey, pb.frames);
        else
            drawProto(p.protocolKey, p.frames);
        // typed 协议：可写字段来自 host profile / 协议字典，不再有 raw 帧行。
        for (const auto& pb : p.protocols)
        {
            if (pb.type.empty() || pb.type == "raw" || pb.sourcePath.empty())
                continue;
            auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
            if (!binding)
                continue;
            const std::string ns = pb.key.empty() ? p.protocolKey : pb.key;
            const auto actions = binding->actions;
            if (actions.empty())
                continue;
            ImGui::TextDisabled("%s  ·  Host Profile", ns.c_str());
            for (const auto& action : actions)
            {
                const std::string id = sys + "/protocol/" + ns + "/" +
                    ProtocolChannelPath(action.id);
                auto editIt = s_Edit.find(id);
                if (editIt == s_Edit.end())
                    editIt = s_Edit.emplace(id, action.defaultValue).first;
                double& w = editIt->second;
                ImGui::PushID(id.c_str());
                ImGui::TextDisabled("%s", action.name.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", action.description.c_str());
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 190.0f);
                const auto curIt = values.find(id);
                ImGui::TextColored(UI::Color::InfoV4(), "%.3f",
                    curIt == values.end() ? action.defaultValue : curIt->second);
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 120.0f);
                float v = static_cast<float>(w);
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::InputFloat("##typed_w", &v, 0.0f, 0.0f, "%.2f"))
                    w = static_cast<double>(v);
                ImGui::SameLine();
                if (ImGui::SmallButton(TR("Write")))
                {
                    const double dv = w;
                    std::string err;
                    if (!hub.Write(id, channels::Type::F64, &dv, sizeof(dv), &err))
                        AddEvent(TR("Writable write failed: ") + id, 2);
                }
                ImGui::PopID();
                any = true;
            }
        }
    }
    if (!any)
        ImGui::TextDisabled("%s", TR("(none)"));
}

void RuntimePanel::DrawConnections()
{
    SectionTitle(TR("CONNECTIONS"));
    ImGui::TextDisabled("%s: %s   %s: %s", TR("Workspace"), m_ProjectName.c_str(),
        TR("Graph"), m_GraphName.c_str());
    ImGui::TextDisabled("%s: %s", TR("Project"), m_ProjectPath.c_str());
    {
        const VideoRuntime* vr = VideoRuntime::Active();
        ImGui::TextDisabled("%s: %s", TR("Video running"),
            (vr && vr->IsRunning()) ? TR("Yes") : TR("No"));
    }
    if (m_RobotState)
    {
        ImGui::TextDisabled("%s: %s   %s: %d",
            TR("Linked"), m_RobotState->IsLinked() ? TR("Yes") : TR("No"),
            TR("Connections"), m_RobotState->GetConnectionCount());
    }
    if (m_Pipelines.empty())
    {
        ImGui::TextDisabled("%s", TR("No communication links in this project."));
        return;
    }
    // 状态/错误变化写入事件缓冲（只在变化时记录，不刷屏）
    for (const auto& p : m_Pipelines)
    {
        const int state = (int)drive::GetLinkStateNamed(p.name);
        auto it = m_LastLinkStates.find(p.name);
        if (it == m_LastLinkStates.end())
            m_LastLinkStates[p.name] = state;
        else if (it->second != state)
        {
            AddEvent(std::string("link ") + p.name + ": " + LinkStateText((drive::LinkState)state),
                state == (int)drive::LinkState::Failed ? 2 : 0);
            it->second = state;
        }
        const long long errs = drive::GetStatsNamed(p.name).errors;
        auto ei = m_LastLinkErrors.find(p.name);
        if (ei == m_LastLinkErrors.end())
            m_LastLinkErrors[p.name] = errs;
        else if (errs > ei->second)
        {
            AddEvent(std::string("link ") + p.name + ": +" + std::to_string(errs - ei->second) + " errors", 1);
            ei->second = errs;
        }
        else if (errs < ei->second)
            ei->second = errs;   // Reset metrics 后重新基线
    }
    if (ImGui::Button(TR("Connect All")))
    {
        RefreshProjectBundles();
        for (auto& p : m_Pipelines)
        {
            if (!HasEndpoint(p) || drive::IsRunningNamed(p.name))
                continue;
            const std::string ep = (p.transport == "serial")
                ? p.comPort : (p.host + ":" + std::to_string(p.remotePort));
            if (drive::StartNamed(p.name, p, ep))
                drive::SetEvalPolicyNamed(p.name, (drive::EvalPolicy)m_PendingEvalPolicy);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(TR("Disconnect All")))
    {
        for (const auto& p : m_Pipelines)
            drive::StopNamed(p.name);
    }
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Button, UI::Color::DangerV4());
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UI::Color::DangerV4());
    if (ImGui::Button(TR("Emergency Stop")))
        m_EStopConfirm = true;
    ImGui::PopStyleColor(2);
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##links", 5, flags))
    {
        ImGui::TableSetupColumn(TR("Link"), ImGuiTableColumnFlags_WidthStretch, 1.7f);
        ImGui::TableSetupColumn(TR("Transport"), ImGuiTableColumnFlags_WidthFixed, 58.0f);
        ImGui::TableSetupColumn(TR("State"), ImGuiTableColumnFlags_WidthFixed, 78.0f);
        ImGui::TableSetupColumn(TR("Counters"), ImGuiTableColumnFlags_WidthStretch, 1.6f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 64.0f);
        ImGui::TableHeadersRow();
        const std::string current = CurPipeline();
        for (auto& p : m_Pipelines)
        {
            ImGui::PushID(p.name.c_str());
            const drive::LinkState st = drive::GetLinkStateNamed(p.name);
            const bool preview = drive::IsPreviewNamed(p.name);
            const bool active = drive::IsRunningNamed(p.name)
                || st == drive::LinkState::Connecting || st == drive::LinkState::Connected
                || st == drive::LinkState::Closing;
            const std::string ep = (p.transport == "serial")
                ? p.comPort : (p.host + ":" + std::to_string(p.remotePort));
            const drive::Stats stats = drive::GetStatsNamed(p.name);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(p.name.c_str(), p.name == current))
                m_CurrentPipeline = p.name;
            ImGui::TextDisabled("%s", ep.c_str());
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(TransportLabel(p.transport));
            ImGui::TableSetColumnIndex(2);
            if (preview)
                StatusText("PREVIEW", UI::Color::WarningV4());
            else
                StatusText(LinkStateText(st), LinkStateColor(st));
            ImGui::TableSetColumnIndex(3);
            ImGui::TextDisabled("TX %lld  RX %lld  ERR %lld  %dHz",
                stats.frames, stats.recv, stats.errors, p.sendFreqHz);
            ImGui::TextDisabled("TX/s %.1f  RX/s %.1f  ERR %.2f%%  EVAL/s %.1f  TX %.1fKB/s  RX %.1fKB/s",
                stats.txRate, stats.rxRate, stats.errorRate, stats.evalRate,
                stats.txKbps, stats.rxKbps);
            ImGui::TableSetColumnIndex(4);
            if (active)
            {
                if (ImGui::SmallButton(TR("Stop")))
                    drive::StopNamed(p.name);
            }
            else
            {
                if (ImGui::SmallButton(TR("Start")))
                {
                    if (!HasEndpoint(p))
                        WL_WARN_TAG("RUNTIME", "没有连接目标: {}", p.name);
                    else if (drive::StartNamed(p.name, p, ep))
                        drive::SetEvalPolicyNamed(p.name, (drive::EvalPolicy)m_PendingEvalPolicy);
                }
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    const std::string cur = CurPipeline();
    if (cur.empty())
        return;
    SectionTitle(TR("LINK STATISTICS"));
    const drive::Stats st = drive::GetStatsNamed(cur);
    if (ImGui::BeginTable("##linkStats", 4, flags))
    {
        ImGui::TableSetupColumn(TR("Frames"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Received"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Errors"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Last size"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0); ImGui::Text("%lld", st.frames);
        ImGui::TableSetColumnIndex(1); ImGui::Text("%lld", st.recv);
        ImGui::TableSetColumnIndex(2);
        if (st.errors > 0) ImGui::TextColored(UI::Color::DangerV4(), "%lld", st.errors);
        else ImGui::TextUnformatted("0");
        ImGui::TableSetColumnIndex(3); ImGui::Text("%d B", st.lastSize);
        ImGui::EndTable();
    }
    ImGui::TextDisabled("TX %s  ·  RX %s", ByteText(st.txBytes).c_str(), ByteText(st.rxBytes).c_str());
    ImGui::TextDisabled("Last TX %s  ·  Last RX %s",
        AgeText(st.lastTxAge).c_str(), AgeText(st.lastRxAge).c_str());
    if (st.responseMs >= 0.0)
        ImGui::TextDisabled("Response (approx) %.1f ms  ·  Jitter %.1f ms",
            st.responseMs, st.jitterMs >= 0.0 ? st.jitterMs : 0.0);
    else
        ImGui::TextDisabled("Response (approx) --  ·  Jitter --");
    if (!st.lastError.empty())
        ImGui::TextColored(UI::Color::DangerV4(), "%s", st.lastError.c_str());
    ImGui::TextDisabled("evals %lld  ·  skipped %lld%s",
        drive::GetEvalCountNamed(cur), drive::GetSkipCountNamed(cur),
        drive::TickRequiredNamed(cur) ? "  ·  tick required" : "");
    const bool running = drive::IsRunningNamed(cur);
    int pol = running ? (int)drive::GetEvalPolicyNamed(cur) : m_PendingEvalPolicy;
    if (pol < 0 || pol > 2) pol = 0;
    const char* policies[] = { TR("On change"), TR("Every frame"), TR("Manual") };
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::Combo("##evalPolicy", &pol, policies, IM_ARRAYSIZE(policies)))
    {
        m_PendingEvalPolicy = pol;
        if (running)
            drive::SetEvalPolicyNamed(cur, (drive::EvalPolicy)pol);
    }
    if (ImGui::SmallButton(TR("Reset metrics")))
    {
        drive::ResetStatsNamed(cur);
        m_LastFrames = m_LastRecv = m_LastErrors = m_LastEvals = 0;
        m_LastTxBytes = m_LastRxBytes = 0;
        m_MetricsTime = ImGui::GetTime();
    }
    const std::vector<drive::PortStats> ports = drive::GetPortStatsNamed(cur);
    if (!ports.empty())
    {
        SectionTitle(TR("PROTOCOL PORTS"));
        if (ImGui::BeginTable("##portStats", 4, flags))
        {
            ImGui::TableSetupColumn(TR("Protocol"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
            ImGui::TableSetupColumn("TX", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableSetupColumn("RX", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableSetupColumn("ERR", ImGuiTableColumnFlags_WidthFixed, 58.0f);
            ImGui::TableHeadersRow();
            for (const auto& ps : ports)
            {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(ps.name.c_str());
                ImGui::TableSetColumnIndex(1); ImGui::Text("%lld", ps.frames);
                ImGui::TableSetColumnIndex(2); ImGui::Text("%lld", ps.recv);
                ImGui::TableSetColumnIndex(3);
                if (ps.errors > 0) ImGui::TextColored(UI::Color::DangerV4(), "%lld", ps.errors);
                else ImGui::TextUnformatted("0");
            }
            ImGui::EndTable();
        }
    }
}
// ---- 图传：Stream 是独立于 drive 数传链路的 GStreamer 运行时 ----
void RuntimePanel::DrawStreams()
{
    const int streamCount = m_LiveStreamMgr ? m_LiveStreamMgr->GetItemCount() : 0;
    SectionTitle(TR("STREAM CONNECTIONS"), std::to_string(streamCount).c_str());
    if (!m_LiveStreamMgr || m_LiveStreamMgr->GetItemCount() <= 0)
    {
        ImGui::TextDisabled("%s", TR("No streams configured in this project."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("##streams", 5, flags))
        return;
    ImGui::TableSetupColumn("Stream", ImGuiTableColumnFlags_WidthStretch, 1.6f);
    ImGui::TableSetupColumn(TR("Transport"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
    ImGui::TableSetupColumn(TR("State"), ImGuiTableColumnFlags_WidthFixed, 78.0f);
    ImGui::TableSetupColumn("Video", ImGuiTableColumnFlags_WidthFixed, 94.0f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 58.0f);
    ImGui::TableHeadersRow();
    for (int i = 0; i < m_LiveStreamMgr->GetItemCount(); ++i)
    {
        LiveStream* s = m_LiveStreamMgr->GetDeviceByIndex(i);
        if (!s)
            continue;
        ImGui::PushID(i);
        const StreamState st = s->State();
        const bool active = st == StreamState::Connecting || st == StreamState::Connected
            || st == StreamState::Closing || s->isStreaming.load();
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted(s->name);
        ImGui::TextDisabled("%s", s->GetUrl().c_str());
        if (st == StreamState::Failed)
        {
            const std::string err = s->GetLastErrorMsg();
            if (!err.empty())
                ImGui::TextColored(UI::Color::DangerV4(), "%s", err.c_str());
        }
        ImGui::TableSetColumnIndex(1);
        ImGui::TextUnformatted(s->GetTransportName().c_str());
        ImGui::TableSetColumnIndex(2);
        ImGui::TextColored(StreamStateColor(st), "%s", StreamStateText(st));
        if (st == StreamState::Connecting && s->GetConnectTotal() > 0)
            ImGui::TextDisabled("%d/%d", s->GetConnectAttempt(), s->GetConnectTotal());
        ImGui::TableSetColumnIndex(3);
        if (s->IsReady())
            ImGui::Text("%dx%d @ %d", s->GetWidth(), s->GetHeight(), s->GetFPS());
        else
            ImGui::TextDisabled("--");
        ImGui::TableSetColumnIndex(4);
        if (active)
        {
            if (ImGui::SmallButton(TR("Stop")))
                s->StopAutoReconnect();
        }
        else
        {
            if (ImGui::SmallButton(TR("Start")))
                s->TryOpen(s->retry > 0 ? s->retry : 2, 800);
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
}
// ---- 发送控制：每个协议、每一帧 ----
void RuntimePanel::DrawSendControl()
{
    size_t sendCount = 0;
    for (const auto& p : m_Pipelines)
    {
        if (!p.protocols.empty())
            for (const auto& pb : p.protocols)
            {
                sendCount += pb.frames.size();
                if (pb.type != "raw" && !pb.sourcePath.empty())
                {
                    auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                    if (binding)
                        sendCount += binding->actions.size();
                }
            }
        else sendCount += p.frames.size();
    }
    if (sendCount == 0) sendCount = m_Bundle.frames.size();
    SectionTitle(TR("SEND FRAMES"), std::to_string(sendCount).c_str());
    if (m_Bundle.protocols.empty() && m_Bundle.frames.empty())
    {
        ImGui::TextDisabled("%s", TR("No send frames configured."));
        return;
    }
    std::map<std::string, double> outs;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        auto readLatest = [&](const std::string& id, double& v) {
            channels::Snapshot s;
            if (!hub.Latest(id, s)) return false;
            if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                std::memcpy(&v, s.data.data(), sizeof(double));
            else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
            {
                int64_t i = 0; std::memcpy(&i, s.data.data(), sizeof(int64_t)); v = (double)i;
            }
            else if (!s.data.empty()) v = s.data[0] ? 1.0 : 0.0;
            else return false;
            return true;
        };
        for (const auto& p : m_Pipelines)
        {
            if (!p.protocols.empty())
            {
                for (const auto& pb : p.protocols)
                {
                    const std::string ns = pb.key.empty() ? p.protocolKey : pb.key;
                    for (const auto& frame : pb.frames)
                        for (const auto& field : frame.fields)
                        {
                            double v = 0.0;
                            if (readLatest(SystemRoot(m_Bundle) + "/protocol/" + ns + "/" + frame.name + "/" + field.name, v))
                                outs[ns + "." + frame.name + "." + field.name] = v;
                        }
                }
            }
            else
            {
                for (const auto& frame : p.frames)
                    for (const auto& field : frame.fields)
                    {
                        double v = 0.0;
                        if (readLatest(SystemRoot(m_Bundle) + "/protocol/" + p.protocolKey + "/" + frame.name + "/" + field.name, v))
                            outs[p.protocolKey + "." + frame.name + "." + field.name] = v;
                    }
            }
        }
    }
    auto drawFrame = [&](const std::string& ns, proto::Frame& f, int& enFlag)
        {
            ImGui::PushID((ns + "/" + f.name).c_str());
            bool en = enFlag != 0;
            if (ImGui::Checkbox("##en", &en))
            {
                enFlag = en ? 1 : 0;
                f.enabled = en;
                RestartIfRunning();
            }
            ImGui::SameLine();
            const std::string openKey = ns + "/" + f.name;
            const auto oit = m_FrameOpen.find(openKey);
            ImGui::SetNextItemOpen(oit != m_FrameOpen.end() && oit->second, ImGuiCond_Always);
            const bool open = ImGui::TreeNodeEx(f.name.c_str(),
                ImGuiTreeNodeFlags_SpanAvailWidth,
                "%s", f.name.c_str());
            m_FrameOpen[openKey] = open;
            ImGui::SameLine();
            ImGui::TextDisabled("%dB  %dHz  %d fields",
                proto::Model::FrameSize(f), SendFreqHz(), (int)f.fields.size());
            if (open)
            {
                const std::string frameId = SystemRoot(m_Bundle) + "/link/" +
                    (ns.empty() ? LinkKey(m_Bundle) : ns) + "/" + f.name + "/frame";
                channels::Snapshot fs;
                if (channels::ChannelHub::Get().Latest(frameId, fs) && !fs.data.empty())
                {
                    ImGui::TextDisabled("%s", TR("FULL FRAME"));
                    std::string hex;
                    hex.reserve(fs.data.size() * 3);
                    char b[4] = {};
                    for (uint8_t v : fs.data)
                    {
                        std::snprintf(b, sizeof(b), "%02X ", v);
                        hex += b;
                    }
                    ImGui::TextWrapped("%s", hex.c_str());
                }
                for (const auto& fld : f.fields)
                {
                    if (fld.source != proto::FieldSource::Writable)
                        continue;
                    const std::string key = (ns.empty() ? std::string() : ns + ".") + f.name + "." + fld.name;
                    ImGui::TextDisabled("%s", fld.name.c_str());
                    ImGui::SameLine(ImGui::GetContentRegionMax().x - 80.0f);
                    const auto it = outs.find(key);
                    if (it == outs.end())
                        ImGui::TextDisabled("--");
                    else
                        ImGui::TextUnformatted(ValueText(fld, it->second).c_str());
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        };
    if (!m_Bundle.protocols.empty())
    {
        if (m_FrameEnabledByProto.size() != m_Bundle.protocols.size())
            m_FrameEnabledByProto.resize(m_Bundle.protocols.size());
        for (size_t pi = 0; pi < m_Bundle.protocols.size(); ++pi)
        {
            project::ProtocolBound& pb = m_Bundle.protocols[pi];
            ImGui::PushID((int)pi);
            ImGui::TextDisabled("%s  ·  %s", pb.key.c_str(), TransportLabel(pb.transport));
            if (pb.type != "raw" && !pb.sourcePath.empty())
            {
                auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                if (binding)
                {
                    const std::string base = SystemRoot(m_Bundle) + "/protocol/" +
                        pb.key + "/";
                    for (const auto& action : binding->actions)
                    {
                        const std::string channelId = base + ProtocolChannelPath(action.id);
                        channels::Snapshot snapshot;
                        const bool hasValue = channels::ChannelHub::Get().Latest(channelId, snapshot);
                        ImGui::PushID(action.id.c_str());
                        ImGui::TreeNodeEx(action.name.c_str(),
                            ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
                            ImGuiTreeNodeFlags_SpanAvailWidth);
                        ImGui::SameLine();
                        ImGui::TextDisabled("%s  %s", action.description.c_str(),
                            hasValue ? TR("configured") : TR("waiting"));
                        ImGui::PopID();
                    }
                }
            }
            std::vector<int>& enabled = m_FrameEnabledByProto[pi];
            if (enabled.size() != pb.frames.size())
                enabled.assign(pb.frames.size(), 1);
            for (size_t i = 0; i < pb.frames.size(); ++i)
                drawFrame(pb.key, pb.frames[i], enabled[i]);
            ImGui::PopID();
        }
        return;
    }
    if (m_FrameEnabled.size() != m_Bundle.frames.size())
        m_FrameEnabled.assign(m_Bundle.frames.size(), 1);
    for (size_t i = 0; i < m_Bundle.frames.size(); ++i)
    {
        int en = m_FrameEnabled[i];
        drawFrame(m_Bundle.protocolKey, m_Bundle.frames[i], en);
        m_FrameEnabled[i] = en;
    }
}
void RuntimePanel::DrawSensor()
{
    const std::string cur = CurPipeline();
    const drive::Stats st = drive::GetStatsNamed(cur);
    char note[64] = {};
    std::snprintf(note, sizeof(note), "RX %lld", st.recv);
    SectionTitle(TR("TELEMETRY"), note);
    ImGui::TextDisabled("%s", TR("Age > 1.0 s is stale."));
    std::map<std::string, double> rx;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        const std::string sys = SystemRoot(m_Bundle);
        for (const auto& pb : m_Bundle.protocols)
        {
            const std::string ns = pb.key.empty() ? m_Bundle.protocolKey : pb.key;
            for (const auto& frame : pb.rxFrames)
                for (const auto& field : frame.fields)
                {
                    channels::Snapshot s;
                    if (!hub.Latest(sys + "/protocol/" + ns + "/" + frame.name + "/" + field.name, s))
                        continue;
                    double v = 0.0;
                    if (s.type == channels::Type::F64 && s.data.size() >= sizeof(double))
                        std::memcpy(&v, s.data.data(), sizeof(double));
                    else if (s.type == channels::Type::I64 && s.data.size() >= sizeof(int64_t))
                    {
                        int64_t i = 0; std::memcpy(&i, s.data.data(), sizeof(int64_t)); v = (double)i;
                    }
                    else if (!s.data.empty()) v = s.data[0] ? 1.0 : 0.0;
                    rx[ns + "." + frame.name + "." + field.name] = v;
                }
        }
    }
    const std::map<std::string, double> ages = drive::GetReceivedAgesNamed(cur);
    bool any = false;
    if (!m_Bundle.protocols.empty())
    {
        for (const auto& pb : m_Bundle.protocols)
        {
            ImGui::TextDisabled("%s", pb.key.c_str());
            if (pb.type != "raw" && !pb.sourcePath.empty())
            {
                auto binding = protocol_runtime::Manager::Get().FindBinding(pb.sourcePath);
                if (!binding)
                    continue;
                const auto vals = protocol_runtime::Manager::Get().Values(pb.sourcePath);
                const auto texts = protocol_runtime::Manager::Get().TextValues(pb.sourcePath);
                std::map<std::string, std::vector<const protocol_runtime::Field*>> groups;
                for (const auto& field : binding->fields)
                {
                    const size_t dot = field.id.find('.');
                    const std::string group = dot == std::string::npos
                        ? field.message : field.id.substr(0, dot);
                    groups[group].push_back(&field);
                }
                for (const auto& group : groups)
                {
                    ImGui::PushID(group.first.c_str());
                    if (ImGui::TreeNodeEx(group.first.c_str(),
                        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
                    {
                        for (const protocol_runtime::Field* field : group.second)
                        {
                            ImGui::TextDisabled("%s", field->name.c_str());
                            ImGui::SameLine(ImGui::GetContentRegionMax().x - 110.0f);
                            if (field->valueType == RUI_VALUE_STRING)
                            {
                                const auto it = texts.find(field->id);
                                ImGui::TextUnformatted(it == texts.end() ? "--" : it->second.c_str());
                            }
                            else
                            {
                                const auto it = vals.find(field->id);
                                if (it == vals.end())
                                    ImGui::TextDisabled("--");
                                else if (field->valueType == RUI_VALUE_BOOL)
                                    ImGui::TextUnformatted(it->second != 0.0 ? "true" : "false");
                                else
                                    ImGui::Text("%.3f", it->second);
                                if (it != vals.end() && !field->unit.empty())
                                {
                                    ImGui::SameLine();
                                    ImGui::TextDisabled("%s", field->unit.c_str());
                                }
                            }
                        }
                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }
                any = true;
                continue;
            }
            DrawSignalTable(pb.rxFrames, rx, pb.key, &ages);
            any = true;
        }
    }
    else
    {
        DrawSignalTable(m_Bundle.rxFrames, rx, std::string(), &ages);
        any = true;
    }
    if (!any)
        ImGui::TextDisabled("%s", TR("No receive fields configured."));
}
// ---- 图变量 ----
void RuntimePanel::DrawGraphVariables()
{
    std::vector<drive::GlobalSnapshot> vars;
    {
        channels::ChannelHub& hub = channels::ChannelHub::Get();
        const std::string sys = SystemRoot(m_Bundle);
        for (const auto& gv : m_Bundle.globals)
        {
            if (!gv.visible)
                continue;
            drive::GlobalSnapshot s;
            s.name = gv.name;
            s.type = gv.type;
            s.value = gv.value;
            s.labels = gv.enumLabels;
            channels::Snapshot snap;
            if (hub.Latest(sys + "/graph/" + gv.name, snap) && !snap.data.empty())
            {
                if (snap.type == channels::Type::F64 && snap.data.size() >= sizeof(double))
                    std::memcpy(&s.value, snap.data.data(), sizeof(double));
                else if (snap.type == channels::Type::I64 && snap.data.size() >= sizeof(int64_t))
                {
                    int64_t i = 0; std::memcpy(&i, snap.data.data(), sizeof(int64_t)); s.value = (double)i;
                }
                else
                    s.value = snap.data[0] ? 1.0 : 0.0;
            }
            vars.push_back(std::move(s));
        }
    }
    SectionTitle(TR("GRAPH VARIABLES"));
    if (vars.empty())
    {
        ImGui::TextDisabled("%s", TR("No visible graph variables."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##globals", 3, flags))
    {
        ImGui::TableSetupColumn(TR("Variable"), ImGuiTableColumnFlags_WidthStretch, 1.8f);
        ImGui::TableSetupColumn(TR("Value"), ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableHeadersRow();
        for (const auto& gv : vars)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(gv.name.c_str());
            ImGui::TableSetColumnIndex(1);
            if (gv.type == 2)
                ImGui::TextColored(gv.value >= 0.5f ? UI::Color::SuccessV4() : UI::Color::DangerV4(),
                    "%s", gv.value >= 0.5f ? "True" : "False");
            else if (gv.type == 3)
            {
                const int iv = (int)gv.value;
                if (iv >= 0 && (size_t)iv < gv.labels.size())
                    ImGui::TextUnformatted(gv.labels[(size_t)iv].c_str());
                else
                    ImGui::Text("%d", iv);
            }
            else if (gv.type == 1)
                ImGui::Text("%d", (int)gv.value);
            else
                ImGui::Text("%.3f", gv.value);
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", GlobalTypeName(gv.type));
        }
        ImGui::EndTable();
    }
}
// ---- 输入设备 ----
void RuntimePanel::DrawInputs()
{
    SectionTitle(TR("INPUT DEVICES"), std::to_string(m_Bundle.inputs.size()).c_str());
    if (m_Bundle.inputs.empty())
    {
        ImGui::TextDisabled("%s", TR("No input devices in this project."));
        return;
    }
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##inputs", 5, flags))
    {
        ImGui::TableSetupColumn(TR("Input"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(TR("Type"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
        ImGui::TableSetupColumn(TR("Device"), ImGuiTableColumnFlags_WidthFixed, 60.0f);
        ImGui::TableSetupColumn(TR("Axes"), ImGuiTableColumnFlags_WidthFixed, 44.0f);
        ImGui::TableSetupColumn(TR("Buttons"), ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableHeadersRow();
        for (const auto& ib : m_Bundle.inputs)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(ib.name.c_str());
            if (!ib.source.kind.empty())
                ImGui::TextDisabled("%s #%d", ib.source.kind.c_str(), ib.source.index);
            ImGui::TableSetColumnIndex(1); ImGui::TextDisabled("%s", ib.inputType.c_str());
            ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("%s", ib.device.c_str());
            ImGui::TableSetColumnIndex(3); ImGui::Text("%d", (int)ib.axes.size());
            ImGui::TableSetColumnIndex(4); ImGui::Text("%d", (int)ib.buttons.size());
        }
        ImGui::EndTable();
    }
}
// ---- 工作区资源 ----
void RuntimePanel::DrawResources()
{
    SectionTitle(TR("WORKSPACE RESOURCES"));
    const ImGuiTableFlags flags = ImGuiTableFlags_RowBg
        | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##resources", 3, flags))
    {
        ImGui::TableSetupColumn(TR("Kind"), ImGuiTableColumnFlags_WidthFixed, 72.0f);
        ImGui::TableSetupColumn(TR("File"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(TR("Status"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
        const std::filesystem::path dir = std::filesystem::u8path(m_ProjectPath).parent_path();
        auto row = [&](const char* kind, const std::string& file) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0); ImGui::TextDisabled("%s", kind);
            ImGui::TableSetColumnIndex(1); ImGui::TextUnformatted(file.empty() ? "-" : file.c_str());
            ImGui::TableSetColumnIndex(2);
            std::error_code ec;
            const bool ok = !file.empty() && std::filesystem::exists(dir / std::filesystem::u8path(file), ec);
            ImGui::TextColored(ok ? UI::Color::SuccessV4() : UI::Color::DangerV4(),
                "%s", ok ? TR("OK") : TR("Missing"));
            };
        row(TR("Logic"), m_Bundle.graphFile);
        row(TR("Video"), m_VideoFile);
        for (const auto& pb : m_Bundle.protocols)
        {
            row(TR("Protocol"), pb.file);
        }
        for (const auto& s : m_Streams)
            row(TR("Stream"), s.streamFile);
        ImGui::EndTable();
    }
}
