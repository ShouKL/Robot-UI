// ============================================================================
// File   : Robot-UI/src/runtime/comm/DriveRuntime.cpp
// Module : Runtime / Comm
// Brief  : 实现命名通信驱动实例的生命周期、逻辑图求值及帧收发循环
// Details:
//   - 维护 DriveState、PortStat 与全局表 g_Instances，记录线程、收发及速率统计
//   - Loop 评估逻辑图并协作 protocol_runtime::Manager，经 Link 收发帧并更新遥测
//   - StartNamedImpl 解析端点并启动协议绑定，为各协议分片创建 std::jthread 线程
// ============================================================================
#include "runtime/comm/DriveRuntime.h"
#include "runtime/comm/CommLink.h"
#include "runtime/bus/TelemetryStore.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "model/ProtocolModel.h"
#include "model/ProtocolStream.h"
#include "model/ProjectModel.h"
#include "runtime/bus/RuntimeMode.h"
#include "model/LogicGraphModel.h"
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

// ----------------------------------------------------------------------------
// 内部辅助与通道键映射
// ----------------------------------------------------------------------------
// 将含 /protocol/ 的通道路径截取后转为点分图键名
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
    return channels::ProtocolChannelPath(id);
}

// 驱动运行时执行循环与通信状态管理模块
namespace drive
{
    namespace
    {
        // ----------------------------------------------------------------------------
        // 驱动实例状态与注册表
        // ----------------------------------------------------------------------------
        // 维护单路驱动的线程、端口统计、求值输入输出及速率状态
        struct DriveState
        {
            std::string                   name;
            std::vector<std::jthread>     threads;
            // 记录单端口收发字节、错误计数及按帧名聚合的最近报文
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
            std::atomic<int>              activeThreads{ 0 };
            std::atomic<int>              connectedPorts{ 0 };
            std::atomic<int>              connectingPorts{ 0 };
            std::atomic<int>              failedPorts{ 0 };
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
            std::vector<std::pair<std::string, std::string>> runtimeProtocols;
            std::atomic<int>              policy{ 0 };
            std::atomic<int>              forceEvals{ 0 };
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
        std::mutex g_RegMutex;
        std::map<std::string, std::unique_ptr<DriveState>> g_Instances;
        // 按名称获取或创建 DriveState，调用方须已持有 g_RegMutex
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

