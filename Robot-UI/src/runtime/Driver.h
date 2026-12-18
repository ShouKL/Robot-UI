#pragma once
// ==========================================================================
// Driver.h — 链路驱动线程
// --------------------------------------------------------------------------
// 循环：读手柄值 → 节点求值 → 编码 → UDP 发送
// 手柄值由外部（InputMapper 或测试）通过 SetKey 写入，线程安全。
// ==========================================================================
#include "..\model\Project.h"
#include "Link.h"
#include <map>
#include <string>
namespace drive
{
    // 所有接口都按"链路名"（= .logic 的 name）操作，不存在"当前实例"这种隐式全局。
    bool StartNamed(const std::string& name, const project::GraphBundle& graph,
        const std::string& endpoint, bool preview = false);
    void StopNamed(const std::string& name);
    bool IsRunningNamed(const std::string& name);
    bool IsPreviewNamed(const std::string& name);
    std::vector<std::string> RunningNames();
    // 已真正完成握手/打开端口（TCP 是 connect 成功，串口是 Open 成功，UDP 是 bind/socket 就绪）
    bool IsConnectedNamed(const std::string& name);
    std::vector<std::string> ConnectedNames();
    // 统一连接状态：Idle / Connecting / Connected / Failed
    LinkState GetLinkStateNamed(const std::string& name);
    void SetKeyMapNamed(const std::string& name, const std::map<std::string, double>& keys);
    void SetKeyNamed(const std::string& name, const std::string& key, double value);

    enum class EvalPolicy { OnChange = 0, Always = 1, Manual = 2 };
    void       SetEvalPolicyNamed(const std::string& name, EvalPolicy p);
    EvalPolicy GetEvalPolicyNamed(const std::string& name);
    void       SimulateOnceNamed(const std::string& name, int count = 1);
    bool       TickRequiredNamed(const std::string& name);
    long long  GetEvalCountNamed(const std::string& name);
    long long  GetSkipCountNamed(const std::string& name);

    struct Stats
    {
        long long frames = 0;
        long long errors = 0;
        long long recv = 0;
        int       lastSize = 0;
        long long txBytes = 0;
        long long rxBytes = 0;
        double    lastTxAge = -1.0;   // 秒；-1 表示从未发送
        double    lastRxAge = -1.0;   // 秒；-1 表示从未接收
        double    responseMs = -1.0;  // 最近一次“发送 → 收到回包”的间隔
        double    jitterMs = -1.0;    // responseMs 的指数滑动标准差
        double    txRate = 0.0;       // 帧/秒
        double    rxRate = 0.0;
        double    errorRate = 0.0;    // 百分比
        double    evalRate = 0.0;
        double    txKbps = 0.0;
        double    rxKbps = 0.0;
        std::string lastError;
    };
    void ResetStatsNamed(const std::string& name);
Stats GetStatsNamed(const std::string& name);

    // 每个协议（端口）各自的统计：一条链路可能同时发多路
    struct PortStats
    {
        std::string name;      // 协议命名空间（如 ROV）
        long long   frames = 0;
        long long   errors = 0;
        long long   recv = 0;
        int         lastSize = 0;
        long long   txBytes = 0;
        long long   rxBytes = 0;
    };
    std::vector<PortStats> GetPortStatsNamed(const std::string& name);
    struct FrameStats { std::string name; long long frames = 0; long long bytes = 0; int lastSize = 0; bool rx = false; };
    struct FrameBytes { std::string name; std::vector<uint8_t> bytes; bool rx = false; };
    std::vector<FrameBytes> GetFrameBytesNamed(const std::string& name);
    std::vector<FrameStats> GetFrameStatsNamed(const std::string& name);
    std::map<std::string, double> GetReceivedValuesNamed(const std::string& name);
    // 每个接收字段距最后一次更新的秒数；没有记录的字段不会出现
    std::map<std::string, double> GetReceivedAgesNamed(const std::string& name);

    struct GlobalSnapshot
    {
        std::string              name;
        double                   value = 0.0;
        int                      type = 0;
        std::vector<std::string> labels;
    };
    std::vector<GlobalSnapshot>   GetGlobalValuesNamed(const std::string& name);
    std::map<std::string, double> GetOutputValuesNamed(const std::string& name);} // namespace drive
