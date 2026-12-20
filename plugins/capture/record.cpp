// ============================================================================
// File   : plugins/capture/record.cpp
// Module : Plugin / Capture
// Brief  : 基于 Media Foundation 实现后台线程区域录屏与 H.264 视频编码写入
// Details:
//   - 内部 SinkWriter 封装 IMFSinkWriter，配置 H.264 输出与 RGB32 输入流并逐帧垂直翻转写入样本
//   - RecordLoop 在后台线程按目标帧率节拍抓取窗口区域像素并计算样本时间戳
//   - 实现 RecordStart、RecordStop、RecordIsActive 与 RecordStats 控制录屏状态并统计帧数与时长
// ============================================================================
#include "record.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <codecapi.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <cstdio>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")

namespace {

// ----------------------------------------------------------------------------
// 全局状态与错误处理
// ----------------------------------------------------------------------------
std::atomic<bool> g_Active{ false };
std::thread       g_Thread;
std::atomic<int>  g_Frames{ 0 };
std::atomic<int>  g_Dropped{ 0 };
std::atomic<double> g_Seconds{ 0.0 };
std::mutex        g_ErrorMutex;
std::string       g_LastError;

void SetError(const char *msg)
{
    std::lock_guard<std::mutex> lock(g_ErrorMutex);
    g_LastError = msg;
}

// ----------------------------------------------------------------------------
// Media Foundation 编码封装
// ----------------------------------------------------------------------------
// 封装 IMFSinkWriter 实现 BGRA 帧到 H.264 视频流的编码写入
struct SinkWriter
{
    IMFSinkWriter    *writer = nullptr;
    DWORD             stream = 0;
    LONGLONG          startTime = 0;
    LONGLONG          frameDuration = 0;

    // 初始化 H.264 输出流与 RGB32 输入格式并启动编码写入会话
    bool Open(const std::wstring &path, int w, int h, int fps, int bitrateKbps)
    {
        if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &writer)))
            return false;

        IMFMediaType *outType = nullptr;
        MFCreateMediaType(&outType);
        outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
        outType->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)bitrateKbps * 1000);
        outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(outType, MF_MT_FRAME_SIZE, (UINT32)w, (UINT32)h);
        MFSetAttributeRatio(outType, MF_MT_FRAME_RATE, (UINT32)fps, 1);
        MFSetAttributeRatio(outType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        HRESULT hr = writer->AddStream(outType, &stream);
        outType->Release();
        if (FAILED(hr)) return false;

        IMFMediaType *inType = nullptr;
        MFCreateMediaType(&inType);
        inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inType, MF_MT_FRAME_SIZE, (UINT32)w, (UINT32)h);
        MFSetAttributeRatio(inType, MF_MT_FRAME_RATE, (UINT32)fps, 1);
        MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        hr = writer->SetInputMediaType(stream, inType, nullptr);
        inType->Release();
        if (FAILED(hr)) return false;

        hr = writer->BeginWriting();
        if (FAILED(hr)) return false;

        // Media Foundation 时间基为 100 纳秒，据此换算单帧持续时长
        frameDuration = 10'000'000LL / fps;
        return true;
    }

    // 将单帧 BGRA 像素数据封装为 IMFSample 并送入编码器
    bool Write(const BYTE *bgra, int w, int h, LONGLONG timeNs)
    {
        const DWORD bufSize = (DWORD)(w * h * 4);

        IMFMediaBuffer *buffer = nullptr;
        if (FAILED(MFCreateMemoryBuffer(bufSize, &buffer)))
            return false;

        BYTE *dst = nullptr;
        if (FAILED(buffer->Lock(&dst, nullptr, nullptr)))
        {
            buffer->Release();
            return false;
        }
        const int rowBytes = w * 4;
        // 将顶行在前的 BGRA 像素按行垂直翻转以匹配 RGB32 自底向上布局
        for (int y = 0; y < h; ++y)
            std::memcpy(dst + (size_t)(h - 1 - y) * rowBytes,
                        bgra + (size_t)y * rowBytes, rowBytes);
        buffer->Unlock();
        buffer->SetCurrentLength(bufSize);

        IMFSample *sample = nullptr;
        if (FAILED(MFCreateSample(&sample)))
        {
            buffer->Release();
            return false;
        }

        sample->AddBuffer(buffer);
        sample->SetSampleTime(timeNs);
        sample->SetSampleDuration(frameDuration);

        const bool ok = SUCCEEDED(writer->WriteSample(stream, sample));

        sample->Release();
        buffer->Release();
        return ok;
    }

    // 提交媒体容器尾信息并释放 IMFSinkWriter 接口引用
    void Close()
    {
        if (writer)
        {
            writer->Finalize();
            writer->Release();
            writer = nullptr;
        }
    }
};

