// ============================================================================
// File   : plugins/capture/capture.cpp
// Module : Plugin / Capture
// Brief  : 实现屏幕区域、面板窗口与全屏截图及录屏调度插件，含参数持久化与图像输出
// Details:
//   - 定义 Settings、Image32、CaptureRequest 结构，通过 LoadSettings/SaveSettings 读写插件配置
//   - 提供 CaptureClient、Crop、EncodeToFile（WIC）与 CopyToClipboard 完成截图采集、裁剪、编码及剪贴板写入
//   - 利用 PanelUnderCursor/PanelRectPx 定位目标面板，在 RUI_PLUGIN_SHUTDOWN_BEGIN 中停止录屏并清理预览
// ============================================================================
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include "../sdk/rui_plugin.h"
#include "../sdk/rui_ui.h"
#include "../sdk/rui_util.h"
#include "record.h"
#include "preview.h"

#include <imgui.h>
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wincodec.h>
#include <mfapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "mfplat.lib")

namespace ui = rui::ui;

// ----------------------------------------------------------------------------
// 模式枚举与插件配置
// ----------------------------------------------------------------------------
enum class Mode { Shot = 0, Record = 1 };
enum class Kind { Rect = 0, Window = 1, Full = 2 };

static const char *kKindNames[] = { "Region", "Window", "Fullscreen" };

// 保存截图、录屏及区域选择相关的持久化配置参数
struct Settings
{
    int         mode = 0;
    int         kind = 0;
    std::string panelName;
    int         rect[4] = { 0, 0, 0, 0 };
    int         baseW = 0, baseH = 0;
    bool        hasRect = false;

    std::string dir;
    int         format = 0;
    int         jpegQuality = 92;
    bool        showBox = true;
    bool        toClipboard = true;
    bool        saveFile = true;
    float       delaySeconds = 0.0f;
    int         recFps = 30;
    int         recBitrate = 8000;
};

// ----------------------------------------------------------------------------
// 全局运行状态与线程同步
// ----------------------------------------------------------------------------
static Settings g_Set;

static char        g_Status[256] = "Ready";
static std::mutex  g_StatusMutex;

static std::atomic<bool> g_Busy{ false };
static std::atomic<bool> g_ShuttingDown{ false };
static std::thread  g_CaptureThread;
static std::thread  g_PickThread;
static bool         g_ComOwned = false;
static std::string  g_LastSaved;
static ULONGLONG    g_ToastUntil = 0;
static std::string  g_ToastText;
static std::atomic<bool> g_HideOverlay{ false };

static bool        g_Recording = false;
static std::string g_RecordFile;

static std::vector<std::string>  g_Panels;
static std::vector<const char *> g_PanelPtrs;
static ULONGLONG g_PanelListNextTick = 0;

static bool   g_Picking = false;
static bool   g_DragMoved = false;
static bool   g_PickArmed = false;
static ImVec2 g_DragA(-1, -1), g_DragB(-1, -1);

// ----------------------------------------------------------------------------
// 状态日志与配置持久化
// ----------------------------------------------------------------------------
// 格式化并线程安全地更新状态文本同时写入日志
static void SetStatus(const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    {
        std::lock_guard<std::mutex> lock(g_StatusMutex);
        std::snprintf(g_Status, sizeof(g_Status), "%s", buf);
    }

    RUI_LOG_INFO("[Capture] %s", buf);
}

// 生成用于命名截图和录像文件的本地时间戳字符串
static std::string NowStamp()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

// 将文件名中的系统非法字符及空格替换为下划线
static std::string SanitizeFileName(const std::string &s)
{
    std::string out;
    for (char c : s)
    {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || c == ' ')
            out.push_back('_');
        else
            out.push_back(c);
    }
    return out;
}

// 按自定义目录、工作区和数据目录优先级解析输出路径
static std::string OutputDir()
{
    if (!g_Set.dir.empty())
        return g_Set.dir;

    const RuiHostApi *api = rui::Host();
    if (api && api->workspace_dir && api->workspace_dir()[0])
        return std::string(api->workspace_dir()) + "/screenshots";
    if (api && api->data_dir)
        return std::string(api->data_dir()) + "/screenshots";
    return ".";
}

// 构造插件配置文件 capture.yaml 的完整路径
static std::string SettingsPath()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->data_dir)
        return "capture.yaml";
    return std::string(api->data_dir()) + "/capture.yaml";
}

// 从 UTF-8 配置文件逐行读取并恢复插件参数
static void LoadSettings()
{
    FILE *f = rui::OpenUtf8File(SettingsPath(), L"rb");
    if (!f)
        return;

    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        char key[128] = {}, val[384] = {};
        if (std::sscanf(line, "%127[^:]: %383[^\r\n]", key, val) != 2)
            continue;

        const std::string k = key;
        if      (k == "mode")       g_Set.mode = atoi(val);
        else if (k == "kind")       g_Set.kind = atoi(val);
        else if (k == "panel")      g_Set.panelName = val;
        else if (k == "rect")       std::sscanf(val, "%d,%d,%d,%d",
                                                &g_Set.rect[0], &g_Set.rect[1],
                                                &g_Set.rect[2], &g_Set.rect[3]);
        else if (k == "has_rect")   g_Set.hasRect = atoi(val) != 0;
        else if (k == "base")       std::sscanf(val, "%d,%d", &g_Set.baseW, &g_Set.baseH);
        else if (k == "dir")        g_Set.dir = val;
        else if (k == "format")     g_Set.format = atoi(val);
        else if (k == "quality")    g_Set.jpegQuality = atoi(val);
        else if (k == "clipboard")  g_Set.toClipboard = atoi(val) != 0;
        else if (k == "show_box")   g_Set.showBox = atoi(val) != 0;
        else if (k == "save")       g_Set.saveFile = atoi(val) != 0;
        else if (k == "delay")      g_Set.delaySeconds = (float)atof(val);
        else if (k == "rec_fps")    g_Set.recFps = atoi(val);
        else if (k == "rec_bitrate") g_Set.recBitrate = atoi(val);
    }
    fclose(f);
    RUI_LOG_INFO("[Capture] settings loaded from %s (showBox=%d)", SettingsPath().c_str(), g_Set.showBox ? 1 : 0);
}

