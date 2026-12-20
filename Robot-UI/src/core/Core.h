// ============================================================================
// File   : Robot-UI/src/core/Core.h
// Module : Core / Common
// Brief  : 集中包含平台基础头、STL 容器、ImGui 家族及日志库的核心公共头文件
// Details:
//   - 在 Windows 平台预定义精简宏并按序包含 winsock2.h 与 windows.h
//   - 统一聚合常用 STL 容器、原子操作、线程与同步原语等标准库头文件
//   - 定义数学运算宏，引入 ImGui、节点编辑器、yaml-cpp 与 Walnut 日志头
// ============================================================================
#pragma once

// ----------------------------------------------------------------------------
// Windows 系统头顺序约束
// ----------------------------------------------------------------------------
#if defined(_WIN32) || defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
// winsock2.h 必须先于 windows.h 包含以避免 winsock.h 重定义冲突
#include <winsock2.h>
#include <windows.h>
#endif

// ----------------------------------------------------------------------------
// C++ 标准库公共聚合头
// ----------------------------------------------------------------------------
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <queue>
// 须在包含 imgui.h 前定义以启用 ImVec2 等数学运算符重载
#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_node_editor.h>
#include <yaml-cpp/yaml.h>
#include "Walnut/Core/Log.h"
