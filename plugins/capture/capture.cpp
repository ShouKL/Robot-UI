// ============================================================================
// capture.cpp — 截图 / 录屏插件
// ----------------------------------------------------------------------------
// 交互模型（参考 ShareX / Snipaste 的紧凑面板）：
//   · 面板只负责「选什么」，视觉反馈全部画在应用上（覆盖层）
//   · 目标三种：矩形（拖）/ 窗口（悬停高亮，点击选中）/ 全屏（框住整个界面）
//   · 选择会持久化：下次打开面板直接显示上次的框
//   · 细节选项收进 ⚙ 设置弹层
// ============================================================================

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN

#include "../sdk/rui_plugin.h"
#include "../sdk/rui_ui.h"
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

// ---------------------------------------------------------------------------
// 状态
// ---------------------------------------------------------------------------

enum class Mode { Shot = 0, Record = 1 };      // 截图 / 录像
enum class Kind { Rect = 0, Window = 1, Full = 2 };

static const char *kKindNames[] = { "矩形", "窗口", "全屏" };

struct Settings
{
    int         mode = 0;              // 0 截图 / 1 录像
    int         kind = 0;              // 0 矩形 / 1 窗口 / 2 全屏
    std::string panelName;             // kind=窗口 时的宿主窗口名（身份）；显示用 PanelDisplayName
    int         rect[4] = { 0, 0, 0, 0 };  // 拾取时的物理像素（相对客户区）
    int         baseW = 0, baseH = 0;      // 拾取时的客户区尺寸（用于等比跟随窗口缩放）
    bool        hasRect = false;

    std::string dir;
    int         format = 0;
    int         jpegQuality = 92;
    bool        showBox = true;          // 是否画虚线框
    bool        toClipboard = true;
    bool        saveFile = true;
    float       delaySeconds = 0.0f;
    int         recFps = 30;
    int         recBitrate = 8000;
};

static Settings g_Set;

static char        g_Status[256] = "就绪";
static std::mutex  g_StatusMutex;

static std::atomic<bool> g_Busy{ false };
static std::string  g_LastSaved;          // 上次保存的文件
static ULONGLONG    g_ToastUntil = 0;     // 屏幕提示截止时间
static std::string  g_ToastText;
static std::atomic<bool> g_HideOverlay{ false };

static bool        g_Recording = false;
static std::string g_RecordFile;

static std::vector<std::string>  g_Panels;
static std::vector<const char *> g_PanelPtrs;
static ULONGLONG g_PanelListNextTick = 0;   // 面板列表刷新（墙钟，不用帧 dt）

// 覆盖层的临时状态

static bool   g_Picking = false;          // 拾取模式：画一次就退出
static bool   g_DragMoved = false;
static bool   g_PickArmed = false;   // 进入拾取后先等鼠标松开，避免把按钮那一下当成拾取
static ImVec2 g_DragA(-1, -1), g_DragB(-1, -1);

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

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

    RUI_LOG_INFO("[Capture] %s", buf);   // 同步到终端，带插件名
}

static std::string NowStamp()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d%02d%02d_%02d%02d%02d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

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

// ---------------------------------------------------------------------------
// 持久化
// ---------------------------------------------------------------------------

static std::string SettingsPath()
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->data_dir)
        return "capture.yaml";
    return std::string(api->data_dir()) + "/capture.yaml";
}

static void LoadSettings()
{
    FILE *f = nullptr;
    if (fopen_s(&f, SettingsPath().c_str(), "rb") != 0 || !f)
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

static void SaveSettings()
{
    const RuiHostApi *api = rui::Host();
    if (api && api->data_dir)
    {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(api->data_dir()), ec);
    }

    FILE *f = nullptr;
    if (fopen_s(&f, SettingsPath().c_str(), "wb") != 0 || !f)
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

// ---------------------------------------------------------------------------
// 抓帧
// ---------------------------------------------------------------------------

struct Image32
{
    int w = 0, h = 0;
    std::vector<BYTE> px;
};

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

    const BOOL ok = BitBlt(memDc, 0, 0, w, h, screenDc, origin.x, origin.y, SRCCOPY | CAPTUREBLT);

    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    out.w = w;
    out.h = h;
    out.px.resize((size_t)w * h * 4);

    const bool got = (ok != FALSE) &&
                     GetDIBits(memDc, bmp, 0, h, out.px.data(), &bi, DIB_RGB_COLORS) > 0;

    SelectObject(memDc, old);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return got;
}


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