// 确保数据目录存在后将当前配置写入 capture.yaml
static void SaveSettings()
{
    const RuiHostApi *api = rui::Host();
    if (api && api->data_dir)
    {
        std::error_code ec;
        // 通过 Utf8Path 转换路径以正确处理 Windows 非 ASCII 目录
        std::filesystem::create_directories(rui::Utf8Path(api->data_dir()), ec);
    }

    FILE *f = rui::OpenUtf8File(SettingsPath(), L"wb");
    if (!f)
        return;

    std::fprintf(f, "# capture — written by the Capture plugin\n");
    std::fprintf(f, "mode: %d\n", g_Set.mode);
    std::fprintf(f, "kind: %d\n", g_Set.kind);
    std::fprintf(f, "panel: %s\n", g_Set.panelName.c_str());
    std::fprintf(f, "rect: %d,%d,%d,%d\n", g_Set.rect[0], g_Set.rect[1], g_Set.rect[2], g_Set.rect[3]);
    std::fprintf(f, "has_rect: %d\n", g_Set.hasRect ? 1 : 0);
    std::fprintf(f, "base: %d,%d\n", g_Set.baseW, g_Set.baseH);
    std::fprintf(f, "dir: %s\n", g_Set.dir.c_str());
    std::fprintf(f, "format: %d\n", g_Set.format);
    std::fprintf(f, "quality: %d\n", g_Set.jpegQuality);
    std::fprintf(f, "clipboard: %d\n", g_Set.toClipboard ? 1 : 0);
    std::fprintf(f, "show_box: %d\n", g_Set.showBox ? 1 : 0);
    std::fprintf(f, "save: %d\n", g_Set.saveFile ? 1 : 0);
    std::fprintf(f, "delay: %.1f\n", g_Set.delaySeconds);
    std::fprintf(f, "rec_fps: %d\n", g_Set.recFps);
    std::fprintf(f, "rec_bitrate: %d\n", g_Set.recBitrate);
    fclose(f);
    RUI_LOG_INFO("[Capture] settings saved to %s (showBox=%d)", SettingsPath().c_str(), g_Set.showBox ? 1 : 0);
}

// ----------------------------------------------------------------------------
// 图像抓取与编码剪贴板
// ----------------------------------------------------------------------------
// 封装 32 位 BGRA 像素缓冲区及其宽高尺寸
struct Image32
{
    int w = 0, h = 0;
    std::vector<BYTE> px;
};

// 通过 GDI BitBlt 抓取指定窗口客户区像素到 Image32
static bool CaptureClient(HWND hwnd, Image32 &out)
{
    RECT rc{};
    if (!GetClientRect(hwnd, &rc))
        return false;

    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0)
        return false;

    POINT origin{ 0, 0 };
    ClientToScreen(hwnd, &origin);

    HDC screenDc = GetDC(nullptr);
    HDC memDc    = CreateCompatibleDC(screenDc);
    HBITMAP bmp  = CreateCompatibleBitmap(screenDc, w, h);
    HGDIOBJ old  = SelectObject(memDc, bmp);

    // 附加 CAPTUREBLT 标志以包含分层窗口及悬浮覆盖层
    const BOOL ok = BitBlt(memDc, 0, 0, w, h, screenDc, origin.x, origin.y, SRCCOPY | CAPTUREBLT);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    // biHeight 取负值使 GetDIBits 输出自顶向下像素序列
    bi.bmiHeader.biHeight      = -h;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h * 4);

    const bool got = (ok != FALSE) &&
                     GetDIBits(memDc, bmp, 0, h, out.px.data(), &bi, DIB_RGB_COLORS) > 0;

    // 按创建逆序恢复旧 GDI 对象并释放 DC 与位图资源
    SelectObject(memDc, old);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return got;
}

// 将 Image32 原地裁剪到有效边界内的指定矩形区域
static bool Crop(Image32 &img, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > img.w) w = img.w - x;
    if (y + h > img.h) h = img.h - y;
    if (w <= 0 || h <= 0)
        return false;

    std::vector<BYTE> dst((size_t)w * h * 4);
    for (int row = 0; row < h; ++row)
        std::memcpy(dst.data() + (size_t)row * w * 4,
                    img.px.data() + ((size_t)(y + row) * img.w + x) * 4,
                    (size_t)w * 4);

    img.px = std::move(dst);
    img.w = w;
    img.h = h;
    return true;
}

// 利用 WIC 编码器将图像写入 PNG 或 JPEG 文件
static bool EncodeToFile(const Image32 &img, const std::wstring &path, int format)
{
    // 静态缓存 WIC 工厂实例以避免重复创建 COM 对象
    static IWICImagingFactory *factory = nullptr;
    if (!factory)
    {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))))
            return false;
    }

    IWICBitmapEncoder     *encoder = nullptr;
    IWICStream            *stream  = nullptr;
    IWICBitmapFrameEncode *frame   = nullptr;
    IWICBitmap            *bitmap  = nullptr;

    const GUID &container = (format == 1) ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng;

    bool ok = SUCCEEDED(factory->CreateEncoder(container, nullptr, &encoder)) &&
              SUCCEEDED(factory->CreateStream(&stream)) &&
              SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
              SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
              SUCCEEDED(frame->Initialize(nullptr));

    if (ok)
    {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
        ok = SUCCEEDED(frame->SetSize((UINT)img.w, (UINT)img.h)) &&
             SUCCEEDED(frame->SetPixelFormat(&fmt)) &&
             SUCCEEDED(factory->CreateBitmapFromMemory((UINT)img.w, (UINT)img.h,
                                                       GUID_WICPixelFormat32bppBGRA,
                                                       (UINT)img.w * 4,
                                                       (UINT)(img.w * img.h * 4),
                                                       const_cast<BYTE *>(img.px.data()),
                                                       &bitmap)) &&
             SUCCEEDED(frame->WriteSource(bitmap, nullptr)) &&
             SUCCEEDED(frame->Commit()) &&
             SUCCEEDED(encoder->Commit());
    }

    // 按依赖逆序逐个释放 WIC 接口指针防止资源泄漏
    if (bitmap)  bitmap->Release();
    if (frame)   frame->Release();
    if (stream)  stream->Release();
    if (encoder) encoder->Release();
    return ok;
}

// 将 32 位图像打包为 CF_DIB 格式写入系统剪贴板
static bool CopyToClipboard(const Image32 &img)
{
    const size_t headerSize = sizeof(BITMAPINFOHEADER);
    const size_t pixelCount = (size_t)img.w * img.h * 4;

    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, headerSize + pixelCount);
    if (!mem)
        return false;

    BYTE *p = (BYTE *)GlobalLock(mem);
    if (!p)
    {
        GlobalFree(mem);
        return false;
    }

    BITMAPINFOHEADER *hdr = (BITMAPINFOHEADER *)p;
    std::memset(hdr, 0, headerSize);
    hdr->biSize        = sizeof(BITMAPINFOHEADER);
    hdr->biWidth       = img.w;
    hdr->biHeight      = img.h;
    hdr->biPlanes      = 1;
    hdr->biBitCount    = 32;
    hdr->biCompression = BI_RGB;
    hdr->biSizeImage   = (DWORD)pixelCount;

    BYTE *dst = p + headerSize;
    // 正高度 DIB 要求自底向上行序，写入时垂直翻转像素行
    for (int y = 0; y < img.h; ++y)
        std::memcpy(dst + (size_t)(img.h - 1 - y) * img.w * 4,
                    img.px.data() + (size_t)y * img.w * 4,
                    (size_t)img.w * 4);

    GlobalUnlock(mem);

    if (!OpenClipboard(nullptr))
    {
        GlobalFree(mem);
        return false;
    }
    EmptyClipboard();
    const bool ok = SetClipboardData(CF_DIB, mem) != nullptr;
    CloseClipboard();

    // 剪贴板接管成功时由系统释放内存，仅失败时手动释放
    if (!ok)
        GlobalFree(mem);
    return ok;
}

