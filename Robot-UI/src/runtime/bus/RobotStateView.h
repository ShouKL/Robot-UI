// ============================================================================
// File   : Robot-UI/src/runtime/bus/RobotStateView.h
// Module : Runtime / Bus
// Brief  : 声明机器人连接状态与发送频率的轻量查询及控制视图类
// Details:
//   - 声明 RobotStateView 类，维护默认 100 Hz 的 m_SendFreqHz 及频率读写接口
//   - 声明 IsLinked()、GetConnectionCount() 与 UnlinkAll() 连接状态控制接口
// ============================================================================
#pragma once

// 提供驱动连接状态、连接计数、发送频率与全量断开的视图接口
class RobotStateView
{
public:
    void SetSendFreqHz(int hz) { m_SendFreqHz = hz > 0 ? hz : 100; }

    bool IsLinked() const;
    int  GetConnectionCount() const;
    int  GetSendFreqHz() const { return m_SendFreqHz; }
    // 停止所有运行中的驱动实例以断开全部连接
    void UnlinkAll();

private:
    int  m_SendFreqHz = 100;
};
