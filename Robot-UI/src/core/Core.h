#pragma once
// ==========================================================================
// Core.h — 公共包含：平台 / 标准库 / ImGui / YAML / 日志
// --------------------------------------------------------------------------
// 这里只放"几乎每个翻译单元都要用"的头，不放任何类型定义。
// 原先塞在本文件里的三样东西已各自独立，按需包含：
//   版本号          -> core/Version.h
//   列表管理器基类   -> core/ManagerBase.h
//   编辑草稿基类     -> core/EditDraftBase.h
// ==========================================================================
// ---- Windows ----
#if defined(_WIN32) || defined(_WIN64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#endif
// ---- C ----
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
// ---- C++ ----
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
// ---- Dear ImGui ----
#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_node_editor.h>
#include <yaml-cpp/yaml.h>
// ---- Walnut ----
#include "Walnut/Core/Log.h"