// ----------------------------------------------------------------------------
// ImGui 面板名称与区域探测
// ----------------------------------------------------------------------------
// 获取帧缓冲 DPI 缩放系数并在无效时回退为 1.0
static float FramebufferScale()
{
    const ImGuiIO &io = ImGui::GetIO();
    return (io.DisplayFramebufferScale.x > 0.0f) ? io.DisplayFramebufferScale.x : 1.0f;
}

// 剥离 ImGui 窗口 ID 后缀及未保存星号前缀得基础标题
static std::string PanelBaseTitle(std::string name)
{
    const size_t hash = name.find("###");
    if (hash != std::string::npos)
        name.resize(hash);
    while (name.size() >= 2 && name[0] == '*' && name[1] == ' ')
        name.erase(0, 2);
    return name;
}

// 从带路径标识的 ImGui 窗口名提取规范化小写路径
static std::string PanelIdentityPath(const std::string& name)
{
    const size_t hash = name.find("###");
    if (hash == std::string::npos)
        return {};
    const size_t colon = name.find(':', hash + 3);
    if (colon == std::string::npos)
        return {};
    std::string path = name.substr(colon + 1);
    std::replace(path.begin(), path.end(), '/', '\\');
    for (char& c : path)
        c = (char)std::tolower((unsigned char)c);
    return path;
}

// 结合基础标题与可选身份路径比对两个面板名称是否匹配
static bool PanelNameMatches(const std::string& a, const std::string& b)
{
    if (a == b)
        return true;
    const std::string baseA = PanelBaseTitle(a);
    const std::string baseB = PanelBaseTitle(b);
    if (baseA.empty() || baseA != baseB)
        return false;
    const std::string pathA = PanelIdentityPath(a);
    const std::string pathB = PanelIdentityPath(b);
    if (pathA.empty() || pathB.empty())
        return true;
    return pathA == pathB;
}

static std::string PanelDisplayName(const std::string& name)
{
    const std::string base = PanelBaseTitle(name);
    return base.empty() ? name : base;
}

// 获取目标面板像素矩形，精确匹配失败时遍历面板列表匹配
static bool PanelRectPx(const char *title, int out[4])
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->panel_rect || !title || !title[0])
        return false;
    if (api->panel_rect(title, out))
        return true;
    if (!api->panel_list)
        return false;
    const char *names[64] = {};
    const int n = api->panel_list(names, 64);
    for (int i = 0; i < n; ++i)
    {
        if (!names[i] || !names[i][0] || !PanelNameMatches(names[i], title))
            continue;
        if (api->panel_rect(names[i], out))
            return true;
    }
    return false;
}

static std::string g_HoverBuf;

// 探测当前鼠标下的宿主面板名称并记录悬停状态切换
static const char *PanelUnderCursor()
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return nullptr;

    // 优先调用宿主 panel_at 接口直接完成鼠标命中检测
    if (api->panel_at)
    {
        const ImVec2 m = ImGui::GetIO().MousePos;
        char buf[128] = {};
        if (api->panel_at((int)m.x, (int)m.y, buf, (int)sizeof(buf)) && buf[0])
        {
            if (g_HoverBuf != buf)
            {
                g_HoverBuf = buf;
                RUI_LOG_INFO("hover: %s", buf);
            }
            return g_HoverBuf.c_str();
        }
        if (!g_HoverBuf.empty())
        {
            g_HoverBuf.clear();
            RUI_LOG_INFO("hover: (none)");
        }
        return nullptr;
    }

    // 缺少 panel_at 时准备回退至基于视口和面板列表的探测
    if (!api->panel_rect || !api->panel_list)
        return nullptr;

    ImGuiViewport *vp = ImGui::GetMainViewport();
    const ImVec2 m = ImGui::GetIO().MousePos;
    const float s = FramebufferScale();

    const char *names[64] = {};
    const int n = api->panel_list(names, 64);
    for (int i = 0; i < n; ++i)
    {
        if (!names[i] || !names[i][0])
            continue;
        int r[4] = {};
        if (!api->panel_rect(names[i], r))
            continue;

        const ImVec2 a(vp->Pos.x + r[0] / s, vp->Pos.y + r[1] / s);
        const ImVec2 b(a.x + r[2] / s, a.y + r[3] / s);
        if (m.x >= a.x && m.x <= b.x && m.y >= a.y && m.y <= b.y)
            return names[i];
    }
    return nullptr;
}

