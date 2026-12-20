// ============================================================================
// File   : Robot-UI/src/runtime/comm/DriveRuntime.h
// Module : Runtime / Comm
// Brief  : 声明按名称管理通信驱动运行、求值策略与统计查询的公共接口
// Details:
//   - 声明命名驱动启停、运行/连接状态查询及基于 LinkState 的链路状态获取函数
//   - 定义 EvalPolicy（OnChange/Always/Manual）与键值注入及求值控制接口
//   - 定义 Stats、PortStats、FrameStats、FrameBytes 与 GlobalSnapshot 查询接口
// ============================================================================
#pragma once

#include "model/ProjectModel.h"
#include "runtime/comm/CommLink.h"
#include <map>
#include <string>
// 驱动通信运行时命名空间，提供多实例调度与状态监控接口
namespace drive
{
    // ----------------------------------------------------------------------------
    // 实例生命周期与链路状态
    // ----------------------------------------------------------------------------
    // 按名称启动驱动通信实例，支持真实连接或仅求值预览模式
    bool StartNamed(const std::string& name, const project::GraphBundle& graph,
        const std::string& endpoint, bool preview = false);
    // 停止指定名称的驱动实例并释放工作线程与协议运行时
    void StopNamed(const std::string& name);
    bool IsRunningNamed(const std::string& name);
    bool IsPreviewNamed(const std::string& name);
    std::vector<std::string> RunningNames();
    bool IsConnectedNamed(const std::string& name);
    std::vector<std::string> ConnectedNames();
    // 查询并汇总指定驱动实例当前所处的链路连接状态
    LinkState GetLinkStateNamed(const std::string& name);

    // ----------------------------------------------------------------------------
    // 输入注入与求值策略控制
    // ----------------------------------------------------------------------------
    // 批量设置指定驱动实例的输入键值映射表
    void SetKeyMapNamed(const std::string& name, const std::map<std::string, double>& keys);
    void SetKeyNamed(const std::string& name, const std::string& key, double value);

    // 逻辑图求值触发策略枚举，支持变更触发、持续求值与手动触发
    enum class EvalPolicy { OnChange = 0, Always = 1, Manual = 2 };
    // 设置指定驱动实例的逻辑图求值触发策略
    void       SetEvalPolicyNamed(const std::string& name, EvalPolicy p);
    EvalPolicy GetEvalPolicyNamed(const std::string& name);
    // 触发指定驱动实例执行指定次数的强制逻辑求值
    void       SimulateOnceNamed(const std::string& name, int count = 1);
    bool       TickRequiredNamed(const std::string& name);
    long long  GetEvalCountNamed(const std::string& name);
    long long  GetSkipCountNamed(const std::string& name);

    // ----------------------------------------------------------------------------
    // 统计快照与实时诊断数据
    // ----------------------------------------------------------------------------
    // 驱动实例聚合收发统计、响应延迟抖动与实时速率快照
    struct Stats
    {
        long long frames = 0;
        long long errors = 0;
        long long recv = 0;
        int       lastSize = 0;
        long long txBytes = 0;
        long long rxBytes = 0;
        double    lastTxAge = -1.0;
        double    lastRxAge = -1.0;
        double    responseMs = -1.0;
        double    jitterMs = -1.0;
        double    txRate = 0.0;
        double    rxRate = 0.0;
        double    errorRate = 0.0;
        double    evalRate = 0.0;
        double    txKbps = 0.0;
        double    rxKbps = 0.0;
        std::string lastError;
    };
    // 清零指定驱动实例及其下属端口的累计统计计数
    void ResetStatsNamed(const std::string& name);
// 获取指定驱动实例的聚合统计快照并刷新瞬时收发速率
Stats GetStatsNamed(const std::string& name);

    // 单个通信端口的收发帧数、错误数与累计字节统计结构
    struct PortStats
    {
        std::string name;
        long long   frames = 0;
        long long   errors = 0;
        long long   recv = 0;
        int         lastSize = 0;
        long long   txBytes = 0;
        long long   rxBytes = 0;
    };
    std::vector<PortStats> GetPortStatsNamed(const std::string& name);
    // 按协议帧名称汇总的收发计数、流量与末帧长度统计结构
    struct FrameStats { std::string name; long long frames = 0; long long bytes = 0; int lastSize = 0; bool rx = false; };
    // 最近一次收发协议帧的原始字节载荷与方向快照
    struct FrameBytes { std::string name; std::vector<uint8_t> bytes; bool rx = false; };
    // 获取指定实例各端口最新收发帧的原始字节快照列表
    std::vector<FrameBytes> GetFrameBytesNamed(const std::string& name);
    // 获取指定实例各端口按帧名称汇总的收发统计列表
    std::vector<FrameStats> GetFrameStatsNamed(const std::string& name);
    // 获取指定实例最近解码并缓存的接收字段数值映射
    std::map<std::string, double> GetReceivedValuesNamed(const std::string& name);
    // 获取指定实例各接收字段距上次更新的滞后秒数映射
    std::map<std::string, double> GetReceivedAgesNamed(const std::string& name);

    // 逻辑图全局变量名称、数值、类型与选项标签的快照结构
    struct GlobalSnapshot
    {
        std::string              name;
        double                   value = 0.0;
        int                      type = 0;
        std::vector<std::string> labels;
    };
    // 获取指定实例最近一次求值后的全局变量快照列表
    std::vector<GlobalSnapshot>   GetGlobalValuesNamed(const std::string& name);
    // 获取指定实例最近一次逻辑求值产生的输出字段数值映射
    std::map<std::string, double> GetOutputValuesNamed(const std::string& name);}
