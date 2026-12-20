// ============================================================================
// File   : Robot-UI/src/ui/panels/RuntimeChannelSync.cpp
// Module : UI / Panels
// Brief  : 实现运行时面板向 ChannelHub 声明项目通道并持续发布实时遥测数据
// Details:
//   - 实现 DeclareProjectChannels，声明链路、协议帧字段/动作、输入及流通道元数据
//   - 实现 PublishChannels，汇集链路统计、协议值、视频帧率、UI 帧率与图全局变量发布
//   - 读取协议可写动作通道快照变化并通过 QueueAction 下发至运行时
// ============================================================================
#include "ui/panels/RuntimePanel.h"
#include "ui/panels/RuntimePanelInternal.h"
#include "model/StreamModel.h"
#include "platform/DirectoryWatcher.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/bus/RobotStateView.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "runtime/input/InputRuntime.h"
#include "runtime/video/VideoRuntime.h"
#include "Walnut/Core/Log.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>

using namespace runtimepanel_internal;

// ----------------------------------------------------------------------------
// 通道声明与对齐
// ----------------------------------------------------------------------------
// 向 ChannelHub 声明项目通道元数据并在结束后清理过期前缀通道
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
        {
            for (const auto& pb : p.protocols)
                if (pb.type.empty() || pb.type == "raw")
                    declareFrameBytes(pb.frames);
        }
        else
            declareFrameBytes(p.frames);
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
                            // 记录可写动作初始序列号基线用于后续变更检测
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
    for (const auto& s : m_Streams)
    {
        const std::string base = sys + "/stream/" + s.name + "/";
        declare(base + "state", channels::Type::String, channels::Kind::Gauge, {}, "流状态");
        declare(base + "fps", channels::Type::I64, channels::Kind::Gauge, "fps", "流帧率");
        declare(base + "last_error", channels::Type::String, channels::Kind::Gauge, {}, "流最后错误");
    }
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
    declare(sys + "/robot/mode", channels::Type::String, channels::Kind::Gauge, {}, "机器人模式");
    declare(sys + "/robot/linked", channels::Type::Bool, channels::Kind::Gauge, {}, "链路已连接");
    declare(sys + "/robot/connections", channels::Type::I64, channels::Kind::Gauge, {}, "连接数");
    declare(sys + "/perf/ui_fps", channels::Type::F64, channels::Kind::Gauge, "fps", "UI 帧率");
    declare(sys + "/perf/frame_ms", channels::Type::F64, channels::Kind::Gauge, "ms", "UI 帧时间");
    declare(sys + "/video/running", channels::Type::Bool, channels::Kind::Gauge, {}, "视频图运行中");
    declare(sys + "/video/fps", channels::Type::F64, channels::Kind::Gauge, "fps", "视频总帧率");
    declare(sys + "/video/frames", channels::Type::I64, channels::Kind::Counter, {}, "预览帧总数");
    // 全量声明仅清理过期 protocol 通道，局部刷新按指定前缀对齐
    if (onlyPrefix.empty())
        hub.ReconcilePrefix(sys + "/protocol/", frameIds);
    else
        hub.ReconcilePrefix(onlyPrefix, declared);
}

// ----------------------------------------------------------------------------
// 运行时通道发布
// ----------------------------------------------------------------------------
// 轮询各运行时模块状态与数值变更并同步发布至 ChannelHub
void RuntimePanel::PublishChannels()
{
    // 发布周期内顺带轮询文档重载与文件监听变更请求
    TickDocumentReloads();
    if (m_Watcher && m_Watcher->ConsumeChange() && m_OnReloadRequest)
        m_OnReloadRequest();
    channels::ChannelHub& hub = channels::ChannelHub::Get();
    const std::string sys = SystemRoot(m_Bundle);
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
            // 过滤非 raw 类型化协议的输出键以避免与宿主协议通道重复发布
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
            // 对比本地缓存实现变更去重并按值类型发布宿主协议字段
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
                // 首帧仅建立序列号基线不触发写入，序列递增时解包并下发协议动作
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
        // 仅在链路错误文本变化时发布事件，错误清空时复位去重缓存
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
    const VideoRuntime* video = VideoRuntime::Active();
    hub.PublishBool(sys + "/video/running", video && video->IsRunning(),
        { channels::Kind::Gauge, "视频图运行中", 0.0f });
    if (video && video->IsRunning())
    {
        // 基于静态跨帧计数与 ImGui 时钟增量计算预览及总视频帧率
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
            // 图全局变量 type 为 2 时按 0.5 阈值映射为布尔通道发布
            if (gv.type == 2)
                hub.PublishBool(base, gv.value >= 0.5,
                    { channels::Kind::Gauge, "图全局变量", 0.0f });
            else
                hub.PublishF64(base, gv.value, "",
                    { channels::Kind::Gauge, "图全局变量", 0.0f });
        }
    }
}