// ----------------------------------------------------------------------------
// 桌面采集与录屏主循环
// ----------------------------------------------------------------------------
// 在独立线程中通过 DXGI Desktop Duplication 采集桌面并编码输出
void RecordLoop(HWND hwnd, std::wstring path, int fps, int bitrateKbps,
                int rx, int ry, int rw, int rh)
{
    // 录屏工作线程需以 MTA 模式初始化 COM 以驱动 Media Foundation
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    g_Frames = 0;
    g_Dropped = 0;
    g_Seconds = 0.0;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    POINT tl{ 0, 0 };
    ClientToScreen(hwnd, &tl);

    int regionX = tl.x;
    int regionY = tl.y;
    int regionW = rc.right - rc.left;
    int regionH = rc.bottom - rc.top;

    // 仅当传入正数裁剪宽高时使用指定屏幕坐标，否则回退为 hwnd 客户区
    if (rw > 0 && rh > 0)
    {
        regionX = rx;
        regionY = ry;
        regionW = rw;
        regionH = rh;
    }

    char regionLog[256];
    std::snprintf(regionLog, sizeof(regionLog),
                  "record region: %d,%d %dx%d (hwnd client)", regionX, regionY, regionW, regionH);
    OutputDebugStringA(regionLog);

    if (regionW <= 0 || regionH <= 0)
    {
        SetError("Invalid window size");
        g_Active = false;
        return;
    }

    // H.264 编码器要求视频宽高为偶数，按位清除最低位对齐
    regionW &= ~1;
    regionH &= ~1;

    ID3D11Device        *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL    level{};

    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, &level, &context)))
    {
        SetError("Failed to create D3D11 device");
        g_Active = false;
        return;
    }

    IDXGIDevice *dxgiDevice = nullptr;
    HRESULT hr = device->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgiDevice);

    IDXGIAdapter *adapter = nullptr;
    if (SUCCEEDED(hr) && dxgiDevice)
        hr = dxgiDevice->GetAdapter(&adapter);

    IDXGIOutput *output = nullptr;
    if (SUCCEEDED(hr) && adapter)
        hr = adapter->EnumOutputs(0, &output);

    IDXGIOutput1 *output1 = nullptr;
    if (SUCCEEDED(hr) && output)
        hr = output->QueryInterface(__uuidof(IDXGIOutput1), (void **)&output1);

    IDXGIOutputDuplication *dupl = nullptr;
    if (SUCCEEDED(hr) && output1)
        hr = output1->DuplicateOutput(device, &dupl);

    if (FAILED(hr) || !dupl)
    {
        SetError(hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE
                     ? "Desktop Duplication busy (another recorder is running)"
                     : "Desktop Duplication initialization failed");
        if (output1)    output1->Release();
        if (output)     output->Release();
        if (adapter)    adapter->Release();
        if (dxgiDevice) dxgiDevice->Release();
        context->Release();
        device->Release();
        g_Active = false;
        return;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width            = (UINT)regionW;
    td.Height           = (UINT)regionH;
    td.MipLevels        = 1;
    td.ArraySize        = 1;
    td.Format           = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage            = D3D11_USAGE_STAGING;
    td.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D *staging = nullptr;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &staging)))
    {
        SetError("Failed to create staging texture");
        dupl->Release();
        output1->Release();
        output->Release();
        adapter->Release();
        dxgiDevice->Release();
        context->Release();
        device->Release();
        g_Active = false;
        return;
    }

    SinkWriter sink;
    if (!sink.Open(path, regionW, regionH, fps, bitrateKbps))
    {
        SetError("Encoder initialization failed (H.264 unavailable)");
        staging->Release();
        dupl->Release();
        output1->Release();
        output->Release();
        adapter->Release();
        dxgiDevice->Release();
        context->Release();
        device->Release();
        g_Active = false;
        return;
    }

    LARGE_INTEGER freq{}, t0{}, now{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    const auto frameInterval = std::chrono::microseconds(1'000'000 / fps);
    auto nextFrame = std::chrono::steady_clock::now();

    std::vector<BYTE> pixels((size_t)regionW * regionH * 4);

    while (g_Active)
    {
        // 按固定帧间隔绝对时间点节流，避免循环耗时累积导致帧率漂移
        std::this_thread::sleep_until(nextFrame);
        nextFrame += frameInterval;

        DXGI_OUTDUPL_FRAME_INFO info{};
        IDXGIResource *resource = nullptr;
        hr = dupl->AcquireNextFrame(0, &info, &resource);

        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            continue;

        if (FAILED(hr))
        {
            if (hr == DXGI_ERROR_ACCESS_LOST)
            {
                SetError("Desktop Duplication lost (display mode changed)");
                break;
            }
            ++g_Dropped;
            continue;
        }

        // LastPresentTime 为 0 表示无新画面提交，需释放帧锁后跳过编码
        if (!info.LastPresentTime.QuadPart)
        {
            dupl->ReleaseFrame();
            if (resource) resource->Release();
            continue;
        }

        ID3D11Texture2D *desktop = nullptr;
        resource->QueryInterface(__uuidof(ID3D11Texture2D), (void **)&desktop);

        if (desktop)
        {
            D3D11_TEXTURE2D_DESC dd{};
            desktop->GetDesc(&dd);

            D3D11_BOX box{};
            box.left   = (UINT)regionX;
            box.top    = (UINT)regionY;
            box.right  = (UINT)(regionX + regionW);
            box.bottom = (UINT)(regionY + regionH);
            box.front  = 0;
            box.back   = 1;

            // 校验裁剪区域未越界桌面纹理尺寸，防止 CopySubresourceRegion 触发设备异常
            if (box.right <= dd.Width && box.bottom <= dd.Height)
            {
                context->CopySubresourceRegion(staging, 0, 0, 0, 0, desktop, 0, &box);

                D3D11_MAPPED_SUBRESOURCE map{};
                if (SUCCEEDED(context->Map(staging, 0, D3D11_MAP_READ, 0, &map)))
                {
                    for (int y = 0; y < regionH; ++y)
                        std::memcpy(pixels.data() + (size_t)y * regionW * 4,
                                    (BYTE *)map.pData + (size_t)y * map.RowPitch,
                                    (size_t)regionW * 4);
                    context->Unmap(staging, 0);

                    QueryPerformanceCounter(&now);
                    // 基于 QPC 高精度时钟计算相对首帧的 100 纳秒时间戳
                    const LONGLONG ts = (now.QuadPart - t0.QuadPart) * 10'000'000LL / freq.QuadPart;

                    if (!sink.Write(pixels.data(), regionW, regionH, ts))
                        ++g_Dropped;
                    else
                        ++g_Frames;

                    g_Seconds = (double)ts / 10'000'000.0;
                }
                else
                {
                    ++g_Dropped;
                }
            }

            desktop->Release();
        }

        // 必须在下一次 AcquireNextFrame 前配对释放当前采集帧与资源引用
        dupl->ReleaseFrame();
        if (resource) resource->Release();
    }

    // 先提交并关闭编码器，再按依赖逆序释放 D3D11 与 DXGI COM 资源
    sink.Close();

    staging->Release();
    dupl->Release();
    output1->Release();
    output->Release();
    adapter->Release();
    dxgiDevice->Release();
    context->Release();
    device->Release();

    g_Active = false;
}

}

