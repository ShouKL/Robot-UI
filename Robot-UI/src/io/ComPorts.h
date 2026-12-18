#pragma once
// ==========================================================================
// ComPorts.h — 串口枚举（从 legacy/RobotComm 迁出，协议编辑器还在用）
// ==========================================================================
#include <string>
#include <vector>

// 直接尝试打开 COM1..COM256，能打开即视为存在（不依赖驱动枚举 API）
std::vector<std::string> ListAvailableComPorts();