// ---------------------------------------------------------------------------
// 编码 / 剪贴板
// ---------------------------------------------------------------------------

static bool EncodeToFile(const Image32 &img, const std::wstring &path, int format)
{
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

    if (bitmap)  bitmap->Release();
    if (frame)   frame->Release();
    if (stream)  stream->Release();
    if (encoder) encoder->Release();
    return ok;
}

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

    if (!ok)
        GlobalFree(mem);
    return ok;
}

// ---------------------------------------------------------------------------
// 目标几何（全部在 UI 线程计算）
// ---------------------------------------------------------------------------

// 逻辑坐标（主视口内）→ 物理像素
static float FramebufferScale()
{
    const ImGuiIO &io = ImGui::GetIO();
    return (io.DisplayFramebufferScale.x > 0.0f) ? io.DisplayFramebufferScale.x : 1.0f;
}

// ImGui 窗口名带私有 ID 后缀（###assetfile:... / ###schema:...），且文档变脏时
// 会在可见标题前加 "* "。它们只用于窗口身份识别，不能直接当 Capture 的显示名；
// 旧版本保存过 ###cfg:... 之类的名字，窗口仍在但内部 ID 已变化，也需要兼容匹配。
static std::string PanelBaseTitle(std::string name)
{
    const size_t hash = name.find("###");
    if (hash != std::string::npos)
        name.resize(hash);
    while (name.size() >= 2 && name[0] == '*' && name[1] == ' ')
        name.erase(0, 2);
    return name;
}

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