// ----------------------------------------------------------------------------
// 外部控制接口实现
// ----------------------------------------------------------------------------
// 原子抢占录屏状态、校验参数默认值并启动后台采集线程
bool RecordStart(HWND hwnd, const wchar_t *path, int fps, int bitrateKbps,
                 int rx, int ry, int rw, int rh)
{
    // 通过原子 exchange 保证并发调用时仅允许启动一个录屏会话
    if (g_Active.exchange(true))
        return false;

    if (fps <= 0)  fps = 30;
    if (bitrateKbps <= 0) bitrateKbps = 8000;

    {
        std::lock_guard<std::mutex> lock(g_ErrorMutex);
        g_LastError.clear();
    }

    // 若上一轮线程自然退出但尚未 join，启动新线程前先回收其句柄
    if (g_Thread.joinable())
        g_Thread.join();

    g_Thread = std::thread(RecordLoop, hwnd, std::wstring(path), fps, bitrateKbps, rx, ry, rw, rh);
    return true;
}

// 置位停止标志并等待后台录屏线程完全结束
void RecordStop()
{
    g_Active.store(false);
    if (g_Thread.joinable())
        g_Thread.join();
}

bool RecordIsActive()
{
    return g_Active.load();
}

// 读取当前已写入帧数、丢帧数与录制秒数统计
void RecordStats(int &outFrames, int &outDropped, double &outSeconds)
{
    outFrames  = g_Frames.load();
    outDropped = g_Dropped.load();
    outSeconds = g_Seconds.load();
}
