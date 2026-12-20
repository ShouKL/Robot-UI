// ============================================================================
// File   : plugins/capture/record.h
// Module : Plugin / Capture
// Brief  : 声明窗口区域录屏的启停控制、运行状态查询与统计读取接口
// Details:
//   - 声明 RecordStart，支持指定目标 HWND、输出路径、帧率、码率及可选裁剪区域 (rx, ry, rw, rh)
//   - 声明 RecordStop、RecordIsActive 与 RecordStats，用于停止录制及获取已录帧数、丢帧数和录制秒数
// ============================================================================
#pragma once

#include <windows.h>
#include <string>

// ----------------------------------------------------------------------------
// 录屏控制与统计接口
// ----------------------------------------------------------------------------
// 启动后台录屏线程，未指定裁剪宽高时默认录制 hwnd 客户区
bool RecordStart(HWND hwnd, const wchar_t *path, int fps, int bitrateKbps,
                 int rx = 0, int ry = 0, int rw = 0, int rh = 0);
// 请求停止录屏并阻塞等待后台采集线程安全退出
void RecordStop();
bool RecordIsActive();

// 以原子快照读取当前已编码帧数、丢帧数与累计录屏时长
void RecordStats(int &outFrames, int &outDropped, double &outSeconds);
