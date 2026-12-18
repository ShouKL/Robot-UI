#pragma once
// ============================================================================
// record.h — 录屏（Desktop Duplication + Media Foundation）
// ----------------------------------------------------------------------------
// 为什么不用 WGC：Windows 不允许进程捕获自己的窗口（E_ACCESSDENIED）。
// 在不引入独立 helper 进程的前提下，Desktop Duplication 是唯一能在同进程内
// 拿到 GPU 侧帧的方式；代价是只能录「屏幕上可见的区域」。
// ============================================================================

#include <windows.h>
#include <string>

// 开始录制窗口客户区；path 为 UTF-16 输出路径
// region 为屏幕坐标的裁剪矩形（rx,ry,rw,rh）；rw <= 0 表示整窗
bool RecordStart(HWND hwnd, const wchar_t *path, int fps, int bitrateKbps,
                 int rx = 0, int ry = 0, int rw = 0, int rh = 0);
void RecordStop();
bool RecordIsActive();

// 统计信息（供 UI 显示）
void RecordStats(int &outFrames, int &outDropped, double &outSeconds);