// 根据当前捕获模式计算目标区域在客户区中的物理像素矩形
static bool CurrentTargetPx(int out[4])
{
    if (g_Set.kind == (int)Kind::Full)
    {
        const RuiHostApi *api = rui::Host();
        HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;
        RECT rc{};
        if (!hwnd || !GetClientRect(hwnd, &rc))
            return false;
        out[0] = 0;
        out[1] = 0;
        out[2] = rc.right;
        out[3] = rc.bottom;
        return true;
    }

    if (g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        return PanelRectPx(g_Set.panelName.c_str(), out);

    if (!g_Set.hasRect || g_Set.rect[2] <= 0 || g_Set.rect[3] <= 0)
        return false;

    int curW = 0, curH = 0;
    const RuiHostApi *api = rui::Host();
    HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;
    RECT rc{};
    if (hwnd && GetClientRect(hwnd, &rc))
    {
        curW = rc.right;
        curH = rc.bottom;
    }

    float sx = 1.0f, sy = 1.0f;
    // 若存在基准窗口尺寸则按当前客户区比例缩放历史选区矩形
    if (g_Set.baseW > 0 && g_Set.baseH > 0 && curW > 0 && curH > 0)
    {
        sx = (float)curW / (float)g_Set.baseW;
        sy = (float)curH / (float)g_Set.baseH;
    }

    out[0] = (int)(g_Set.rect[0] * sx);
    out[1] = (int)(g_Set.rect[1] * sy);
    out[2] = (int)(g_Set.rect[2] * sx);
    out[3] = (int)(g_Set.rect[3] * sy);
    return true;
}

// ----------------------------------------------------------------------------
// 截图请求与异步执行
// ----------------------------------------------------------------------------
// 封装单次异步截图任务的目标模式、像素区域与延时参数
struct CaptureRequest
{
    int   kind = 0;
    int   rect[4] = { 0, 0, 0, 0 };
    bool  hasRect = false;
    float delay = 0.0f;
};

static void RunCaptureOnce(CaptureRequest req);

// 校验忙状态并启动后台线程执行延时倒计时与单次截图任务
static void RequestCapture()
{
    // 使用原子交换 g_Busy 防止并发截图请求重入
    if (g_Busy.exchange(true))
    {
        RUI_LOG_WARN("RequestCapture: busy, skipped");
        return;
    }
    RUI_LOG_INFO("RequestCapture: start");

    CaptureRequest req;
    req.kind    = g_Set.kind;
    req.delay   = g_Set.delaySeconds;
    req.hasRect = CurrentTargetPx(req.rect);

    // 先回收已存在的捕获线程，避免线程对象赋值触发终止
    if (g_CaptureThread.joinable())
        g_CaptureThread.join();

    g_CaptureThread = std::thread([req]() {
        if (req.delay > 0.05f)
        {
            SetStatus("Countdown %.0fs...", req.delay);
            const int totalMs = (int)(req.delay * 1000.0f);
            // 按 50ms 分段休眠并检查退出标志，支持倒计时期间快速中止
            for (int elapsed = 0; elapsed < totalMs; elapsed += 50)
            {
                if (g_ShuttingDown.load())
                {
                    g_Busy = false;
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(std::min(50, totalMs - elapsed)));
            }
        }
        if (g_ShuttingDown.load())
        {
            g_Busy = false;
            return;
        }
        RunCaptureOnce(req);
    });
}

// 在后台线程中抓取客户区图像并执行裁剪、文件编码与剪贴板写入
static void RunCaptureOnce(CaptureRequest req)
{
    // 隐藏叠加层后等待 110ms 确保渲染帧刷新完成再抓屏
    g_HideOverlay = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(110));

    const RuiHostApi *api = rui::Host();
    HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;

    auto fail = [&](const char *msg) {
        SetStatus("Failed: %s", msg);
        g_HideOverlay = false;
        g_Busy = false;
    };

    if (!hwnd)
    {
        fail("window handle unavailable");
        return;
    }

    Image32 img;

    if (req.kind == (int)Kind::Full)
    {
        if (!CaptureClient(hwnd, img)) { fail("window capture"); return; }
    }
    else
    {
        if (!CaptureClient(hwnd, img)) { fail("window capture"); return; }
        if (!req.hasRect) { fail("no valid selection"); return; }
        if (!Crop(img, req.rect[0], req.rect[1], req.rect[2], req.rect[3])) { fail("selection out of bounds"); return; }
    }

    const std::string dir = OutputDir();
    std::error_code ec;
    if (g_Set.saveFile)
        // 使用 Utf8Path 构造路径并创建输出目录，避免窄字符编码问题
        std::filesystem::create_directories(rui::Utf8Path(dir), ec);

    const std::string label = (req.kind == (int)Kind::Window)
        ? PanelDisplayName(g_Set.panelName)
        : (req.kind == (int)Kind::Full) ? "Fullscreen" : "Region";

    char name[256];
    std::snprintf(name, sizeof(name), "RobotUI_%s_%s.%s",
                  SanitizeFileName(label).c_str(), NowStamp().c_str(),
                  g_Set.format == 1 ? "jpg" : "png");

    const std::string full = dir + "/" + name;

    bool saved = true;
    if (g_Set.saveFile)
        saved = EncodeToFile(img, rui::Utf8ToWide(full), g_Set.format);

    bool clipped = true;
    if (g_Set.toClipboard)
        clipped = CopyToClipboard(img);

    g_HideOverlay = false;
    g_Busy = false;

    if (saved && g_Set.saveFile)
    {
        {
            // 加锁更新共享路径与 Toast 状态，防止与 UI 绘制线程发生竞态
            std::lock_guard<std::mutex> lock(g_StatusMutex);
            g_LastSaved  = full;
            g_ToastText  = "Captured · " + std::string(name);
            g_ToastUntil = GetTickCount64() + 2500;
        }
        SetStatus("%dx%d  %s", img.w, img.h, name);
        RUI_LOG_INFO("Capture done: %dx%d -> %s", img.w, img.h, full.c_str());
    }
    else if (!g_Set.saveFile && clipped)
    {
        SetStatus("%dx%d copied to clipboard", img.w, img.h);
    }
    else
    {
        fail(saved ? "clipboard" : "file write");
    }
}

// ----------------------------------------------------------------------------
// 屏幕录制启停控制
// ----------------------------------------------------------------------------
// 初始化 Media Foundation 并按目标区域启动后台录屏
static void StartRecording()
{
    if (g_Recording)
        return;

    const RuiHostApi *api = rui::Host();
    HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;
    if (!hwnd)
    {
        SetStatus("Recording failed: window handle unavailable");
        return;
    }

    int rect[4] = {};
    const bool hasRect = CurrentTargetPx(rect);

    int rx = 0, ry = 0, rw = 0, rh = 0;
    // 非全屏录制需通过 ClientToScreen 将客户区坐标转为屏幕坐标
    if (g_Set.kind != (int)Kind::Full && hasRect)
    {
        POINT origin{ 0, 0 };
        ClientToScreen(hwnd, &origin);
        rx = origin.x + rect[0];
        ry = origin.y + rect[1];
        rw = rect[2];
        rh = rect[3];
    }

    const std::string dir = OutputDir();
    std::error_code ec;
    std::filesystem::create_directories(rui::Utf8Path(dir), ec);

    char name[256];
    std::snprintf(name, sizeof(name), "RobotUI_Record_%s.mp4", NowStamp().c_str());
    g_RecordFile = dir + "/" + name;

    // 开录前隐藏叠加层并等待 80ms，防止选区边框被录进视频首帧
    g_HideOverlay = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    // 必须先调用 MFStartup 初始化运行时，启动失败时需配对清理
    MFStartup(MF_VERSION);

    if (RecordStart(hwnd, rui::Utf8ToWide(g_RecordFile).c_str(),
                    g_Set.recFps, g_Set.recBitrate, rx, ry, rw, rh))
    {
        g_Recording = true;
        SetStatus("Recording...");
        RUI_LOG_INFO("Recording started: %s (%d fps, %d kbps)", g_RecordFile.c_str(),
                     g_Set.recFps, g_Set.recBitrate);
    }
    else
    {
        g_HideOverlay = false;
        MFShutdown();
        SetStatus("Failed to start recording");
    }
}