        // ----------------------------------------------------------------------------
        // 驱动主循环与协议收发
        // ----------------------------------------------------------------------------
        // 单端口驱动工作线程主循环，负责建连、图求值、组帧发送与接收解析
        void Loop(DriveState& st, project::GraphBundle graph, std::string host, int port, int hz,
            bool isEvalOwner, std::shared_ptr<DriveState::PortStat> ps,
            bool preview, std::stop_token stop)
        {
            // RAII 守卫确保所有工作线程退出时原子归零运行标志
            struct ActiveThreadGuard
            {
                DriveState& state;
                ~ActiveThreadGuard()
                {
                    if (state.activeThreads.fetch_sub(1) <= 1)
                    {
                        state.running = false;
                        state.run = false;
                    }
                }
            } threadGuard{ st };

            WSADATA wsa{};
            // Windows 线程内初始化 Winsock，各提前返回路径须配对 WSACleanup
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
            {
                WL_ERROR_TAG("DRIVE", "WSAStartup failed");
                return;
            }
            const bool typedProtocol = !graph.protocolType.empty() && graph.protocolType != "raw";

            Link link;
            link.SetPreview(preview);
            bool portConnected = false;
            // 类型化协议复用 ProtocolRuntime 托管连接，preview 模式下仅做逻辑求值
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

                // 原始传输直连目标端点，连接重试次数限幅在 1 至 20 次之间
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
                    // 仅在非外部主动停止时记为连接失败，避免停机误报错误
                    if (!stop.stop_requested())
                    {
                        ++st.failedPorts;
                        SetLastError(st, "connect failed: " + host + ":" + std::to_string(port));
                    }
                    WSACleanup();
                    return;
                }
                --st.connectingPorts;
                ++st.connectedPorts;
                portConnected = true;
            }
            proto::Model pm;
            WL_INFO_TAG("DRIVE", "帧：发送 {} 条，接收 {} 条", (int)graph.frames.size(), (int)graph.rxFrames.size());
            const int periodMs = (hz > 0) ? std::max(1, 1000 / hz) : 10;
            LogicGraph ng;
            // 仅由 eval owner 线程加载并持有 LogicGraph，其余端口线程复用其输出
            if (isEvalOwner)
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
                    return;
                }
                ng.SetRunning(true);
                WL_INFO_TAG("DRIVE", "图加载：{} 节点 / {} 连线 / {} 全局变量",
                    (int)graph.nodes.size(), (int)graph.links.size(), (int)graph.globals.size());
                const auto hasNonZeroState = [](const std::vector<double>& v) {
                    for (double d : v)
                        if (d != 0.0)
                            return true;
                    return false;
                };
                // 检测含非零内部状态或边沿/时间相关节点的图，强制启用每 tick 求值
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
                st.lastKeys.clear();
                st.lastOuts.clear();
                if (tickReq)
                    WL_INFO_TAG("DRIVE", "图含状态/时间相关节点，求值策略强制为每 tick");
                else
                    WL_INFO_TAG("DRIVE", "图无状态节点：默认仅在输入变化时求值（OnChange）");
            }
            WL_INFO_TAG("DRIVE", "start -> {}:{} @{}Hz  graph='{}' 协议 {} 行 {} 字节  policy={} tickRequired={}",
                host, port, hz, graph.name, graph.rows, graph.bytes,
                st.policy.load(), (int)st.tickRequired.load());
            st.running = true;
            // UDP 按数据报边界解析接收流，TCP 按字节流拆帧
            proto::FrameStream rxStream(pm, graph.rxFrames, graph.transport == "udp");
            const bool traceRx = std::getenv("ROBOTUI_DRIVE_TRACE") != nullptr;
            if (!graph.rxFrames.empty() && !rxStream.Valid())
                WL_WARN_TAG("DRIVE", "接收流不可用: {}", rxStream.Error());
            std::map<std::string, double> lastActionValues;
            auto lastStat = std::chrono::steady_clock::now();
            auto next = std::chrono::steady_clock::now();
            while (st.run.load() && !stop.stop_requested())
            {
                // 以 1ms 步进等待目标周期点，避免长睡眠延迟响应 stop_token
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
                // 将 ChannelHub 可写通道键映射并合入图求值输入表
                for (const auto& kv : channels::ChannelHub::Get().WritableValues())
                    keys[WritableGraphKey(kv.first)] = kv.second;
                // 非预览模式下将关联的类型化协议字段以 key.field 形式注入图输入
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
                const int  policy = st.policy.load();
                const bool changed = isEvalOwner && (keys != st.lastKeys);
                const bool force = st.forceEvals.load() > 0;
                // 求值策略：0 为按变化或状态驱动，1 为强制每周期，2 为仅首帧求值
                const bool needEval = force
                    || policy == 1
                    || (policy == 0 && (changed || st.tickRequired.load()))
                    || (policy == 2 && st.lastOuts.empty());
                std::map<std::string, double> fields;
                // 非求值主线程直接读取缓存输出，首帧尚未产出前让出等待
                if (!isEvalOwner)
                {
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
                    const auto outs = ng.Evaluate(keysF);
                    st.lastOuts.clear();
                    for (const auto& kv : outs)
                    {
                        fields[kv.first] = (double)kv.second;
                        st.lastOuts[kv.first] = (double)kv.second;
                    }
                    ++st.evals;
                    {
                        std::lock_guard<std::mutex> lk(st.outMutex);
                        st.outValues = fields;
                    }
                    // 仅同步可见的全局变量至状态快照供 UI 展示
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
                    if (fields.empty())
                    {
                        ++st.errors;
                        continue;
                    }
                }
                else
                {
                    fields = st.lastOuts;
                    ++st.skips;
                    if (fields.empty())
                        continue;
                }
                if (st.logStats && isEvalOwner)
                {
                    const auto nowStat = std::chrono::steady_clock::now();
                    if (std::chrono::duration_cast<std::chrono::milliseconds>(nowStat - lastStat).count() >= 3000)
                    {
                        lastStat = nowStat;
                        WL_INFO_TAG("DRIVE", "evals {} / skipped {} / frames {}",
                            st.evals.load(), st.skips.load(), st.frames.load());
                        std::vector<std::shared_ptr<DriveState::PortStat>> portsCopy;
                        // 持全局注册表锁拷贝 ports 列表后再打印日志，避免持锁执行 IO
                        {
                            std::lock_guard<std::mutex> lk(g_RegMutex);
                            portsCopy = st.ports;
                        }
                        for (const auto& portStat : portsCopy)
                            WL_INFO_TAG("DRIVE", "  port {}: frames {} errors {} recv {}",
                                portStat->name, portStat->frames.load(), portStat->errors.load(), portStat->recv.load());
                    }
                }
                if (typedProtocol)
                {
                    auto binding = protocol_runtime::Manager::Get().FindBinding(graph.protocolPath);
                    if (binding)
                    {
                        std::vector<protocol_runtime::Action> actions;
                        {
                            std::lock_guard<std::mutex> lock(binding->mutex);
                            actions = binding->actions;
                        }
                        for (const auto& action : actions)
                        {
                            const std::string target = graph.protocolKey + "." + action.id;
                            const auto outIt = fields.find(target);
                            if (outIt == fields.end())
                                continue;
                            const double value = outIt->second;
                            // 对动作输出按 1e-9 阈值去抖，首次仅非零触发，后续仅变化时触发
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
                                const std::string channelId = graph.name + "/protocol/" +
                                    graph.protocolKey + "/" + ProtocolChannelPath(action.id);
                                std::string writeError;
                                // 优先写入 ChannelHub 通道，失败时降级投入 ProtocolRuntime 动作队列
                                if (!channels::ChannelHub::Get().Write(channelId,
                                    channels::Type::F64, &value, sizeof(value), &writeError))
                                {
                                    protocol_runtime::Manager::Get().QueueAction(
                                        graph.protocolPath, action.id, value);
                                }
                            }
                        }
                    }
                }
                if (!graph.frames.empty())
                {
                const std::vector<proto::Frame>& frames = graph.frames;
                std::map<std::string, double> protoFields;
                // 提取 /protocol/ns/frame/field 通道为 frame.field，并由图输出覆盖
                for (const auto& kv : channels::ChannelHub::Get().WritableValues())
                {
                    const std::string& id = kv.first;
                    const size_t p = id.find("/protocol/");
                    if (p == std::string::npos)
                        continue;
                    const std::string rest = id.substr(p + 10);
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
                        if (ps) ++ps->errors;
                        SetLastError(st, "encode failed: " + fr.name);
                        continue;
                    }
                    const std::vector<uint8_t>& bytes = body;
                    if (ps) { std::lock_guard<std::mutex> fl(ps->frameMutex); ps->lastTx[fr.name] = bytes; }
                    // 按 200ms 超时发送完整帧并校验实际写入字节数与帧长一致
                    const int n = link.SendAll(bytes.data(), bytes.size(), stop, 200);
                    if (n <= 0 || (size_t)n != bytes.size())
                    {
                        ++st.errors;
                        if (ps) ++ps->errors;
                        SetLastError(st, "send failed: " + fr.name);
                        continue;
                    }
                    anySent = true;
                    const long long f = ++st.frames;
                    if (ps)
                    {
                        ++ps->frames;
                        ps->lastSize = (int)bytes.size();
                    }
                    st.lastSize = (int)bytes.size();
                    st.txBytes += n;
                    if (ps) ps->txBytes += n;
                    if (ps) { std::lock_guard<std::mutex> fl(ps->frameMutex); auto& fc = ps->txFrames[fr.name]; ++fc.frames; fc.bytes += n; fc.lastSize = (int)bytes.size(); }
                    st.lastTxMs = NowMs();
                }
                if (!anySent)
                    ++st.errors;
                }
                if (!graph.rxFrames.empty() && rxStream.Valid())
                {
                    // 解码回调：加锁更新接收键值、同步全局遥测缓存并累计每帧统计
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
                            // 使用截断至 1/32 的增量加权递推公式更新响应耗时均值与方差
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
                            if (ps) ++ps->recv;
                        };

                    std::vector<uint8_t> chunk(65536);
                    // 单次轮询最多连续读取 64 次，防止高负载下接收循环饿死发送
                    for (int guard = 0; guard < 64; ++guard)
                    {
                        const int got = link.Recv(chunk.data(), chunk.size(), 0);
                        // Recv 返回 -2 表示数据报超长，计入错误并继续排空缓冲
                        if (got == -2)
                        {
                            ++st.errors;
                            if (ps) ++ps->errors;
                            SetLastError(st, "rx datagram too large");
                            continue;
                        }
                        if (got <= 0)
                            break;

                        rxStream.Push(chunk.data(), (size_t)got);
                        proto::Frame cand;
                        const uint8_t* bytes = nullptr;
                        size_t len = 0;
                        // 从流缓冲窥探候选帧并解码，成功时确认消费否则拒绝并前移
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
                                rxStream.Reject();
                            }
                        }
                        // UDP 以数据报为边界，单次解码后丢弃未成帧的残留字节
                        if (graph.transport == "udp")
                            rxStream.DropRemainder();
                    }
                }
            }
            WL_INFO_TAG("DRIVE", "stopped: frames={} errors={} recv={}",
                st.frames.load(), st.errors.load(), st.recv.load());
            // 线程退出时显式关闭底层链路并配对调用 WSACleanup
            link.Close();
            WSACleanup();
            if (portConnected)
                --st.connectedPorts;
        }
    }

    // ----------------------------------------------------------------------------
    // 驱动实例注册与启停调度
    // ----------------------------------------------------------------------------
    // 在持有 g_RegMutex 时检查是否存在运行中的预览模式实例
    static bool AnyPreviewRunningLocked()
    {
        for (const auto& kv : g_Instances)
            if (kv.second && kv.second->running.load() && kv.second->preview.load())
                return true;
        return false;
    }
    // 创建或复用命名驱动实例，按协议拆分配置并启动端口工作线程
    static bool StartNamedImpl(const project::GraphBundle& graph, const std::string& endpoint,
        bool preview)
    {
        DriveState* inst = nullptr;
        std::vector<std::jthread> oldThreads;
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            // 存在预览实例或全局处于 Preview 模式时拒绝建立真实硬件链路
            if (!preview && (AnyPreviewRunningLocked() || RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview))
            {
                WL_INFO_TAG("DRIVE", "Preview 模式：拒绝建立真实链路 '{}'", graph.name);
                return false;
            }
            inst = &GetOrCreateLocked(graph.name.empty() ? "default" : graph.name);
            // 通过原子交换避免同一实例被并发重复启动
            if (inst->run.exchange(true))
                return true;
            oldThreads.swap(inst->threads);
        }
        WL_INFO_TAG("DRIVE", "StartNamedImpl name={} preview={} mode={}", graph.name, (int)preview, RuntimeManager::GlobalMode());
        DriveState& st = *inst;
        // 在注册表锁外请求停止并等待旧工作线程退出，防止死锁
        for (auto& t : oldThreads)
            t.request_stop();
        for (auto& t : oldThreads)
            if (t.joinable())
                t.join();
        oldThreads.clear();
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
        st.running = true;
        std::vector<std::pair<std::string, std::string>> runtimeProtocols;
        for (const auto& pb : graph.protocols)
        {
            // 非 raw 协议由 protocol_runtime 统一配置并托管生命周期
            if (pb.type.empty() || pb.type == "raw")
                continue;
            protocol_runtime::Manager::Get().ConfigureFromProfile(pb.type,
                pb.sourcePath, pb.key, pb.profile);
            if (preview)
            {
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
        // 为每个协议条目构造独立 GraphBundle 副本以隔离端口线程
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
        std::vector<std::shared_ptr<DriveState::PortStat>> newPorts;
        newPorts.reserve(perProto.size());
        for (size_t pi = 0; pi < perProto.size(); ++pi)
        {
            auto ps = std::make_shared<DriveState::PortStat>();
            ps->name = perProto[pi].protocolKey.empty() ? perProto[pi].name : perProto[pi].protocolKey;
            newPorts.push_back(std::move(ps));
        }
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            st.ports = newPorts;
        }
        st.activeThreads.store((int)perProto.size());
        std::vector<std::jthread> newThreads;
        newThreads.reserve(perProto.size());
        for (size_t pi = 0; pi < perProto.size(); ++pi)
        {
            project::GraphBundle b = perProto[pi];
            // 仅将首端口线程标记为 owner，负责驱动逻辑图求值与全局更新
            const bool owner = (pi == 0);
            const std::string h = b.host.empty() ? host : b.host;
            const int p = b.remotePort > 0 ? b.remotePort : port;
            const int hz = b.sendFreqHz > 0 ? b.sendFreqHz : 50;
            auto ps = newPorts[pi];
            newThreads.emplace_back([&st, b, h, p, hz, owner, ps, preview](std::stop_token stop) {
                Loop(st, b, h, p, hz, owner, ps, preview, stop);
            });
        }
        {
            std::lock_guard<std::mutex> lk(g_RegMutex);
            st.threads = std::move(newThreads);
        }
        return true;
    }
    static DriveState* FindLocked(const std::string& name)
    {
        auto it = g_Instances.find(name);
        return it == g_Instances.end() ? nullptr : it->second.get();
    }

    // ----------------------------------------------------------------------------
    // 实例生命周期与状态查询
    // ----------------------------------------------------------------------------
    // 写入实例名称后调用 StartNamedImpl 启动对应驱动实例
    bool StartNamed(const std::string& name, const project::GraphBundle& graph,
        const std::string& endpoint, bool preview)
    {
        project::GraphBundle g = graph;
        g.name = name;
        return StartNamedImpl(g, endpoint, preview);
    }
    // 停止指定名称的驱动实例，回收工作线程并关闭关联协议运行时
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
            // 锁内交换线程和协议句柄后解锁回收，避免等待线程时阻塞注册表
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
    // 按已连接、连接中与失败的优先级汇总实例当前链路状态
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

    // ----------------------------------------------------------------------------
    // 键值注入、求值策略与数据读取
    // ----------------------------------------------------------------------------
    // 加锁整体替换指定驱动实例的输入键值映射表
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
    // 计算指定实例各已接收字段距当前时刻的时间滞后秒数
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
    // 更新指定实例的逻辑求值触发策略并输出切换日志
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
    // 为指定实例设置至少 1 次的强制逻辑求值触发计数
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

    // ----------------------------------------------------------------------------
    // 帧字节快照与端口统计
    // ----------------------------------------------------------------------------
    // 收集指定实例各端口最近一次收发协议帧的原始字节快照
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

    // 汇总指定实例各端口按协议帧名称统计的收发计数与字节量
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

    // 读取指定实例各端口的原子统计字段并生成 PortStats 列表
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
    // 清零指定实例的收发计数、延迟统计、错误信息及下属端口计数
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
    // 获取实例累计收发指标与抖动，并按采样窗口计算实时速率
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
        // 有效响应样本超过 1 次时对响应方差开方得到抖动毫秒值
        s.jitterMs = st->respCount.load() > 1 ? std::sqrt(st->respVar.load()) : -1.0;
   {
       const long long frames = st->frames.load();
       const long long evals = st->evals.load();
       const long long txb = st->txBytes.load();
       const long long rxb = st->rxBytes.load();
       // 首轮记录采样基线，之后每满 100ms 窗口刷新速率与错误率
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
           const long long totalAttempts = df + de;
           st->rateTx = dt > 0.0 ? (double)df / dt : 0.0;
           st->rateRx = dt > 0.0 ? (double)dr / dt : 0.0;
           st->rateErr = totalAttempts > 0 ? (100.0 * (double)de / (double)totalAttempts) : 0.0;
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
}