// 取当前目标的面板矩形（物理像素）；kind=窗口 时使用
static bool PanelRectPx(const char *title, int out[4])
{
    const RuiHostApi *api = rui::Host();
    if (!api || !api->panel_rect || !title || !title[0])
        return false;
    if (api->panel_rect(title, out))
        return true;
    // 文档的 "* " 未保存标记变了 / 旧配置里留下的是已改名的 ###cfg:...：
    // 在当前可见面板里按“可见标题 + 同一路径”找到同一个窗口。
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

// 鼠标下最上层的面板（用于窗口模式高亮）
static std::string g_HoverBuf;   // panel_at 返回的名字（需要存活到本帧结束）

static const char *PanelUnderCursor()
{
    const RuiHostApi *api = rui::Host();
    if (!api)
        return nullptr;

    // 宿主知道 z 序与当前标签页：停靠的多个面板共享矩形，只有它能判断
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

// 当前目标的物理矩形（截图/录屏用）
static bool CurrentTargetPx(int out[4])
{
    // 全屏 = 整个客户区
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

    // 窗口目标：每次直接问宿主（一次指针遍历，微秒级；不缓存就不会有滞后）
    if (g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        return PanelRectPx(g_Set.panelName.c_str(), out);

    // 矩形目标才需要 hasRect
    if (!g_Set.hasRect || g_Set.rect[2] <= 0 || g_Set.rect[3] <= 0)
        return false;

    // 矩形目标：按「当前客户区 / 拾取时客户区」等比缩放，窗口变大变小都跟得上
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

struct CaptureRequest
{
    int   kind = 0;
    int   rect[4] = { 0, 0, 0, 0 };
    bool  hasRect = false;
    float delay = 0.0f;
};

static void RunCaptureOnce(CaptureRequest req);


static void RequestCapture()
{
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

    std::thread([req]() {
        if (req.delay > 0.05f)
        {
            SetStatus("倒计时 %.0f 秒…", req.delay);
            std::this_thread::sleep_for(std::chrono::milliseconds((int)(req.delay * 1000)));
        }
        RunCaptureOnce(req);
    }).detach();
}

static void RunCaptureOnce(CaptureRequest req)
{
    g_HideOverlay = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(110));

    const RuiHostApi *api = rui::Host();
    HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;

    auto fail = [&](const char *msg) {
        SetStatus("失败：%s", msg);
        g_HideOverlay = false;
        g_Busy = false;
    };

    if (!hwnd)
    {
        fail("拿不到窗口句柄");
        return;
    }

    Image32 img;
    const int t0 = (int)GetTickCount();

    if (req.kind == (int)Kind::Full)
    {
        if (!CaptureClient(hwnd, img)) { fail("窗口抓取"); return; }
    }
    else
    {
        if (!CaptureClient(hwnd, img)) { fail("窗口抓取"); return; }
        if (!req.hasRect) { fail("没有有效选区"); return; }
        if (!Crop(img, req.rect[0], req.rect[1], req.rect[2], req.rect[3])) { fail("选区超出画面"); return; }
    }

    const int t1 = (int)GetTickCount();

    const std::string dir = OutputDir();
    std::error_code ec;
    if (g_Set.saveFile)
        std::filesystem::create_directories(std::filesystem::u8path(dir), ec);

    const std::string label = (req.kind == (int)Kind::Window)
        ? PanelDisplayName(g_Set.panelName)
        : (req.kind == (int)Kind::Full) ? "全屏" : "区域";

    char name[256];
    std::snprintf(name, sizeof(name), "RobotUI_%s_%s.%s",
                  SanitizeFileName(label).c_str(), NowStamp().c_str(),
                  g_Set.format == 1 ? "jpg" : "png");

    const std::string full = dir + "/" + name;

    bool saved = true;
    if (g_Set.saveFile)
        saved = EncodeToFile(img, std::filesystem::u8path(full).wstring(), g_Set.format);

    const int t2 = (int)GetTickCount();

    bool clipped = true;
    if (g_Set.toClipboard)
        clipped = CopyToClipboard(img);

    g_HideOverlay = false;
    g_Busy = false;

    if (saved && g_Set.saveFile)
    {
        g_LastSaved = full;
        g_ToastText  = "已截图 · " + std::string(name);
        g_ToastUntil = GetTickCount64() + 2500;
        SetStatus("%dx%d  %s", img.w, img.h, name);
        RUI_LOG_INFO("Capture done: %dx%d -> %s", img.w, img.h, full.c_str());
    }
    else if (!g_Set.saveFile && clipped)
    {
        SetStatus("%dx%d 已复制到剪贴板", img.w, img.h);
    }
    else
    {
        fail(saved ? "剪贴板" : "写文件");
    }
}

// ---------------------------------------------------------------------------
// 录屏
// ---------------------------------------------------------------------------

static void StartRecording()
{
    if (g_Recording)
        return;

    const RuiHostApi *api = rui::Host();
    HWND hwnd = (api && api->native_window) ? (HWND)api->native_window() : nullptr;
    if (!hwnd)
    {
        SetStatus("录屏失败：拿不到窗口句柄");
        return;
    }

    int rect[4] = {};
    const bool hasRect = CurrentTargetPx(rect);

    // 目标不是全屏时，转成屏幕坐标
    int rx = 0, ry = 0, rw = 0, rh = 0;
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
    std::filesystem::create_directories(std::filesystem::u8path(dir), ec);

    char name[256];
    std::snprintf(name, sizeof(name), "RobotUI_录制_%s.mp4", NowStamp().c_str());
    g_RecordFile = dir + "/" + name;

    g_HideOverlay = true;
    std::this_thread::sleep_for(std::chrono::milliseconds(80));

    MFStartup(MF_VERSION);

    if (RecordStart(hwnd, std::filesystem::u8path(g_RecordFile).wstring().c_str(),
                    g_Set.recFps, g_Set.recBitrate, rx, ry, rw, rh))
    {
        g_Recording = true;
        SetStatus("录制中…");
        RUI_LOG_INFO("Recording started: %s (%d fps, %d kbps)", g_RecordFile.c_str(),
                     g_Set.recFps, g_Set.recBitrate);
    }
    else
    {
        g_HideOverlay = false;
        MFShutdown();
        SetStatus("录屏启动失败");
    }
}

static void StopRecording()
{
    if (!g_Recording)
        return;

    RecordStop();
    MFShutdown();
    g_Recording = false;
    g_HideOverlay = false;

    int frames = 0, dropped = 0;
    double secs = 0.0;
    RecordStats(frames, dropped, secs);

    SetStatus("录制完成 %.1f 秒 / %d 帧 / 丢 %d", secs, frames, dropped);
    RUI_LOG_INFO("Recording stopped: %.1fs, %d frames, %d dropped", secs, frames, dropped);
}

// ---------------------------------------------------------------------------
// 覆盖层：把当前目标画出来，并处理交互
// ---------------------------------------------------------------------------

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

static ImVec2 ClampToViewport(ImVec2 p)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    p.x = std::clamp(p.x, vp->Pos.x + 1.0f, vp->Pos.x + vp->Size.x - 1.0f);
    p.y = std::clamp(p.y, vp->Pos.y + 1.0f, vp->Pos.y + vp->Size.y - 1.0f);
    return p;
}

// 物理矩形 → 逻辑矩形
static void PxToLogical(const int r[4], ImVec2 &a, ImVec2 &b)
{
    ImGuiViewport *vp = ImGui::GetMainViewport();
    const float s = FramebufferScale();
    a = ImVec2(vp->Pos.x + r[0] / s, vp->Pos.y + r[1] / s);
    b = ImVec2(a.x + r[2] / s, a.y + r[3] / s);
}

static void DrawSelectionOverlay(void *)
{
    if (g_HideOverlay || g_Recording)
        return;

    ImGuiViewport *vp = ImGui::GetMainViewport();
    ImDrawList *dl = ImGui::GetForegroundDrawList(vp);
    ImGuiIO &io = ImGui::GetIO();
    const float now = (float)ImGui::GetTime();

    // 截图成功提示（截图时覆盖层已隐藏，所以不会进画面）
    if (GetTickCount64() < g_ToastUntil)
    {
        const ImVec2 sz = ImGui::CalcTextSize(g_ToastText.c_str());
        const ImVec2 p0(vp->Pos.x + 24, vp->Pos.y + 90);
        const ImVec2 p1(p0.x + sz.x + 28, p0.y + sz.y + 18);
        dl->AddRectFilled(p0, p1, IM_COL32(46, 160, 92, 235), 8.0f);
        dl->AddText(ImVec2(p0.x + 14, p0.y + 9), IM_COL32(255, 255, 255, 255), g_ToastText.c_str());
    }

    // ================= 拾取模式：画一次就退出 =================
    if (g_Picking)
    {
        dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                          ui::Color::Overlay(0.25f));

        // 进入拾取的那一下（点「绘制」按钮）不算拾取：等鼠标松开并稳定一帧
        if (!g_PickArmed)
        {
            if (!ImGui::IsMouseDown(0) && !ImGui::IsMouseClicked(0))
                g_PickArmed = true;
            return;
        }

        // 悬停窗口高亮（准备「点击选中」）
        // 只有「窗口」模式才做悬停高亮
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
            std::snprintf(buf, sizeof(buf), "%s   %d x %d   点击选中", display.c_str(), hr[2], hr[3]);
            dl->AddText(ImVec2(a.x + 6, std::max(vp->Pos.y, a.y - 18.0f)),
                        ui::Color::Warning(), buf);
        }

        // 按下/拖动 = 画矩形
        if (ImGui::IsMouseClicked(0))
        {
            g_DragA = ClampToViewport(io.MousePos);
            g_DragB = g_DragA;
            g_DragMoved = false;
        }

        if (ImGui::IsMouseDown(0) && g_DragA.x >= 0.0f)
        {
            g_DragB = ClampToViewport(io.MousePos);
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

        // 松手：拖了就落矩形，没拖就落窗口
        if (!ImGui::IsMouseDown(0) && g_DragA.x >= 0.0f)
        {
            const float s = FramebufferScale();

            if (g_Set.kind == (int)Kind::Rect && g_DragMoved)
            {
                ImVec2 a(std::min(g_DragA.x, g_DragB.x), std::min(g_DragA.y, g_DragB.y));
                ImVec2 b(std::max(g_DragA.x, g_DragB.x), std::max(g_DragA.y, g_DragB.y));

                if ((b.x - a.x) > 8.0f && (b.y - a.y) > 8.0f)
                {
                    g_Set.rect[0] = (int)((a.x - vp->Pos.x) * s);
                    g_Set.rect[1] = (int)((a.y - vp->Pos.y) * s);
                    g_Set.rect[2] = (int)((b.x - a.x) * s);
                    g_Set.rect[3] = (int)((b.y - a.y) * s);
                    g_Set.hasRect = true;
                    g_Set.kind    = (int)Kind::Rect;
                    g_Set.panelName.clear();

                    // 记住拾取时的客户区尺寸，之后按比例跟随窗口缩放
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
                    SetStatus("已选矩形 %d x %d", g_Set.rect[2], g_Set.rect[3]);
                    g_Picking = false;
                }
            }
            else if (g_Set.kind == (int)Kind::Window && !g_DragMoved && hover && PanelRectPx(hover, hr))
            {
                std::memcpy(g_Set.rect, hr, sizeof(hr));
                g_Set.hasRect  = true;
                g_Set.panelName = hover;
                SaveSettings();
                SetStatus("已选窗口「%s」", PanelDisplayName(hover).c_str());
                g_Picking = false;
            }

            // 该模式下无效的操作：保持拾取状态，继续等
            if (!g_Picking)
                g_DragA = g_DragB = ImVec2(-1, -1);
            g_DragMoved = false;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            g_Picking = false;
            g_DragA = g_DragB = ImVec2(-1, -1);
            SetStatus("已取消绘制");
        }
        return;
    }

    // ================= 非拾取：只画记住的目标 =================
    if (!g_Set.showBox)
        return;

    int r[4] = {};
    if (!CurrentTargetPx(r))
    {
        // 目标暂时解析不到（窗口还没布局/被切走）时，用上次记住的矩形画，重启后也还在
        if (!g_Set.hasRect || g_Set.rect[2] <= 0 || g_Set.rect[3] <= 0)
            return;
        std::memcpy(r, g_Set.rect, sizeof(r));
    }

    ImVec2 a, b;
    PxToLogical(r, a, b);
    AddDashedRect(dl, a, b, ui::Color::Accent(), 2.0f, now * 30.0f);

    char buf[192];
    if (g_Set.kind == (int)Kind::Full)
        std::snprintf(buf, sizeof(buf), "全屏  %d x %d", r[2], r[3]);
    else if (g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        std::snprintf(buf, sizeof(buf), "%s   %d x %d",
                      PanelDisplayName(g_Set.panelName).c_str(), r[2], r[3]);
    else
        std::snprintf(buf, sizeof(buf), "矩形  %d x %d", r[2], r[3]);

    dl->AddText(ImVec2(a.x + 6, std::max(vp->Pos.y, a.y - 18.0f)), ui::Color::TextMuted(), buf);
}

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

            if (std::strncmp(names[i], "Debug##", 7) == 0)   // ImGui 兜底窗口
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

// ---------------------------------------------------------------------------
// UI
// ---------------------------------------------------------------------------

// 系统「选择文件夹」对话框
// UI 线程被宿主初始化过 COM，线程模型不可控；而且 Show(owner) 会反向等 UI 线程。
// 所以放到独立 STA 线程、owner=nullptr，结果通过原子标志回传，UI 线程绝不阻塞。
static std::atomic<bool> g_PickRunning{ false };
static std::atomic<bool> g_PickDone{ false };
static std::mutex        g_PickMutex;
static std::string       g_PickPath;

static void StartPickFolder()
{
    if (g_PickRunning.exchange(true))
        return;
    g_PickDone = false;

    std::thread([]() {
        RUI_LOG_INFO("[Capture] 打开文件夹对话框…");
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

            RUI_LOG_INFO("[Capture] 对话框已创建，等待用户选择…");
            if (SUCCEEDED(dlg->Show(nullptr)))
            {
                IShellItem *item = nullptr;
                if (SUCCEEDED(dlg->GetResult(&item)))
                {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path)
                    {
                        const int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, nullptr, 0, nullptr, nullptr);
                        if (len > 0)
                        {
                            std::string buf((size_t)len - 1, '\0');
                            WideCharToMultiByte(CP_UTF8, 0, path, -1, buf.data(), len, nullptr, nullptr);
                            result = buf;
                        }
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            dlg->Release();
        }
        else
        {
            RUI_LOG_WARN("[Capture] 创建文件夹对话框失败");
        }

        if (ownCom)
            CoUninitialize();

        {
            std::lock_guard<std::mutex> lock(g_PickMutex);
            g_PickPath = result;
        }
        g_PickDone = true;
        g_PickRunning = false;
        RUI_LOG_INFO("[Capture] 文件夹对话框结束：%s", result.empty() ? "(取消)" : result.c_str());
    }).detach();
}
static void DrawSettingsPopup()
{
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::Combo("##fmt", &g_Set.format, "PNG\0JPEG\0")) SaveSettings();

    ImGui::SameLine();
    if (ImGui::Checkbox("剪贴板", &g_Set.toClipboard)) SaveSettings();
    ImGui::SameLine();
    if (ImGui::Checkbox("存文件", &g_Set.saveFile)) SaveSettings();

    static const float kDelays[] = { 0.0f, 3.0f, 5.0f, 10.0f };
    int dIdx = 0;
    for (int i = 0; i < 4; ++i)
        if (std::abs(g_Set.delaySeconds - kDelays[i]) < 0.01f) dIdx = i;
    ImGui::SetNextItemWidth(120.0f);
    if (ImGui::Combo("##delay", &dIdx, "立即\0" "3 秒\0" "5 秒\0" "10 秒\0"))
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
        if (ImGui::Button("选择文件夹…", ImVec2(120.0f, 0.0f)))
            StartPickFolder();
        if (g_PickRunning)
        {
            ImGui::SameLine();
            ImGui::TextColored(ui::Color::TextMutedV4(), "对话框已打开…");
        }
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
                SetStatus("保存位置：%s", picked.c_str());
            }
        }
        ImGui::SameLine();
        if (!g_Set.dir.empty() && ImGui::Button("恢复默认", ImVec2(88.0f, 0.0f)))
        {
            g_Set.dir.clear();
            SaveSettings();
            SetStatus("保存位置：工作区/screenshots");
        }
    }

    if (ImGui::Checkbox("显示虚线框", &g_Set.showBox))
        SaveSettings();

    if (!g_LastSaved.empty())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("打开目录"))
        {
            std::string dir = g_LastSaved;
            for (auto &c : dir) if (c == '/') c = '\\';
            const auto slash = dir.find_last_of('\\');
            if (slash != std::string::npos)
                dir = dir.substr(0, slash);
            ShellExecuteW(nullptr, L"open", std::filesystem::u8path(dir).wstring().c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
        }
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) SaveSettings();
}

