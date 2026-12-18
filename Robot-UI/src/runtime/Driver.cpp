// ==========================================================================
// Driver.cpp — 链路驱动线程：求值、组帧、收发
// ==========================================================================
#include "Driver.h"
#include "Link.h"
#include "TelemetryStore.h"
#include "ChannelHub.h"
#include "ProtocolRuntime.h"
#include "..\model\Protocol.h"
#include "..\model\ProtocolStream.h"
#include "..\model\Project.h"
#include "..\core\RuntimeManager.h"
#include "../graph/LogicGraph.h"         // 旧编辑器/求值器（41 种节点类型）
#include "Walnut/Core/Log.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
static std::string WritableGraphKey(const std::string& id)
{
    const size_t p = id.find("/protocol/");
    if (p == std::string::npos)
        return id;
    std::string rest = id.substr(p + 10);
    for (char& c : rest)
        if (c == '/') c = '.';
    return rest;
}
static std::string ProtocolChannelPath(const std::string& id)
{
    std::string out = id;
    for (char& c : out)
        if (c == '.')
            c = '/';
    return out;
}

namespace drive
{
    namespace
    {
        // 一条链路 = 一个 DriveState + 一个线程。原来这些是文件级全局，
        // 两条链路会互相覆盖；现在每个实例各持一份。
        struct DriveState
        {
            std::string                   name;
            std::vector<std::jthread>     threads;   // 0=求值+首协议，其余=纯发送
            // 每端口独立统计（一个协议一个），便于区分"哪一路没发出去"
            struct PortStat
            {
                std::string            name;
                std::atomic<long long> frames{ 0 };
                std::atomic<long long> errors{ 0 };
                std::atomic<long long> recv{ 0 };
                std::atomic<int>       lastSize{ 0 };
                std::atomic<long long> txBytes{ 0 };
                std::atomic<long long> rxBytes{ 0 };
                struct FrameCounter { long long frames = 0; long long bytes = 0; int lastSize = 0; };
                std::mutex frameMutex;
                std::map<std::string, FrameCounter> txFrames, rxFrames;
                std::map<std::string, std::vector<uint8_t>> lastTx, lastRx;
            };
            std::vector<std::shared_ptr<PortStat>> ports;
            std::atomic<bool>             run{ false };
            std::atomic<bool>             running{ false };
            std::atomic<bool>             preview{ false };
            std::atomic<int>              connectedPorts{ 0 };  // 已成功握手/打开端口的线程数
            std::atomic<int>              connectingPorts{ 0 }; // 正在连接的线程数
            std::atomic<int>              failedPorts{ 0 };     // 连接失败的线程数（本轮）
            std::mutex                    keyMutex;
            std::map<std::string, double> keys;
            std::atomic<long long>        frames{ 0 };
            std::atomic<long long>        errors{ 0 };
            std::atomic<long long>        recv{ 0 };
            std::atomic<int>              lastSize{ 0 };
            std::atomic<long long>        txBytes{ 0 };
            std::atomic<long long>        rxBytes{ 0 };
            std::atomic<long long>        lastTxMs{ 0 };
            std::atomic<long long>        lastRxMs{ 0 };
            std::atomic<long long>        lastResponseMs{ -1 };
            std::atomic<double>           respMean{ 0.0 };
            std::atomic<double>           respVar{ 0.0 };
            std::atomic<int>              respCount{ 0 };
            std::mutex                    errMutex;
            std::string                   lastError;
            std::mutex                    recvMutex;
            std::map<std::string, double> recvValues;
            std::map<std::string, long long> recvTimes;
            std::mutex                    globalMutex;
            std::vector<GlobalSnapshot>   globals;
            std::mutex                    outMutex;
            std::map<std::string, double> outValues;
            std::vector<std::pair<std::string, std::string>> runtimeProtocols; // (type, path)
            // ---- 求值策略 ----
            std::atomic<int>              policy{ 0 };      // 0=OnChange 1=Always 2=Manual
            std::atomic<int>              forceEvals{ 0 };  // Simulate：强制求值 N 次
            std::atomic<bool>             tickRequired{ false };
            std::atomic<long long>        evals{ 0 };
            std::atomic<long long>        skips{ 0 };
            long long                     rateSampleMs = 0;
            long long                     rateFrames = 0;
            long long                     rateRecv = 0;
            long long                     rateErrors = 0;
            long long                     rateEvals = 0;
            long long                     rateTxBytes = 0;
            long long                     rateRxBytes = 0;
            double                        rateTx = 0.0;
            double                        rateRx = 0.0;
            double                        rateErr = 0.0;
            double                        rateEval = 0.0;
            double                        rateTxKb = 0.0;
            double                        rateRxKb = 0.0;
            std::map<std::string, double> lastKeys;
            std::map<std::string, double> lastOuts;
            bool                          logStats = false;
        };
        // 注册表：链路名 → 实例（没有"当前实例"这种隐式全局）
        std::mutex g_RegMutex;
        std::map<std::string, std::unique_ptr<DriveState>> g_Instances;
        // 按名字取实例（不存在则创建）；调用者需持有 g_RegMutex
        DriveState& GetOrCreateLocked(const std::string& name)
        {
            auto it = g_Instances.find(name);
            if (it != g_Instances.end())
                return *it->second;
            auto st = std::make_unique<DriveState>();
            st->name = name;
            DriveState& ref = *st;
            g_Instances[name] = std::move(st);
            return ref;
        }
        long long NowMs()
        {
            using namespace std::chrono;
            return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        }
        void SetLastError(DriveState& st, const std::string& e)
        {
            std::lock_guard<std::mutex> lk(st.errMutex);
            st.lastError = e;
        }
        void Loop(DriveState& st, project::GraphBundle graph, std::string host, int port, int hz,
            bool isEvalOwner, std::shared_ptr<DriveState::PortStat> ps,
            bool preview, std::stop_token stop)
        {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            {
                WL_ERROR_TAG("DRIVE", "WSAStartup failed");
                st.running = false;
                st.run = false;
                return;
            }
            const bool useSerial = (graph.transport == "serial");
            (void)useSerial;
            const bool typedProtocol = !graph.protocolType.empty() && graph.protocolType != "raw";

            Link link;
            link.SetPreview(preview);
            bool portConnected = false;
            if (typedProtocol)
            {
                auto binding = protocol_runtime::Manager::Get().FindBinding(graph.protocolPath);
                bool runtimeRunning = false;
                if (binding)
                {
                    std::lock_guard<std::mutex> lock(binding->mutex);
                    runtimeRunning = binding->running;
                }
                if (preview)
                {
                    // 预览/模拟只跑 logic：没有 ProtocolRuntime 连接和插件收发。
                    ++st.connectedPorts;
                    portConnected = true;
                    WL_INFO_TAG("DRIVE", "typed protocol '{}' preview: 仅 logic 求值，不建立连接通道 type={} path={}",
                        graph.protocolKey, graph.protocolType, graph.protocolPath);
                }
                else if (!runtimeRunning)
                {
                    ++st.failedPorts;
                    SetLastError(st, "protocol runtime not running: " + graph.protocolPath);
                    WSACleanup();
                    st.running = false;
                    st.run = false;
                    return;
                }
                else
                {
                    ++st.connectedPorts;
                    portConnected = true;
                    WL_INFO_TAG("DRIVE", "typed protocol '{}' uses ProtocolRuntime type={} path={}",
                        graph.protocolKey, graph.protocolType, graph.protocolPath);
                }
            }
            else
            {
                Endpoint endpoint;
                endpoint.host = host;
                endpoint.port = port;
                endpoint.comPort = graph.comPort;

                ConnectOptions options;
                options.attempts = std::max(1, std::min(20,
                    graph.connectRetry > 0 ? graph.connectRetry : graph.retryCount));
                options.retryIntervalMs = 1000;
                options.timeoutMs = 3000;
                options.localPort = graph.localPort;
                options.serial.baudRate = graph.baudRate;
                options.serial.dataBits = graph.dataBits;
                options.serial.stopBits = graph.stopBits;
                options.serial.parity = graph.parity;

                ++st.connectingPorts;
                if (!link.Connect(graph.transport, endpoint, options, stop))
                {
                    --st.connectingPorts;
                    // 用户主动 Stop 不算失败；真正的连接失败才标记 Failed
                    if (!stop.stop_requested())
                    {
                        ++st.failedPorts;
                        SetLastError(st, "connect failed: " + host + ":" + std::to_string(port));
                    }
                    WSACleanup();
                    st.running = false;
                    st.run = false;
                    return;
                }
                --st.connectingPorts;
                ++st.connectedPorts;
                portConnected = true;
            }
            proto::Model pm;
            WL_INFO_TAG("DRIVE", "帧：发送 {} 条，接收 {} 条", (int)graph.frames.size(), (int)graph.rxFrames.size());
            const int periodMs = (hz > 0) ? (1000 / hz) : 10;
            // 求值交给旧 LogicGraph（41 种节点类型、与旧软件行为一致）
            LogicGraph ng;
            {
                const std::string yaml = project::GraphToYaml(graph);
                if (!ng.LoadGraphData(yaml))
                {
                    WL_ERROR_TAG("DRIVE", "图加载失败：{} 节点 / {} 连线", (int)graph.nodes.size(), (int)graph.links.size());
                    if (portConnected)
                        --st.connectedPorts;
                    ++st.failedPorts;
                    link.Close();
                    WSACleanup();
                    st.running = false;
                    st.run = false;
                    return;
                }
                ng.SetRunning(true);
                WL_INFO_TAG("DRIVE", "图加载：{} 节点 / {} 连线 / {} 全局变量",
                    (int)graph.nodes.size(), (int)graph.links.size(), (int)graph.globals.size());
                // 静态判定：图里是否有"时间/状态相关"节点，这类图不能跳过求值
                // 注意：旧格式每个节点都带 state_f（通常全 0），只有非零才说明真的带状态
                const auto hasNonZeroState = [](const std::vector<double>& v) {
                    for (double d : v)
                        if (d != 0.0)
                            return true;
                    return false;
                };
                bool tickReq = false;
                for (const auto& n : graph.nodes)
                {
                    if (hasNonZeroState(n.stateF) ||
                        n.type == project::kNodeRisingEdge ||
                        n.type == project::kNodeGlobalWrite ||
                        n.type == project::kNodeShortcut ||
                        n.type == project::kNodeTriggerTable ||
                        n.type == project::kNodeRxSource)
                    {
                        tickReq = true;
                        break;
                    }
                }
                st.tickRequired = tickReq;
                if (isEvalOwner)
                {
                    st.lastKeys.clear();
                    st.lastOuts.clear();
                }
                if (tickReq)
                    WL_INFO_TAG("DRIVE", "图含状态/时间相关节点，求值策略强制为每 tick");
                else
                    WL_INFO_TAG("DRIVE", "图无状态节点：默认仅在输入变化时求值（OnChange）");
            }
            WL_INFO_TAG("DRIVE", "start -> {}:{} @{}Hz  graph='{}' 协议 {} 行 {} 字节  policy={} tickRequired={}",
                host, port, hz, graph.name, graph.rows, graph.bytes,
                st.policy.load(), (int)st.tickRequired.load());
            st.running = true;
            // 协议侧的流式切帧：按 .protocol 的 fixed 字段锚点从字节流里取帧；
            // UDP 一包一块（包尾丢弃），TCP/串口跨 read 保留。
            proto::FrameStream rxStream(pm, graph.rxFrames, graph.transport == "udp");
            const bool traceRx = std::getenv("ROBOTUI_DRIVE_TRACE") != nullptr;
            if (!graph.rxFrames.empty() && !rxStream.Valid())
                WL_WARN_TAG("DRIVE", "接收流不可用: {}", rxStream.Error());
            std::map<std::string, double> lastActionValues;
            auto next = std::chrono::steady_clock::now();
            while (st.run.load() && !stop.stop_requested())
            {
                const auto now = std::chrono::steady_clock::now();
                if (now < next)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                next = now + std::chrono::milliseconds(periodMs);
                std::map<std::string, double> keys;
                {
                    std::lock_guard<std::mutex> lock(st.keyMutex);
                    keys = st.keys;
                }
                for (const auto& kv : channels::ChannelHub::Get().WritableValues())
                    keys[WritableGraphKey(kv.first)] = kv.second;
                // 协议遥测值仍进入求值键，用于输入变化时触发图求值；
                // 它们不会因此出现在 Inputs 页（Inputs 只列宿主输入设备字段）。
                if (!preview)
                {
                    for (const auto& pb : graph.protocols)
                    {
                        if (pb.type.empty() || pb.type == "raw")
                            continue;
                        const auto values = protocol_runtime::Manager::Get().Values(pb.sourcePath);
                        for (const auto& kv : values)
                            keys[pb.key + "." + kv.first] = kv.second;
                    }
                }
                // ---- 求值策略：输入没变且图无状态节点时，跳过求值、复用上一 tick 的输出 ----
                const int  policy = st.policy.load();
                const bool changed = isEvalOwner && (keys != st.lastKeys);
                const bool force = st.forceEvals.load() > 0;
                const bool needEval = force
                    || policy == 1
                    || (policy == 0 && (changed || st.tickRequired.load()))
                    // Manual：先用一次求值拿到初值，否则首 tick 没有可发送的字段
                    || (policy == 2 && st.lastOuts.empty());
                std::map<std::string, double> fields;
                if (!isEvalOwner)
                {
                    // 非求值线程：直接复用 owner 发布的输出（同一 tick 语义）
                    std::lock_guard<std::mutex> lk(st.outMutex);
                    fields = st.outValues;
                    if (fields.empty())
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        continue;
                    }
                }
                else if (needEval)
                {
                    if (force)
                        st.forceEvals.fetch_sub(1);
                    st.lastKeys = keys;
                    std::map<std::string, float> keysF;
                    for (const auto& kv : keys)
                        keysF[kv.first] = (float)kv.second;
                    const auto outs = ng.Evaluate(keysF);   // 旧求值器
                    st.lastOuts.clear();
                    for (const auto& kv : outs)
                    {
                        fields[kv.first] = (double)kv.second;
                        st.lastOuts[kv.first] = (double)kv.second;
                    }
                    ++st.evals;
                    // 发布本 tick 的输出：非 owner 端口与运行面板都从这里读
                    {
                        std::lock_guard<std::mutex> lk(st.outMutex);
                        st.outValues = fields;
                    }
                    // 可见全局变量的当前值（运行状态面板用）
                    {
                        std::lock_guard<std::mutex> lk(st.globalMutex);
                        st.globals.clear();
                        for (const auto& gv : ng.GetGlobals())
                        {
                            if (!gv.visible)
                                continue;
                            GlobalSnapshot s;
                            s.name = gv.name;
                            s.value = (double)gv.value;
                            s.type = (int)gv.type;
                            s.labels = gv.enumLabels;
                            st.globals.push_back(std::move(s));
                        }
                    }
                    // 发送字段的当前值（执行器面板用）
                    {
                        std::lock_guard<std::mutex> lk(st.outMutex);
                    }
                    if (fields.empty())
                    {
                        ++st.errors;
                        continue;
                    }
                }
                else
                {
                    // 跳过求值：沿用上一 tick 的输出，帧流不中断
                    fields = st.lastOuts;
                    ++st.skips;
                    if (fields.empty())
                        continue;
                }
                // 诊断：ROBOTUI_DRIVE_STATS=1 时每 3 秒打一行（evals / skipped / frames）
                if (st.logStats)
                {
                    static auto lastStat = std::chrono::steady_clock::now();
                    const auto nowStat = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(nowStat - lastStat).count() >= 3000)
                    {
                        lastStat = nowStat;
                        WL_INFO_TAG("DRIVE", "evals {} / skipped {} / frames {}",
                            st.evals.load(), st.skips.load(), st.frames.load());
                    }
                        for (const auto& portStat : st.ports)
                            WL_INFO_TAG("DRIVE", "  port {}: frames {} errors {} recv {}",
                                portStat->name, portStat->frames.load(), portStat->errors.load(), portStat->recv.load());
                }
                // 插件协议的动作输出：值变化时投递到宿主 ProtocolRuntime 队列，
                // 由 UI 线程调用插件方法执行（不直接跨线程调用插件）。
                if (typedProtocol)
                {
                    auto binding = protocol_runtime::Manager::Get().FindBinding(graph.protocolPath);
                    if (binding)
                    {
                        const auto actions = binding->actions;
                        for (const auto& action : actions)
                        {
                            const std::string target = graph.protocolKey + "." + action.id;
                            const auto outIt = fields.find(target);
                            if (outIt == fields.end())
                                continue;
                            const double value = outIt->second;
                            const auto prevIt = lastActionValues.find(action.id);
                            bool fire = false;
                            if (prevIt == lastActionValues.end())
                                fire = std::fabs(value) > 1e-9;
                            else
                                fire = std::fabs(prevIt->second - value) > 1e-9;
                            if (fire)
                            {
                                lastActionValues[action.id] = value;
                                if (std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE"))
                                    WL_INFO_TAG("DRIVE", "typed action fire {} value={}",
                                        action.id, value);
                                // Logic 输出与数据流/插件写入走同一个 writable 字段。
                                const std::string channelId = graph.name + "/protocol/" +
                                    graph.protocolKey + "/" + ProtocolChannelPath(action.id);
                                std::string writeError;
                                if (!channels::ChannelHub::Get().Write(channelId,
                                    channels::Type::F64, &value, sizeof(value), &writeError))
                                {
                                    // 无 ChannelHub 绑定（例如无面板的纯 Logic 预览）时保留
                                    // 直接调用，保证 Logic 动作仍然可用。
                                    protocol_runtime::Manager::Get().QueueAction(
                                        graph.protocolPath, action.id, value);
                                }
                            }
                        }
                    }
                }
                // 逐帧组包发送：一条 comm 里的发送帧全都要发（旧软件就是这样）
                if (!graph.frames.empty())
                {
                const std::vector<proto::Frame>& frames = graph.frames;
                std::map<std::string, double> protoFields;
                // runtime 已统一归入 writable：先从 ChannelHub 取所有可写字段的
                // 当前值（外部写入/初值），再用本次 Logic 求值产生的输出覆盖。
                // 这样默认值不会把 Logic 输出冲掉，Logic 没写的字段仍能由数据流/UI 控制。
                for (const auto& kv : channels::ChannelHub::Get().WritableValues())
                {
                    const std::string& id = kv.first;
                    const size_t p = id.find("/protocol/");
                    if (p == std::string::npos)
                        continue;
                    const std::string rest = id.substr(p + 10);   // 协议/帧/字段
                    const size_t s1 = rest.find('/');
                    if (s1 == std::string::npos)
                        continue;
                    const std::string ns = rest.substr(0, s1);
                    if (!graph.protocolKey.empty() && ns != graph.protocolKey)
                        continue;
                    const std::string frameField = rest.substr(s1 + 1);
                    const size_t s2 = frameField.find('/');
                    if (s2 == std::string::npos)
                        continue;
                    protoFields[frameField.substr(0, s2) + "." + frameField.substr(s2 + 1)] = kv.second;
                }
                for (const auto& kv : fields)
                    protoFields[kv.first] = kv.second;
                bool anySent = false;
                for (const proto::Frame& fr : frames)
                {
                    if (!fr.enabled)
                        continue;
                    std::vector<uint8_t> body;
                    if (!pm.Encode(fr, protoFields, body))
                    {
                        ++st.errors;
                        SetLastError(st, "encode failed: " + fr.name);
                        continue;
                    }
                    const std::vector<uint8_t>& bytes = body;
                    if (ps) { std::lock_guard<std::mutex> fl(ps->frameMutex); ps->lastTx[fr.name] = bytes; }
                    // 发满才算发送成功：TCP/串口处理短写，UDP 一次一个数据报
                    const int n = link.SendAll(bytes.data(), bytes.size(), stop, 200);
                    if (n <= 0 || (size_t)n != bytes.size())
                    {
                        ++st.errors;
                        SetLastError(st, "send failed: " + fr.name);
                        continue;
                    }
                    anySent = true;
                    const long long f = ++st.frames;
                    if (ps) ++ps->frames;
                    st.lastSize = (int)bytes.size();
                    st.txBytes += n;
                    if (ps) ps->txBytes += n;
                    if (ps) { std::lock_guard<std::mutex> fl(ps->frameMutex); auto& fc = ps->txFrames[fr.name]; ++fc.frames; fc.bytes += n; fc.lastSize = (int)bytes.size(); }
                    st.lastTxMs = NowMs();
                }
                if (!anySent)
                    ++st.errors;
                }
                // ---- 接收：统一走协议流；UDP 一包一块，TCP/串口跨 read 保留 ----
                if (!graph.rxFrames.empty() && rxStream.Valid())
                {
                    auto storeValues = [&](const std::string& name, int bytesGot,
                        const std::map<std::string, double>& vals,
                        const std::vector<uint8_t>* raw = nullptr) {
                            {
                                std::lock_guard<std::mutex> lk(st.recvMutex);
                                const long long rxNow = NowMs();
                                std::map<std::string, double> tvals;
                                for (auto& kv : vals)
                                {
                                    const std::string key = graph.protocolKey.empty() ? kv.first
                                        : (graph.protocolKey + "." + kv.first);
                                    st.recvValues[key] = kv.second;
                                    st.recvTimes[key] = rxNow;
                                    tvals[key] = kv.second;
                                }
                                telemetry::Shared().Update(tvals);
                            }
                            st.rxBytes += bytesGot;
                            if (ps) ps->rxBytes += bytesGot;
                            if (ps) { std::lock_guard<std::mutex> fl(ps->frameMutex); auto& fc = ps->rxFrames[name]; ++fc.frames; fc.bytes += bytesGot; fc.lastSize = bytesGot; }
                            if (ps && raw) { std::lock_guard<std::mutex> fl(ps->frameMutex); ps->lastRx[name] = *raw; }
                            st.lastRxMs = NowMs();
                            const long long tx = st.lastTxMs.load();
                            if (tx > 0 && st.lastRxMs >= tx)
                            {
                                st.lastResponseMs = st.lastRxMs.load() - tx;
                                const double r = (double)st.lastResponseMs.load();
                                const int n = st.respCount.load();
                                const double alpha = 1.0 / (double)(n < 32 ? n + 1 : 32);
                                const double mean = st.respMean.load();
                                const double delta = r - mean;
                                st.respMean = mean + alpha * delta;
                                st.respVar = (1.0 - alpha) * (st.respVar.load() + alpha * delta * delta);
                                st.respCount = n + 1;
                            }
                            ++st.recv;
                        };

                    std::vector<uint8_t> chunk(65536);
                    for (int guard = 0; guard < 64; ++guard)
                    {
                        const int got = link.Recv(chunk.data(), chunk.size(), 0);
                        if (got == -2)
                        {
                            // UDP 数据报大于接收缓冲：传输层已丢弃整包
                            ++st.errors;
                            SetLastError(st, "rx datagram too large");
                            continue;
                        }
                        if (got <= 0)
                            break;

                        rxStream.Push(chunk.data(), (size_t)got);
                        proto::Frame cand;
                        const uint8_t* bytes = nullptr;
                        size_t len = 0;
                        while (rxStream.Peek(cand, bytes, len))
                        {
                            std::vector<uint8_t> slice(bytes, bytes + len);
                            std::map<std::string, double> vals;
                            if (pm.Decode(cand, slice, vals))
                            {
                                rxStream.Accept();
                                storeValues(cand.name, (int)len, vals, &slice);
                                if (traceRx)
                                {
                                    std::string text;
                                    for (const auto& kv : vals)
                                    {
                                        if (!text.empty()) text += " ";
                                        text += kv.first + "=" + std::to_string(kv.second);
                                    }
                                    WL_INFO_TAG("DRIVE", "rx {}: {}", cand.name, text);
                                }
                            }
                            else
                            {
                                // 假锚点/坏帧：跳 1 字节继续，不整块丢
                                rxStream.Reject();
                            }
                        }
                        if (graph.transport == "udp")
                            rxStream.DropRemainder();
                    }
                }
            }
            WL_INFO_TAG("DRIVE", "stopped: frames={} errors={} recv={}",
                st.frames.load(), st.errors.load(), st.recv.load());
            link.Close();
            WSACleanup();
            if (portConnected)
                --st.connectedPorts;
            st.running = false;
        }
    } // namespace
    static std::atomic<bool> g_previewGuard{ false };
    static bool StartNamedImpl(const project::GraphBundle& graph, const std::string& endpoint,
        bool preview)
    {
        if (!preview && (g_previewGuard.load() || RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview))
        {
            WL_INFO_TAG("DRIVE", "Preview 模式：拒绝建立真实链路 '{}'", graph.name);
            return false;
        }
        if (preview)
            g_previewGuard.store(true);
        WL_INFO_TAG("DRIVE", "StartNamedImpl name={} preview={} guard={} mode={}", graph.name, (int)preview, (int)g_previewGuard.load(), RuntimeManager::GlobalMode());
        DriveState* inst = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            inst = &GetOrCreateLocked(graph.name.empty() ? "default" : graph.name);
        }
        DriveState& st = *inst;
        if (st.run.exchange(true))
            return true;
        // 上一次运行可能因失败自行退出、但 jthread 还留在 vector 里：
        // 先 request_stop/join 清掉，避免线程句柄累积，也避免新旧线程重叠。
        for (auto& t : st.threads)
            t.request_stop();
        for (auto& t : st.threads)
            if (t.joinable())
                t.join();
        st.threads.clear();
        std::string host = "127.0.0.1";
        int port = 2200;
        const size_t colon = endpoint.find_last_of(':');
        if (colon != std::string::npos)
        {
            host = endpoint.substr(0, colon);
            port = std::atoi(endpoint.c_str() + colon + 1);
        }
        st.frames = 0;
        st.errors = 0;
        st.recv = 0;
        st.evals = 0;
        st.skips = 0;
        st.connectedPorts = 0;
        st.connectingPorts = 0;
        st.failedPorts = 0;
        st.logStats = std::getenv("ROBOTUI_DRIVE_STATS") != nullptr;
        st.preview = preview;
        if (const char* pol = std::getenv("ROBOTUI_DRIVE_POLICY"))
        {
            if (std::string(pol) == "always")      st.policy.store(1);
            else if (std::string(pol) == "manual") st.policy.store(2);
            else                                   st.policy.store(0);
        }
        { std::lock_guard<std::mutex> lk(st.recvMutex); st.recvValues.clear(); }
        {
            std::lock_guard<std::mutex> lock(st.keyMutex);
            st.keys.clear();
        }
        // 先置"运行中"再起线程：否则 StartNamed() 返回后、Loop 里的 WSAStartup 完成前，
        // 外部（手柄线程/测试注入）看到 IsRunning()==false，会立刻停止喂键。
        st.running = true;
        // 插件协议由 ProtocolRuntime 管理连接；raw 协议仍由本驱动的 Link 管理。
        std::vector<std::pair<std::string, std::string>> runtimeProtocols;
        for (const auto& pb : graph.protocols)
        {
            if (pb.type.empty() || pb.type == "raw")
                continue;
            protocol_runtime::Manager::Get().ConfigureFromProfile(pb.type,
                pb.sourcePath, pb.key, pb.profile);
            if (preview)
            {
                // 模拟与运行共用同一条 logic/video 求值链路，但不建立真实连接通道：
                // typed 协议只配置字段绑定，不调用 ProtocolRuntime::Start，
                // 插件不会打开 UDP/TCP/串口，也不会发送命令。
                WL_INFO_TAG("DRIVE", "模拟模式：协议 '{}' type={} 不启动连接通道，仅求值 logic",
                    pb.key, pb.type);
            }
            else
            {
                const bool started = protocol_runtime::Manager::Get().Start(pb.type, pb.sourcePath);
                WL_INFO_TAG("DRIVE", "协议运行时 '{}' type={} start={}",
                    pb.key, pb.type, started);
                if (started)
                    runtimeProtocols.emplace_back(pb.type, pb.sourcePath);
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            st.runtimeProtocols = runtimeProtocols;
        }
        // 每份协议一个收发线程；第 0 份负责求值，其余复用它的输出
        std::vector<project::GraphBundle> perProto;
        if (!graph.protocols.empty())
        {
            for (const auto& pb : graph.protocols)
            {
                project::GraphBundle b = graph;
                b.protocolKey = pb.key;
                b.protocolType = pb.type;
                b.protocolPath = pb.sourcePath;
                if (pb.type != "raw")
                {
                    // 插件协议不使用 raw 帧编码/解码；动作与输入走 ProtocolRuntime。
                    b.frames.clear();
                    b.rxFrames.clear();
                }
                else
                {
                    b.frames = pb.frames;
                    b.rxFrames = pb.rxFrames;
                }
                b.transport = pb.transport;
                if (!pb.host.empty()) b.host = pb.host;
                if (pb.remotePort > 0) b.remotePort = pb.remotePort;
                b.localPort = pb.localPort;
                b.sendFreqHz = pb.sendFreqHz;
                b.retryCount = pb.retryCount;
                b.connectRetry = pb.connectRetry;
                b.sendRetry = pb.sendRetry;
                b.comPort = pb.comPort;
                b.baudRate = pb.baudRate;
                b.dataBits = pb.dataBits;
                b.stopBits = pb.stopBits;
                b.parity = pb.parity;
                perProto.push_back(std::move(b));
            }
        }
        else
        {
            perProto.push_back(graph);
        }
        st.running = true;
        st.ports.clear();
        for (size_t pi = 0; pi < perProto.size(); ++pi)
        {
            project::GraphBundle b = perProto[pi];
            const bool owner = (pi == 0);
            const std::string h = b.host.empty() ? host : b.host;
            const int p = b.remotePort > 0 ? b.remotePort : port;
            const int hz = b.sendFreqHz > 0 ? b.sendFreqHz : 50;
            auto ps = std::make_shared<DriveState::PortStat>();
            ps->name = b.protocolKey.empty() ? b.name : b.protocolKey;
            st.ports.push_back(ps);
            st.threads.emplace_back([&st, b, h, p, hz, owner, ps, preview](std::stop_token stop) {
                Loop(st, b, h, p, hz, owner, ps, preview, stop);
            });
        }
        return true;
    }
    // ---- 按链路名控制（多链路并存）----
    static DriveState* FindLocked(const std::string& name)
    {
        auto it = g_Instances.find(name);
        return it == g_Instances.end() ? nullptr : it->second.get();
    }
    bool StartNamed(const std::string& name, const project::GraphBundle& graph,
        const std::string& endpoint, bool preview)
    {
        project::GraphBundle g = graph;
        g.name = name;
        return StartNamedImpl(g, endpoint, preview);
    }
    void StopNamed(const std::string& name)
    {
        DriveState* st = nullptr;
        std::vector<std::jthread> threads;
        std::vector<std::pair<std::string, std::string>> runtimeProtocols;
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            st = FindLocked(name);
            if (!st)
                return;
            st->run.exchange(false);
            if (st->preview.load())
                g_previewGuard.store(false);
            // 锁内只置取消标志并取走线程；request_stop/join 放到锁外，
            // 避免 Disconnect 卡住其它 drive:: API（尤其 InputRoutine）。
            threads.swap(st->threads);
            runtimeProtocols.swap(st->runtimeProtocols);
        }
        for (auto& t : threads)
            t.request_stop();
        for (auto& t : threads)
            if (t.joinable())
                t.join();
        for (const auto& runtime : runtimeProtocols)
            protocol_runtime::Manager::Get().Stop(runtime.second);
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            st->connectedPorts = 0;
            st->connectingPorts = 0;
            st->failedPorts = 0;
        }
    }
    bool IsRunningNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st && st->running.load();
    }
    bool IsPreviewNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st && st->running.load() && st->preview.load();
    }
    bool IsConnectedNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st && st->connectedPorts.load() > 0;
    }
    std::vector<std::string> RunningNames()
    {
        std::vector<std::string> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        for (const auto& kv : g_Instances)
            if (kv.second->running.load())
                out.push_back(kv.first);
        return out;
    }
    std::vector<std::string> ConnectedNames()
    {
        std::vector<std::string> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        for (const auto& kv : g_Instances)
            if (kv.second->connectedPorts.load() > 0)
                out.push_back(kv.first);
        return out;
    }
    LinkState GetLinkStateNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st)
            return LinkState::Idle;
        if (st->connectedPorts.load() > 0)
            return LinkState::Connected;
        if (st->connectingPorts.load() > 0)
            return LinkState::Connecting;
        if (st->failedPorts.load() > 0)
            return LinkState::Failed;
        return LinkState::Idle;
    }
    void SetKeyMapNamed(const std::string& name, const std::map<std::string, double>& keys)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return;
        std::lock_guard<std::mutex> lk2(st->keyMutex);
        st->keys = keys;
    }
    void SetKeyNamed(const std::string& name, const std::string& key, double value)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return;
        std::lock_guard<std::mutex> lk2(st->keyMutex);
        st->keys[key] = value;
    }
    std::map<std::string, double> GetReceivedValuesNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return {};
        std::lock_guard<std::mutex> lk2(st->recvMutex);
        return st->recvValues;
    }
    std::map<std::string, double> GetReceivedAgesNamed(const std::string& name)
    {
        std::map<std::string, double> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return out;
        std::lock_guard<std::mutex> lk2(st->recvMutex);
        const long long now = NowMs();
        for (const auto& kv : st->recvTimes)
            out[kv.first] = (double)(now - kv.second) / 1000.0;
        return out;
    }
    void SetEvalPolicyNamed(const std::string& name, EvalPolicy p)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return;
        st->policy.store((int)p);
        WL_INFO_TAG("DRIVE", "{} 求值策略: {}", name, p == EvalPolicy::Always ? "Always"
            : p == EvalPolicy::Manual ? "Manual" : "OnChange");
    }
    EvalPolicy GetEvalPolicyNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        const int v = st ? st->policy.load() : 0;
        return v == 1 ? EvalPolicy::Always : v == 2 ? EvalPolicy::Manual : EvalPolicy::OnChange;
    }
    void SimulateOnceNamed(const std::string& name, int count)
    {
        if (count < 1) count = 1;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        if (DriveState* st = FindLocked(name))
            st->forceEvals.store(count);
    }
    bool TickRequiredNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st && st->tickRequired.load();
    }
    long long GetEvalCountNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st ? st->evals.load() : 0;
    }
    long long GetSkipCountNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        return st ? st->skips.load() : 0;
    }
    std::vector<GlobalSnapshot> GetGlobalValuesNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return {};
        std::lock_guard<std::mutex> lk2(st->globalMutex);
        return st->globals;
    }
    std::map<std::string, double> GetOutputValuesNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return {};
        std::lock_guard<std::mutex> lk2(st->outMutex);
        return st->outValues;
    }
    std::vector<FrameBytes> GetFrameBytesNamed(const std::string& name)
    {
        std::vector<FrameBytes> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st)
            return out;
        for (const auto& ps : st->ports)
        {
            std::lock_guard<std::mutex> fl(ps->frameMutex);
            for (const auto& kv : ps->lastTx)
                out.push_back({ kv.first, kv.second, false });
            for (const auto& kv : ps->lastRx)
                out.push_back({ kv.first, kv.second, true });
        }
        return out;
    }

    std::vector<FrameStats> GetFrameStatsNamed(const std::string& name)
    {
        std::vector<FrameStats> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st)
            return out;
        for (const auto& ps : st->ports)
        {
            std::lock_guard<std::mutex> fl(ps->frameMutex);
            for (const auto& kv : ps->txFrames)
                out.push_back({ kv.first, kv.second.frames, kv.second.bytes, kv.second.lastSize, false });
            for (const auto& kv : ps->rxFrames)
                out.push_back({ kv.first, kv.second.frames, kv.second.bytes, kv.second.lastSize, true });
        }
        return out;
    }

    std::vector<PortStats> GetPortStatsNamed(const std::string& name)
    {
        std::vector<PortStats> out;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st)
            return out;
        out.reserve(st->ports.size());
        for (const auto& ps : st->ports)
        {
            PortStats s;
            s.name = ps->name;
            s.frames = ps->frames.load();
            s.errors = ps->errors.load();
            s.recv = ps->recv.load();
            s.lastSize = ps->lastSize.load();
            s.txBytes = ps->txBytes.load();
            s.rxBytes = ps->rxBytes.load();
            out.push_back(std::move(s));
        }
        return out;
    }
    void ResetStatsNamed(const std::string& name)
    {
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return;
        st->frames = 0;
        st->errors = 0;
        st->recv = 0;
        st->lastSize = 0;
        st->txBytes = 0;
        st->rxBytes = 0;
        st->lastTxMs = 0;
        st->lastRxMs = 0;
        st->lastResponseMs = -1;
        st->respMean = 0.0;
        st->respVar = 0.0;
        st->respCount = 0;
        {
            std::lock_guard<std::mutex> lk2(st->errMutex);
            st->lastError.clear();
        }
        {
            std::lock_guard<std::mutex> lk2(st->recvMutex);
            st->recvTimes.clear();
        }
        for (auto& ps : st->ports)
        {
            ps->frames = 0;
            ps->errors = 0;
            ps->recv = 0;
            ps->lastSize = 0;
            ps->txBytes = 0;
            ps->rxBytes = 0;
        }
    }
    Stats GetStatsNamed(const std::string& name)
    {
        Stats s;
        std::lock_guard<std::mutex> lk(g_RegMutex);
        DriveState* st = FindLocked(name);
        if (!st) return s;
        s.frames = st->frames.load();
        s.errors = st->errors.load();
        s.recv = st->recv.load();
        s.lastSize = st->lastSize.load();
        s.txBytes = st->txBytes.load();
        s.rxBytes = st->rxBytes.load();
        const long long now = NowMs();
        const long long tx = st->lastTxMs.load();
        const long long rx = st->lastRxMs.load();
        s.lastTxAge = tx > 0 ? (double)(now - tx) / 1000.0 : -1.0;
        s.lastRxAge = rx > 0 ? (double)(now - rx) / 1000.0 : -1.0;
        const long long response = st->lastResponseMs.load();
        s.responseMs = response >= 0 ? (double)response : -1.0;
        s.jitterMs = st->respCount.load() > 1 ? std::sqrt(st->respVar.load()) : -1.0;
   {
       const long long frames = st->frames.load();
       const long long evals = st->evals.load();
       const long long txb = st->txBytes.load();
       const long long rxb = st->rxBytes.load();
       if (st->rateSampleMs == 0)
       {
           st->rateSampleMs = now;
           st->rateFrames = frames;
           st->rateRecv = st->recv.load();
           st->rateErrors = st->errors.load();
           st->rateEvals = evals;
           st->rateTxBytes = txb;
           st->rateRxBytes = rxb;
       }
       else if (now - st->rateSampleMs >= 100)
       {
           const double dt = (double)(now - st->rateSampleMs) / 1000.0;
           const long long df = frames - st->rateFrames;
           const long long dr = st->recv.load() - st->rateRecv;
           const long long de = st->errors.load() - st->rateErrors;
           const long long dv = evals - st->rateEvals;
           const long long dtb = txb - st->rateTxBytes;
           const long long drb = rxb - st->rateRxBytes;
           st->rateTx = dt > 0.0 ? (double)df / dt : 0.0;
           st->rateRx = dt > 0.0 ? (double)dr / dt : 0.0;
           st->rateErr = df > 0 ? (100.0 * (double)de / (double)df) : 0.0;
           st->rateEval = dt > 0.0 ? (double)dv / dt : 0.0;
           st->rateTxKb = dt > 0.0 ? (double)dtb / 1024.0 / dt : 0.0;
           st->rateRxKb = dt > 0.0 ? (double)drb / 1024.0 / dt : 0.0;
           st->rateSampleMs = now;
           st->rateFrames = frames;
           st->rateRecv = st->recv.load();
           st->rateErrors = st->errors.load();
           st->rateEvals = evals;
           st->rateTxBytes = txb;
           st->rateRxBytes = rxb;
       }
       s.txRate = st->rateTx;
       s.rxRate = st->rateRx;
       s.errorRate = st->rateErr;
       s.evalRate = st->rateEval;
       s.txKbps = st->rateTxKb;
       s.rxKbps = st->rateRxKb;
   }
        {
            std::lock_guard<std::mutex> lk2(st->errMutex);
            s.lastError = st->lastError;
        }
        return s;
    }
} // namespace drive