// 停止录制会话、释放 Media Foundation 并输出帧数与丢帧统计
static void StopRecording()
{
    if (!g_Recording)
        return;

    // 先调用 RecordStop 停止录制再调用 MFShutdown 释放运行时
    RecordStop();
    MFShutdown();
    g_Recording = false;
    g_HideOverlay = false;

    int frames = 0, dropped = 0;
    double secs = 0.0;
    RecordStats(frames, dropped, secs);

    SetStatus("Recording done: %.1fs / %d frames / %d dropped", secs, frames, dropped);
    RUI_LOG_INFO("Recording stopped: %.1fs, %d frames, %d dropped", secs, frames, dropped);
}

// ----------------------------------------------------------------------------
// 叠加层几何工具与选区绘制
// ----------------------------------------------------------------------------
// 按指定相位偏移在 ImDrawList 上绘制动画虚线矩形边框
static void AddDashedRect(ImDrawList *dl, ImVec2 a, ImVec2 b, ImU32 col, float thick, float phase)
{
    const float dash = 6.0f, gap = 4.0f, step = dash + gap;

    auto line = [&](ImVec2 p0, ImVec2 p1) {
        const float len = std::hypot(p1.x - p0.x, p1.y - p0.y);
        if (len <= 0.01f) return;
        const ImVec2 dir((p1.x - p0.x) / len, (p1.y - p0.y) / len);

        for (float d = -phase; d < len; d += step)
        {
            const float s0 = std::max(0.0f, d);
            const float s1 = std::min(len, d + dash);
            if (s1 <= s0) continue;
            dl->AddLine(ImVec2(p0.x + dir.x * s0, p0.y + dir.y * s0),
                        ImVec2(p0.x + dir.x * s1, p0.y + dir.y * s1), col, thick);
        }
    };

    line(a, ImVec2(b.x, a.y));
    line(ImVec2(b.x, a.y), b);
    line(b, ImVec2(a.x, b.y));
    line(ImVec2(a.x, b.y), a);
}

// 将点坐标裁剪到主视口边界内缩 1 像素的安全范围内
static ImVec2 ClampToViewport(ImVec2 p)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    if (!vp || vp->Size.x <= 2.0f || vp->Size.y <= 2.0f)
        return p;
    p.x = std::clamp(p.x, vp->Pos.x + 1.0f, vp->Pos.x + vp->Size.x - 1.0f);
    p.y = std::clamp(p.y, vp->Pos.y + 1.0f, vp->Pos.y + vp->Size.y - 1.0f);
    return p;
}

// 按帧缓冲缩放因子将客户区物理像素矩形转换为 ImGui 逻辑坐标
static void PxToLogical(const int r[4], ImVec2 &a, ImVec2 &b)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    const float s = FramebufferScale();
    a = ImVec2(vp->Pos.x + r[0] / s, vp->Pos.y + r[1] / s);
    b = ImVec2(a.x + r[2] / s, a.y + r[3] / s);
}

// 在前景层绘制截图 Toast 提示、框选交互遮罩与当前目标选区框
static void DrawSelectionOverlay(void *)
{
    // 截图抓帧或录制进行中跳过绘制，避免叠加层污染输出画面
    if (g_HideOverlay || g_Recording)
        return;

    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetForegroundDrawList(vp);
    ImGuiIO &io = ImGui::GetIO();
    const float now = (float)ImGui::GetTime();

    std::string toastText;
    ULONGLONG toastUntil = 0;
    {
        // 锁内仅拷贝 Toast 文本和过期时间，缩小互斥锁持有区间
        std::lock_guard<std::mutex> lock(g_StatusMutex);
        toastText  = g_ToastText;
        toastUntil = g_ToastUntil;
    }
    if (GetTickCount64() < toastUntil && !toastText.empty())
    {
        const ImVec2 sz = ImGui::CalcTextSize(toastText.c_str());
        const ImVec2 p0(vp->Pos.x + 24, vp->Pos.y + 90);
        const ImVec2 p1(p0.x + sz.x + 28, p0.y + sz.y + 18);
        dl->AddRectFilled(p0, p1, IM_COL32(46, 160, 92, 235), 8.0f);
        dl->AddText(ImVec2(p0.x + 14, p0.y + 9), IM_COL32(255, 255, 255, 255), toastText.c_str());
    }

    if (g_Picking)
    {
        dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                          ui::Color::Overlay(0.25f));

        // 等待触发选区前的鼠标按键完全释放后再武装，防止误触拖拽
        if (!g_PickArmed)
        {
            if (!ImGui::IsMouseDown(0) && !ImGui::IsMouseClicked(0))
                g_PickArmed = true;
            return;
        }

        const char *hover = (g_Set.kind == (int)Kind::Window) ? PanelUnderCursor() : nullptr;
        int hr[4] = {};
        if (hover && PanelRectPx(hover, hr))
        {
            ImVec2 a, b;
            PxToLogical(hr, a, b);
            AddDashedRect(dl, a, b, ui::Color::Warning(), 2.5f, now * 30.0f);
            dl->AddRectFilled(a, b, ui::Color::Overlay(0.08f));

            char buf[192];
            const std::string display = PanelDisplayName(hover);
            std::snprintf(buf, sizeof(buf), "%s   %d x %d   Click to select", display.c_str(), hr[2], hr[3]);
            dl->AddText(ImVec2(a.x + 6, std::max(vp->Pos.y, a.y - 18.0f)),
                        ui::Color::Warning(), buf);
        }

        if (ImGui::IsMouseClicked(0))
        {
            g_DragA = ClampToViewport(io.MousePos);
            g_DragB = g_DragA;
            g_DragMoved = false;
        }

        if (ImGui::IsMouseDown(0) && g_DragA.x >= 0.0f)
        {
            g_DragB = ClampToViewport(io.MousePos);
            // 位移超过 6 像素阈值才判定为拖拽，区分单击选窗与框选操作
            if (std::abs(g_DragB.x - g_DragA.x) > 6.0f || std::abs(g_DragB.y - g_DragA.y) > 6.0f)
                g_DragMoved = true;
        }

        if (g_DragA.x >= 0.0f && g_DragMoved)
        {
            ImVec2 a(std::min(g_DragA.x, g_DragB.x), std::min(g_DragA.y, g_DragB.y));
            ImVec2 b(std::max(g_DragA.x, g_DragB.x), std::max(g_DragA.y, g_DragB.y));

            dl->AddRectFilled(a, b, ui::Color::Overlay(0.10f));
            AddDashedRect(dl, a, b, ui::Color::Accent(), 1.5f, now * 30.0f);

            char buf[64];
            std::snprintf(buf, sizeof(buf), "%d x %d", (int)(b.x - a.x), (int)(b.y - a.y));
            dl->AddText(ImVec2(a.x + 6, a.y + 6), ui::Color::Text(), buf);
        }

        if (!ImGui::IsMouseDown(0) && g_DragA.x >= 0.0f)
        {
            const float s = FramebufferScale();

            if (g_Set.kind == (int)Kind::Rect && g_DragMoved)
            {
                ImVec2 a(std::min(g_DragA.x, g_DragB.x), std::min(g_DragA.y, g_DragB.y));
                ImVec2 b(std::max(g_DragA.x, g_DragB.x), std::max(g_DragA.y, g_DragB.y));

                if ((b.x - a.x) > 8.0f && (b.y - a.y) > 8.0f)
                {
                    // 将视口相对逻辑坐标乘以缩放因子转为物理像素并记录基准尺寸
                    g_Set.rect[0] = (int)((a.x - vp->Pos.x) * s);
                    g_Set.rect[1] = (int)((a.y - vp->Pos.y) * s);
                    g_Set.rect[2] = (int)((b.x - a.x) * s);
                    g_Set.rect[3] = (int)((b.y - a.y) * s);
                    g_Set.hasRect = true;
                    g_Set.kind    = (int)Kind::Rect;
                    g_Set.panelName.clear();

                    {
                        const RuiHostApi *a2 = rui::Host();
                        HWND hw2 = (a2 && a2->native_window) ? (HWND)a2->native_window() : nullptr;
                        RECT rc2{};
                        if (hw2 && GetClientRect(hw2, &rc2))
                        {
                            g_Set.baseW = rc2.right;
                            g_Set.baseH = rc2.bottom;
                        }
                    }
                    SaveSettings();
                    SetStatus("Selected region %d x %d", g_Set.rect[2], g_Set.rect[3]);
                    g_Picking = false;
                }
            }
            else if (g_Set.kind == (int)Kind::Window && !g_DragMoved && hover && PanelRectPx(hover, hr))
            {
                std::memcpy(g_Set.rect, hr, sizeof(hr));
                g_Set.hasRect  = true;
                g_Set.panelName = hover;
                SaveSettings();
                SetStatus("Selected window \"%s\"", PanelDisplayName(hover).c_str());
                g_Picking = false;
            }

            if (!g_Picking)
                g_DragA = g_DragB = ImVec2(-1, -1);
            g_DragMoved = false;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            g_Picking = false;
            g_DragA = g_DragB = ImVec2(-1, -1);
            SetStatus("Selection canceled");
        }
        return;
    }

    if (!g_Set.showBox)
        return;

    int r[4] = {};
    if (!CurrentTargetPx(r))
    {
        if (!g_Set.hasRect || g_Set.rect[2] <= 0 || g_Set.rect[3] <= 0)
            return;
        std::memcpy(r, g_Set.rect, sizeof(r));
    }

    ImVec2 a, b;
    PxToLogical(r, a, b);
    AddDashedRect(dl, a, b, ui::Color::Accent(), 2.0f, now * 30.0f);

    char buf[192];
    if (g_Set.kind == (int)Kind::Full)
        std::snprintf(buf, sizeof(buf), "Fullscreen  %d x %d", r[2], r[3]);
    else if (g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        std::snprintf(buf, sizeof(buf), "%s   %d x %d",
                      PanelDisplayName(g_Set.panelName).c_str(), r[2], r[3]);
    else
        std::snprintf(buf, sizeof(buf), "Region  %d x %d", r[2], r[3]);

    dl->AddText(ImVec2(a.x + 6, std::max(vp->Pos.y, a.y - 18.0f)), ui::Color::TextMuted(), buf);
}

