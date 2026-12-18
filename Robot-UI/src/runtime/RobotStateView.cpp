// ==========================================================================
// RobotStateView.cpp — 从 drive:: 汇总运行状态（只读）
// ==========================================================================
#include "RobotStateView.h"

#include "Driver.h"
#include "TelemetryStore.h"

#include <algorithm>
#include <cctype>


bool RobotStateView::IsLinked() const
{
    return !drive::ConnectedNames().empty();
}

int RobotStateView::GetConnectionCount() const
{
    return (int)drive::ConnectedNames().size();
}

void RobotStateView::UnlinkAll()
{
    for (const auto& name : drive::RunningNames())
        drive::StopNamed(name);
}