static void DrawCaptureWindow(void *, int *pOpenInt)
{
    bool open = pOpenInt ? (*pOpenInt != 0) : true;
    const bool began = ImGui::Begin("Capture", &open);
    if (pOpenInt)
        *pOpenInt = open ? 1 : 0;

    if (!began)
    {
        ImGui::End();
        return;
    }


    if (g_Picking && GetTickCount64() >= g_PanelListNextTick)
    {
        RefreshPanels();
        g_PanelListNextTick = GetTickCount64() + 500;
    }

    // ---- 第一行：模式 + 目标下拉框 + 设置 ----
    const ImVec2 modeSize(52.0f, 30.0f);
    for (int m = 0; m < 2; ++m)
    {
        const bool on = (g_Set.mode == m);
        if (on)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ui::Color::AccentV4());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::Color::AccentV4());
        }
        if (ImGui::Button(m == 0 ? "截图" : "录像", modeSize))
        {
            g_Set.mode = m;
            SaveSettings();
        }
        if (on)
            ImGui::PopStyleColor(2);
        ImGui::SameLine();
    }

    // 目标下拉框：矩形 / 窗口 / 全屏
    static const char *kKindNames[] = { "矩形", "窗口", "全屏" };
    int kindIdx = (g_Set.kind >= 0 && g_Set.kind <= 2) ? g_Set.kind : 0;
    ImGui::SetNextItemWidth(96.0f);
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
                    RUI_LOG_INFO("[Capture] 目标：全屏");
                }
                else
                {
                    // 矩形 / 窗口 都进入拾取，选完即退出
                    g_Picking = true;
                    g_PickArmed = false;
                    g_DragA = g_DragB = ImVec2(-1, -1);
                    g_DragMoved = false;
                    RUI_LOG_INFO("[Capture] 目标：%s，进入拾取", kKindNames[k]);
                }
            }
        }
        ImGui::EndCombo();
    }

    ImGui::SameLine();
    static bool showSettings = false;
    if (ImGui::Button(showSettings ? "收起" : "设置", ImVec2(52.0f, 30.0f)))
        showSettings = !showSettings;

    if (showSettings)
    {
        ImGui::BeginChild("##settings", ImVec2(0, 240.0f), true);
        DrawSettingsPopup();
        ImGui::EndChild();
    }

    // ---- 当前目标 ----
    {
        int r[4] = {};
        const bool ok = CurrentTargetPx(r);

        if (g_Picking)
        {
            if (g_Set.kind == (int)Kind::Rect)
                ImGui::TextColored(ui::Color::WarningV4(), "拖动框选区域");
            else if (g_Set.kind == (int)Kind::Window)
                ImGui::TextColored(ui::Color::WarningV4(), "点击要截取的窗口");
            if (!g_HoverBuf.empty())
                ImGui::TextColored(ui::Color::TextMutedV4(), "悬停：%s", g_HoverBuf.c_str());
        }
        else if (!ok && g_Set.kind == (int)Kind::Window && !g_Set.panelName.empty())
        {
            ImGui::TextColored(ui::Color::WarningV4(), "「%s」当前不可见",
                               PanelDisplayName(g_Set.panelName).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("重新选择"))
            {
                g_Picking = true;
                g_PickArmed = false;
                g_DragA = g_DragB = ImVec2(-1, -1);
                g_DragMoved = false;
            }
        }
        else if (!ok)
            ImGui::TextColored(ui::Color::WarningV4(), "还没有目标");
        else if (g_Set.kind == (int)Kind::Full)
            ImGui::TextColored(ui::Color::TextMutedV4(), "全屏  %d x %d", r[2], r[3]);
        else if (g_Set.kind == (int)Kind::Window)
            ImGui::TextColored(ui::Color::TextMutedV4(), "%s  %d x %d",
                               PanelDisplayName(g_Set.panelName).c_str(), r[2], r[3]);
        else
            ImGui::TextColored(ui::Color::TextMutedV4(), "矩形  %d x %d", r[2], r[3]);
    }

    // ---- 主操作 ----
    ImGui::Spacing();
    const ImVec2 goSize(180.0f, 34.0f);

    if (g_Set.mode == (int)Mode::Record)
    {
        if (g_Recording)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ui::Color::DangerV4());
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ui::Color::DangerV4());
            if (ImGui::Button("停止录制  F9", goSize))
                StopRecording();
            ImGui::PopStyleColor(2);
        }
        else if (ImGui::Button("开始录制  F9", goSize))
        {
            StartRecording();
        }
    }
    else
    {
        const bool busyNow = g_Busy.load();
        if (busyNow)
            ImGui::BeginDisabled();
        if (ImGui::Button("立即截图  F12", goSize))
            RequestCapture();
        if (busyNow)
            ImGui::EndDisabled();
    }

    // ---- 状态 ----
    ImGui::Separator();
    if (g_Recording)
    {
        int frames = 0, dropped = 0;
        double secs = 0.0;
        RecordStats(frames, dropped, secs);
        ImGui::TextColored(ui::Color::DangerV4(), "● %.1fs  %d 帧", secs, frames);
    }
    {
        std::lock_guard<std::mutex> lock(g_StatusMutex);
        ImGui::TextWrapped("%s", g_Status);
    }
    ImGui::End();
}