// ----------------------------------------------------------------------------
// 宿主面板列表同步
// ----------------------------------------------------------------------------
// 从宿主接口枚举面板名称并刷新过滤后的可选面板列表
static void RefreshPanels()
{
    g_Panels.clear();

    const RuiHostApi *api = rui::Host();
    if (api && api->panel_list)
    {
        const char *names[64] = {};
        const int n = api->panel_list(names, 64);
        for (int i = 0; i < n; ++i)
        {
            if (!names[i] || !names[i][0])
                continue;

            // 跳过 ImGui 内置的 Debug 面板，避免暴露给用户选择
            if (std::strncmp(names[i], "Debug##", 7) == 0)
                continue;
            g_Panels.push_back(names[i]);
        }
    }

    std::sort(g_Panels.begin(), g_Panels.end());

    static size_t lastCount = (size_t)-1;
    if (g_Panels.size() != lastCount)
    {
        lastCount = g_Panels.size();
        std::string all;
        for (auto &s : g_Panels) { all += s; all += " | "; }
        RUI_LOG_INFO("Panel list (%d): %s", (int)g_Panels.size(), all.c_str());
    }

    g_PanelPtrs.clear();
    for (auto &s : g_Panels)
        g_PanelPtrs.push_back(s.c_str());
}

// ----------------------------------------------------------------------------
// 异步目录选择对话框
// ----------------------------------------------------------------------------
static std::atomic<bool> g_PickRunning{ false };
static std::atomic<bool> g_PickDone{ false };
static std::mutex        g_PickMutex;
static std::string       g_PickPath;

// 启动后台线程弹出系统目录选择对话框，并将选定路径通过异步状态回传主线程
static void StartPickFolder()
{
    // 通过原子交换避免重入弹窗，并在拉起新线程前 join 回收上一次线程对象
    if (g_PickRunning.exchange(true))
        return;
    g_PickDone = false;

    if (g_PickThread.joinable())
        g_PickThread.join();

    g_PickThread = std::thread([]() {
        RUI_LOG_INFO("[Capture] Opening folder dialog...");
        // IFileOpenDialog 应在独立 STA 线程初始化 COM，仅当自身初始化成功时配对反初始化
        const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const bool ownCom = SUCCEEDED(hrInit);

        std::string result;
        IFileOpenDialog *dlg = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&dlg))))
        {
            DWORD opts = 0;
            dlg->GetOptions(&opts);
            dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);

            RUI_LOG_INFO("[Capture] Dialog created, waiting for selection...");
            if (SUCCEEDED(dlg->Show(nullptr)))
            {
                IShellItem *item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item)))
                {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path)
                    {
                        // 将系统宽字符路径转为 UTF-8 存储，随后立即通过 CoTaskMemFree 释放路径缓冲
                        result = rui::WideToUtf8(path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            dlg->Release();
        }
        else
        {
            RUI_LOG_WARN("[Capture] Failed to create folder dialog");
        }

        if (ownCom)
            CoUninitialize();

        {
            std::lock_guard<std::mutex> lock(g_PickMutex);
            g_PickPath = result;
        }
        // 在互斥锁写完 g_PickPath 后再置位 g_PickDone，确保主线程读取时结果可见
        g_PickDone = true;
        g_PickRunning = false;
        RUI_LOG_INFO("[Capture] Folder dialog finished: %s", result.empty() ? "(canceled)" : result.c_str());
    });
}

