// ============================================================================
// record.cpp — 桌面复制 + Media Foundation 编码
// ----------------------------------------------------------------------------
// 线程模型：一个独立工作线程做「抓帧 → 裁剪 → 送编码器」，主线程只读统计。
// 编码走 MF 的 H.264（有硬件 MFT 时自动用硬件，否则软件）。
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

// ---------------------------------------------------------------------------
// 编码器封装
// ---------------------------------------------------------------------------

struct SinkWriter
{
    IMFSinkWriter    *writer = nullptr;
    DWORD             stream = 0;
    LONGLONG          startTime = 0;
    LONGLONG          frameDuration = 0;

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
        inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);   // 编码器内部转 NV12
        inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(inType, MF_MT_FRAME_SIZE, (UINT32)w, (UINT32)h);
        MFSetAttributeRatio(inType, MF_MT_FRAME_RATE, (UINT32)fps, 1);
        MFSetAttributeRatio(inType, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);

        hr = writer->SetInputMediaType(stream, inType, nullptr);
        inType->Release();
        if (FAILED(hr)) return false;

        hr = writer->BeginWriting();
        if (FAILED(hr)) return false;

        frameDuration = 10'000'000LL / fps;
        return true;
    }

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
        // MFVideoFormat_RGB32 约定 bottom-up（与 DIB 一致）：
        // 我们抓到的数据是 top-down，必须逐行倒序写入，否则视频上下颠倒
        const int rowBytes = w * 4;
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

// ---------------------------------------------------------------------------
// 抓帧线程
// ---------------------------------------------------------------------------

void RecordLoop(HWND hwnd, std::wstring path, int fps, int bitrateKbps,
                int rx, int ry, int rw, int rh)
{
    // 录制线程必须是 MTA（Media Foundation / DXGI）
    const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    g_Frames = 0;
    g_Dropped = 0;
    g_Seconds = 0.0;

    // 目标区域（客户区，屏幕坐标）
    RECT rc{};
    GetClientRect(hwnd, &rc);
    POINT tl{ 0, 0 };
    ClientToScreen(hwnd, &tl);

    int regionX = tl.x;
    int regionY = tl.y;
    int regionW = rc.right - rc.left;
    int regionH = rc.bottom - rc.top;

    // 有选区时只录那块（屏幕坐标）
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
        SetError("窗口尺寸无效");
        g_Active = false;
        return;
    }

    // 偶数尺寸：H.264 的 NV12 要求
    regionW &= ~1;
    regionH &= ~1;

    // ---- D3D11 ----
    ID3D11Device        *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    D3D_FEATURE_LEVEL    level{};

    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                 D3D11_SDK_VERSION, &device, &level, &context)))
    {
        SetError("D3D11 设备创建失败");
        g_Active = false;
        return;
    }

    // ---- Desktop Duplication ----
    IDXGIDevice *dxgiDevice = nullptr;
    device->QueryInterface(__uuidof(IDXGIDevice), (void **)&dxgiDevice);

    IDXGIAdapter *adapter = nullptr;
    dxgiDevice->GetAdapter(&adapter);

    IDXGIOutput *output = nullptr;
    HRESULT hr = adapter->EnumOutputs(0, &output);

    IDXGIOutput1 *output1 = nullptr;
    if (SUCCEEDED(hr))
        hr = output->QueryInterface(__uuidof(IDXGIOutput1), (void **)&output1);

    IDXGIOutputDuplication *dupl = nullptr;
    if (SUCCEEDED(hr))
        hr = output1->DuplicateOutput(device, &dupl);

    if (FAILED(hr))
    {
        SetError(hr == DXGI_ERROR_NOT_CURRENTLY_AVAILABLE
                     ? "桌面复制被占用（另一个录屏正在运行）"
                     : "桌面复制初始化失败");
        if (output1) output1->Release();
        if (output)  output->Release();
        if (adapter) adapter->Release();
        dxgiDevice->Release();
        context->Release();
        device->Release();
        g_Active = false;
        return;
    }

    // ---- 裁剪目标纹理 ----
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
        SetError("暂存纹理创建失败");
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

    // ---- 编码器 ----
    SinkWriter sink;
    if (!sink.Open(path, regionW, regionH, fps, bitrateKbps))
    {
        SetError("编码器初始化失败（H.264 不可用）");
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
        // 节奏控制
        std::this_thread::sleep_until(nextFrame);
        nextFrame += frameInterval;

        // 取一帧桌面
        DXGI_OUTDUPL_FRAME_INFO info{};
        IDXGIResource *resource = nullptr;
        hr = dupl->AcquireNextFrame(0, &info, &resource);

        if (hr == DXGI_ERROR_WAIT_TIMEOUT)
            continue;   // 屏幕没变化，正常

        if (FAILED(hr))
        {
            if (hr == DXGI_ERROR_ACCESS_LOST)
            {
                SetError("桌面复制丢失（显示模式变化）");
                break;
            }
            ++g_Dropped;
            continue;
        }

        if (!info.LastPresentTime.QuadPart)
        {
            // 只是光标移动，没有新画面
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

            // 桌面上属于该窗口的那块
            D3D11_BOX box{};
            box.left   = (UINT)regionX;
            box.top    = (UINT)regionY;
            box.right  = (UINT)(regionX + regionW);
            box.bottom = (UINT)(regionY + regionH);
            box.front  = 0;
            box.back   = 1;

            // 越界时跳过（窗口部分在屏幕外）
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

        dupl->ReleaseFrame();
        if (resource) resource->Release();
    }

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

} // namespace

// ---------------------------------------------------------------------------

bool RecordStart(HWND hwnd, const wchar_t *path, int fps, int bitrateKbps,
                 int rx, int ry, int rw, int rh)
{
    if (g_Active.exchange(true))
        return false;

    if (fps <= 0)  fps = 30;
    if (bitrateKbps <= 0) bitrateKbps = 8000;

    {
        std::lock_guard<std::mutex> lock(g_ErrorMutex);
        g_LastError.clear();
    }

    if (g_Thread.joinable())
        g_Thread.join();

    g_Thread = std::thread(RecordLoop, hwnd, std::wstring(path), fps, bitrateKbps, rx, ry, rw, rh);
    return true;
}

void RecordStop()
{
    if (!g_Active.exchange(false))
        return;

    if (g_Thread.joinable())
        g_Thread.join();
}

bool RecordIsActive()
{
    return g_Active.load();
}

void RecordStats(int &outFrames, int &outDropped, double &outSeconds)
{
    outFrames  = g_Frames.load();
    outDropped = g_Dropped.load();
    outSeconds = g_Seconds.load();
}
