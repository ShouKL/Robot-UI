// ============================================================================
// File   : Robot-UI/src/runtime/bus/RobotStateView.cpp
// Module : Runtime / Bus
// Brief  : 实现机器人连接状态视图查询与运行链路统一断开控制逻辑
// Details:
//   - 通过 drive::ConnectedNames() 实现 IsLinked() 与 GetConnectionCount() 查询
//   - 在 UnlinkAll() 中遍历 drive::RunningNames() 并调用 drive::StopNamed() 停止运行链路
// ============================================================================
#include "runtime/bus/RobotStateView.h"
#include "runtime/comm/DriveRuntime.h"

// ----------------------------------------------------------------------------
// 驱动连接状态查询与控制
// ----------------------------------------------------------------------------
bool RobotStateView::IsLinked() const
{
    return !drive::ConnectedNames().empty();
}

int RobotStateView::GetConnectionCount() const
{
    return (int)drive::ConnectedNames().size();
}

// 停止当前所有运行中的驱动实例以断开全部连接
void RobotStateView::UnlinkAll()
{
    // 遍历 RunningNames 而非 ConnectedNames，确保正在建连的实例也被停止
    for (const auto& name : drive::RunningNames())
        drive::StopNamed(name);
}