static void OnTick(void *, float dt)
{
    // 开发诊断：把鼠标下的窗口名打出来
    if (std::getenv("RUI_HOVER_TEST"))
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

    static const ULONGLONG startTick = GetTickCount64();

    static bool once = false;
    if (!once && GetTickCount64() - startTick > 4000)
    {
        once = true;
        if (const char *env = std::getenv("RUI_CAPTURE_TEST"))
            if (env && *env)
                RequestCapture();
    }

    static bool recStarted = false, recStopped = false;
    if (std::getenv("RUI_RECORD_TEST"))
    {
        const ULONGLONG now = GetTickCount64() - startTick;
        if (!recStarted && now > 4000) { recStarted = true; StartRecording(); }
        else if (recStarted && !recStopped && now > 10000) { recStopped = true; StopRecording(); }
    }
}

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

RUI_PLUGIN_SETUP("Capture", "Robot-UI", "截图与录屏：矩形 / 窗口 / 全屏", "1.0.0")
{
    const RuiHostApi *api = rui::Host();

    if (api && api->window_add)
    {
        api->window_add("Capture", &DrawCaptureWindow, nullptr);
        if (api->window_set_size)
            api->window_set_size("Capture", 320.0f, 268.0f);   // 紧凑面板
    }
    if (api && api->overlay_add)
        api->overlay_add(&DrawSelectionOverlay, nullptr);
    if (api && api->tick_add)
        api->tick_add(&OnTick, nullptr, 0.05f);
    // 文件预览（v13）：每个文件一个窗口，标题 = 文件名
    if (api && api->file_handler_add)
    {
        api->file_handler_add(
            "png,jpg,jpeg,bmp,gif,tif,tiff,webp,mp4,mov,mkv,avi,webm,wmv,m4v",
            &cappreview::OnHostOpenFile, nullptr);
    }
    if (api && api->tick_add)
        api->tick_add(&cappreview::OnTick, nullptr, 0.1f);   // 回收已关闭的预览窗口
    // UI 线程用 STA：文件夹对话框（IFileOpenDialog）要求 STA，MTA 下 Show() 会卡死
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    LoadSettings();
    RUI_LOG_INFO("Capture ready (mode=%d kind=%d)", g_Set.mode, g_Set.kind);
}

RUI_PLUGIN_SHUTDOWN_BEGIN()
{
    if (g_Recording)
        StopRecording();
    cappreview::ShutdownAll();
}

RUI_PLUGIN_IMGUI_SUPPORT()

RUI_PLUGIN_DECLARE_FLAGS(RUI_PLUGIN_FLAG_SAFE_UNLOAD)
