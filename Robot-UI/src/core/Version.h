#pragma once
// ==========================================================================
// Version.h — 单一版本源
// --------------------------------------------------------------------------
// About 面板、.kernel 版本闸门、原生插件 ABI 校验都读这里。
// 改动版本号只需改本文件；插件侧 (plugins/premake5.lua 的 pluginHostVersion)
// 必须与 ROBOTUI_VERSION 保持一致。
// ==========================================================================
#define ROBOTUI_VERSION_MAJOR 1
#define ROBOTUI_VERSION_MINOR 0
#define ROBOTUI_VERSION_PATCH 0
// 用于插件兼容性比较的纯版本串（必须与插件 getCompatibleVersion() 一致）
#define ROBOTUI_VERSION "1.0.0"
// 用于界面展示
#define ROBOTUI_VERSION_DISPLAY "v1.0.0"
