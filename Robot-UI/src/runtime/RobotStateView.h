#pragma once
// ==========================================================================
// RobotStateView.h — 运行状态只读视图（数据源：drive::）
// --------------------------------------------------------------------------
// 背景：旧的 legacy/RobotStatus 既是"连接池状态机"又是"UI/插件的数据源"。
// 连接池部分已由 drive:: 取代（每条链路一个驱动线程），这里只保留**读取侧**：
//   IsLinked / GetConnectionCount / 传感器值 / 模式名 / 发送频率
// 供 RuntimePanel 与插件状态快照使用；不再持有连接、不再维护重试/发送帧开关。
//
// 传感器值不再来自旧解析器，而是从 drive 收到的字段里按名字匹配：
//   字段名含 "temp"  → 温度；含 "humid" → 湿度；含 "depth" → 深度
// （协议里没有这些字段时，对应行自然不显示。）
// ==========================================================================


#include <map>
#include <string>

class RobotStateView
{
public:
    // ---- 宿主注入（每帧或换工程时刷新）----
    void SetSendFreqHz(int hz) { m_SendFreqHz = hz > 0 ? hz : 100; }

    // ---- 读取侧（与原 RobotStatus 同名，便于调用点平滑迁移）----
    bool IsLinked() const;
    int  GetConnectionCount() const;
    int  GetSendFreqHz() const { return m_SendFreqHz; }
    // 停止所有链路（原 RobotStatus::UnlinkAll 的等价语义）
    void UnlinkAll();

private:
    int  m_SendFreqHz = 100;
};