// ----------------------------------------------------------------------------
// 设置弹窗与主窗口 UI
// ----------------------------------------------------------------------------
// 绘制捕获设置子面板，管理格式、延迟、录制参数、保存目录及即时持久化
static void DrawSettingsPopup()
{
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::Combo("##fmt", &g_Set.format, "PNG\0JPEG\0")) SaveSettings();

    ImGui::SameLine();
    if (ImGui::Checkbox("Clipboard", &g_Set.toClipboard)) SaveSettings();
    ImGui::SameLine();
    if (ImGui::Checkbox("Save File", &g_Set.saveFile)) SaveSettings();

    static const float kDelays[] = { 0.0f, 3.0f, 5.0f, 10.0f };
    int dIdx = 0;
    for (int i = 0; i < 4; ++i)
        if (std::abs(g_Set.delaySeconds - kDelays[i]) < 0.01f) dIdx = i;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::Combo("##delay", &dIdx, "Immediate\0" "3 s\0" "5 s\0" "10 s\0"))
    {
        g_Set.delaySeconds = kDelays[dIdx];
        SaveSettings();
    }

    ImGui::Separator();

    ImGui::SetNextItemWidth(100.0f);
    {
        int idx = (g_Set.recFps == 60) ? 1 : 0;
        if (ImGui::Combo("##fps", &idx, "30fps\0" "60fps\0"))
        {
            g_Set.recFps = idx ? 60 : 30;
            SaveSettings();
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100.0f);
    {
        static const int kBr[] = { 4000, 8000, 16000, 24000 };
        int idx = 1;
        for (int i = 0; i < 4; ++i) if (g_Set.recBitrate == kBr[i]) idx = i;
        if (ImGui::Combo("##br", &idx, "4M\0" "8M\0" "16M\0" "24M\0"))
        {
            g_Set.recBitrate = kBr[idx];
            SaveSettings();
        }
    }

    ImGui::Separator();
    {
        std::string dir = g_Set.dir.empty() ? OutputDir() : g_Set.dir;
        ImGui::TextWrapped("%s", dir.c_str());
        if (ImGui::Button("Choose Folder...", ImVec2(130.0f, 0.0f)))
            StartPickFolder();
        if (g_PickRunning)
        {
            ImGui::SameLine();
            ImGui::TextColored(ui::Color::TextMutedV4(), "Dialog open...");
        }
        // 消费后台选目录完成标志，加锁读取 g_PickPath 并持久化到配置
        if (g_PickDone.exchange(false))
        {
            std::string picked;
            {
                std::lock_guard<std::mutex> lock(g_PickMutex);
                picked = g_PickPath;
            }
            if (!picked.empty())
            {
                g_Set.dir = picked;
                SaveSettings();
                SetStatus("Save folder: %s", picked.c_str());
            }
        }
        ImGui::SameLine();
        if (!g_Set.dir.empty() && ImGui::Button("Reset Default", ImVec2(106.0f, 0.0f)))
        {
            g_Set.dir.clear();
            SaveSettings();
            SetStatus("Save folder: workspace/screenshots");
        }
    }

    if (ImGui::Checkbox("Show Dashed Frame", &g_Set.showBox))
        SaveSettings();

    // 加锁拷贝 g_LastSaved 后立即释放锁，避免执行外部打开目录操作时持锁
    std::string lastSavedCopy;
    {
        std::lock_guard<std::mutex> lock(g_StatusMutex);
        lastSavedCopy = g_LastSaved;
    }
    if (!lastSavedCopy.empty())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Open Folder"))
        {
            std::string dir = lastSavedCopy;
            for (auto &c : dir) if (c == '/') c = '\\';
            const auto slash = dir.find_last_of('\\');
            if (slash != std::string::npos)
                dir = dir.substr(0, slash);
            // 先将斜杠统一替换为反斜杠并转为 UTF-16，再交由 ShellExecuteW 打开所在目录
            ShellExecuteW(nullptr, L"open", rui::Utf8ToWide(dir).c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
}

// 绘制 Capture 主控制面板，提供模式与目标选择、拾取提示、操作按钮及状态展示
static void DrawCaptureWindow(void *, int *)
{
    // 处于窗口拾取态时按 500ms 间隔节流调用 RefreshPanels 刷新面板列表
    if (g_Picking && GetTickCount64() >= g_PanelListNextTick)
    {
        RefreshPanels();
        g_PanelListNextTick = GetTickCount64() + 500;
    }

    const ImVec2 modeSize(66.0f, 30.0f);
    for (int m = 0; m < 2; ++m)
    {
        const bool on = (g_Set.mode == m);
        if (on)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ui::Color::AccentV4());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::Color::AccentV4());
        }
        if (ImGui::Button(m == 0 ? "Photo" : "Record", modeSize))
        {
            g_Set.mode = m;
            SaveSettings();
        }
        if (on)
            ImGui::PopStyleColor(2);
        ImGui::SameLine();
    }

    static const char *kKindNames[] = { "Region", "Window", "Fullscreen" };
    int kindIdx = (g_Set.kind >= 0 && g_Set.kind <= 2) ? g_Set.kind : 0;
    ImGui::SetNextItemWidth(104.0f);
    if (ImGui::BeginCombo("##kind", kKindNames[kindIdx]))
    {
        for (int k = 0; k < 3; ++k)
        {
            if (ImGui::Selectable(kKindNames[k], k == kindIdx))
            {
                g_Set.kind = k;
                SaveSettings();

                if (k == (int)Kind::Full)
                {
                    g_Set.panelName.clear();
                    g_Picking = false;
                    RUI_LOG_INFO("[Capture] Target: Fullscreen");
                }
                else
                {
                    g_Picking = true;
                    g_PickArmed = false;
                    g_DragA = g_DragB = ImVec2(-1, -1);
                    g_DragMoved = false;
                    RUI_LOG_INFO("[Capture] Target: %s, entering picker", kKindNames[k]);
                }
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    static bool showSettings = false;
    if (ImGui::Button(showSettings ? "Hide" : "Settings", ImVec2(70.0f, 30.0f)))
        showSettings = !showSettings;

    if (showSettings)
    {
        ImGui::BeginChild("##settings", ImVec2(0, 240.0f), true);
        DrawSettingsPopup();
        ImGui::EndChild();
    }

    {
        int r[4] = {};
        const bool ok = CurrentTargetPx(r);

        if (g_Picking)
        {
            if (g_Set.kind == (int)Kind::Rect)
                ImGui::TextColored(ui::Color::WarningV4(), "Drag to select region");
            else if (g_Set.kind == (int)Kind::Window)
                ImGui::TextColored(ui::Color::WarningV4(), "Click a window to capture");
            if (!g_HoverBuf.empty())
                ImGui::TextColored(ui::Color::TextMutedV4(), "Hover: %s", g_HoverBuf.c_str());
        }
        else if (!ok && g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        {
            ImGui::TextColored(ui::Color::WarningV4(), "\"%s\" is not visible",
                               PanelDisplayName(g_Set.panelName).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Reselect"))
            {
                g_Picking = true;
                g_PickArmed = false;
                g_DragA = g_DragB = ImVec2(-1, -1);
                g_DragMoved = false;
            }
        }
        else if (!ok)
            ImGui::TextColored(ui::Color::WarningV4(), "No target selected");
        else if (g_Set.kind == (int)Kind::Full)
            ImGui::TextColored(ui::Color::TextMutedV4(), "Fullscreen  %d x %d", r[2], r[3]);
        else if (g_Set.kind == (int)Kind::Window)
            ImGui::TextColored(ui::Color::TextMutedV4(), "%s  %d x %d",
                               PanelDisplayName(g_Set.panelName).c_str(), r[2], r[3]);
        else
            ImGui::TextColored(ui::Color::TextMutedV4(), "Region  %d x %d", r[2], r[3]);
    }

    ImGui::Spacing();
    const ImVec2 goSize(180.0f, 34.0f);

    if (g_Set.mode == (int)Mode::Record)
    {
        if (g_Recording)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ui::Color::DangerV4());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::Color::DangerV4());
            if (ImGui::Button("Stop Recording  F9", goSize))
                StopRecording();
            ImGui::PopStyleColor(2);
        }
        else if (ImGui::Button("Start Recording  F9", goSize))
        {
            StartRecording();
        }
    }
    else
    {
        const bool busyNow = g_Busy.load();
        if (busyNow)
            ImGui::BeginDisabled();
        if (ImGui::Button("Capture Now  F12", goSize))
            RequestCapture();
        if (busyNow)
            ImGui::EndDisabled();
    }

    ImGui::Separator();
    if (g_Recording)
    {
        int frames = 0, dropped = 0;
        double secs = 0.0;
        RecordStats(frames, dropped, secs);
        ImGui::TextColored(ui::Color::DangerV4(), "REC %.1fs  %d frames", secs, frames);
    }
    {
        std::lock_guard<std::mutex> lock(g_StatusMutex);
        ImGui::TextWrapped("%s", g_Status);
    }
}

// ----------------------------------------------------------------------------
// 定时回调与插件生命周期
// ----------------------------------------------------------------------------
// 宿主周期性 Tick 回调，负责全局热键边沿检测及测试环境变量触发逻辑
static void OnTick(void *, float dt)
{
    if (rui::HasEnv("RUI_HOVER_TEST"))
    {
        static ULONGLONG next = 0;
        const ULONGLONG now = GetTickCount64();
        if (now >= next)
        {
            next = now + 500;
            const RuiHostApi *a = rui::Host();
            const ImVec2 m = ImGui::GetIO().MousePos;
            char buf[128] = {};
            if (a && a->panel_at && a->panel_at((int)m.x, (int)m.y, buf, sizeof(buf)))
                RUI_LOG_INFO("hover@(%.0f,%.0f): %s", m.x, m.y, buf);
            else
                RUI_LOG_INFO("hover@(%.0f,%.0f): (none)", m.x, m.y);
        }
    }

    // 通过 GetAsyncKeyState 记录上一帧状态，仅在 F12 与 F9 按下瞬间触发
    static bool lastF12 = false;
    const bool f12 = (GetAsyncKeyState(VK_F12) & 0x8000) != 0;
    if (f12 && !lastF12)
        RequestCapture();
    lastF12 = f12;

    static bool lastF9 = false;
    const bool f9 = (GetAsyncKeyState(VK_F9) & 0x8000) != 0;
    if (f9 && !lastF9)
    {
        if (g_Recording) StopRecording();
        else             StartRecording();
    }
    lastF9 = f9;

    // 根据启动耗时与环境变量自动触发一次性截图或定时起停录屏，用于自动化测试
    static const ULONGLONG startTick = GetTickCount64();

    static bool once = false;
    if (!once && GetTickCount64() - startTick > 4000)
    {
        once = true;
        if (rui::HasEnv("RUI_CAPTURE_TEST"))
            RequestCapture();
    }

    static bool recStarted = false, recStopped = false;
    if (rui::HasEnv("RUI_RECORD_TEST"))
    {
        const ULONGLONG now = GetTickCount64() - startTick;
        if (!recStarted && now > 4000) { recStarted = true; StartRecording(); }
        else if (recStarted && !recStopped && now > 10000) { recStopped = true; StopRecording(); }
    }
}

// 插件初始化入口，向宿主注册窗口、覆盖层、Tick 回调与文件处理器并加载配置
RUI_PLUGIN_SETUP("Capture", "Robot-UI", "Screenshot and screen recording: Region / Window / Fullscreen", ROBOTUI_PLUGIN_HOST_VERSION)
{
    const RuiHostApi *api = rui::Host();

    if (api && api->window_add)
    {
        api->window_add("Capture", &DrawCaptureWindow, nullptr);
        if (api->window_set_size)
            api->window_set_size("Capture", 320.0f, 268.0f);
    }
    if (api && api->overlay_add)
        api->overlay_add(&DrawSelectionOverlay, nullptr);
    if (api && api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.05f);
    if (api && api->file_handler_add)
    {
        // 注册常见图像与视频扩展名处理器，交由 cappreview::OnHostOpenFile 接管打开事件
        api->file_handler_add(
            "png,jpg,jpeg,bmp,gif,tif,tiff,webp,mp4,mov,mkv,avi,webm,wmv,m4v",
            &cappreview::OnHostOpenFile, nullptr);
    }
    if (api && api->tick_add)
        api->tick_add(&cappreview::OnTick, nullptr, 0.1f);
    g_ShuttingDown.store(false);
    // 在当前线程初始化 STA COM 环境并记录所有权标志，用于插件卸载时配对释放
    g_ComOwned = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));

    LoadSettings();
    RUI_LOG_INFO("Capture ready (mode=%d kind=%d)", g_Set.mode, g_Set.kind);
}

// 插件卸载清理入口，依次停止录制、等待异步线程结束、关闭预览并反初始化 COM
RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    // 先置位关闭标志并停止录制与线程 join，最后释放 cappreview 和 COM 资源
    g_ShuttingDown.store(true);
    if (g_Recording)
        StopRecording();
    else
        RecordStop();
    if (g_CaptureThread.joinable())
        g_CaptureThread.join();
    if (g_PickThread.joinable())
        g_PickThread.join();
    cappreview::ShutdownAll();
    if (g_ComOwned)
    {
        CoUninitialize();
        g_ComOwned = false;
    }
}

RUI_PLUGIN_IMGUI_SUPPORT()

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
