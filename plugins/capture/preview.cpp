// ============================================================================
// File   : plugins/capture/preview.cpp
// Module : Plugin / Capture
// Brief  : 实现截图图片与录屏视频的多窗口预览界面及媒体解码播放控制
// Details:
//   - 在 cappreview 命名空间维护 Preview 列表，调用 WIC DecodeImage 与 Media Foundation IMFSourceReader 解码
//   - 通过 DrawPreview、DrawFittedImage 与 IconButton 绘制缩放画布、播放控制按钮与进度条
//   - 实现 OnHostOpenFile、OnTick 与 ShutdownAll，管理宿主窗口生命周期、纹理销毁及 MFShutdown
// ============================================================================
#include "preview.h"
#include "../sdk/rui_plugin.h"

#include <imgui.h>
#include <windows.h>
#include <wincodec.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <propvarutil.h>

#include <algorithm>
#include <string>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "propsys.lib")

namespace cappreview
{
    namespace
    {
        // ----------------------------------------------------------------------------
        // 内部数据结构与全局状态
        // ----------------------------------------------------------------------------
        // 单个媒体预览窗口的上下文状态，持有纹理句柄、像素缓冲及视频播放信息
        struct Preview
        {
            std::string path;
            std::string title;
            int         handle = -1;
            bool        isVideo = false;
            bool        closeRequested = false;

            void*       tex = nullptr;
            int         texW = 0;
            int         texH = 0;
            bool        frameDirty = false;
            int         width = 0;
            int         height = 0;
            float       zoom = 1.0f;

            std::vector<uint8_t> rgba;

            IMFSourceReader* reader = nullptr;
            DWORD       stream = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM;
            int         stride = 0;
            double      duration = 0.0;
            double      position = 0.0;
            bool        paused = false;
            bool        eof = false;
            bool        loggedFirstFrame = false;
        };

        std::vector<Preview*> s_items;
        bool s_mfUp = false;

        // ----------------------------------------------------------------------------
        // 路径与格式辅助函数
        // ----------------------------------------------------------------------------
        // 从 UTF-8 文件路径中截取末级文件名作为默认窗口标题
        std::string Utf8FileName(const std::string& path)
        {
            const size_t slash = path.find_last_of("\\/");
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        // 将 UTF-8 字符串转换为适用于 Windows API 的 UTF-16 宽字符串
        std::wstring Wide(const std::string& utf8)
        {
            if (utf8.empty())
                return {};
            // cbMultiByte 传 -1 时返回长度含末尾空字符，构造 wstring 需减一
            const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
            std::wstring w(n > 0 ? n - 1 : 0, L'\0');
            if (n > 0)
                MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), n);
            return w;
        }

        // 按小写文件扩展名判断目标路径是否为支持的视频格式
        bool IsVideoExt(const std::string& path)
        {
            const size_t dot = path.find_last_of('.');
            if (dot == std::string::npos)
                return false;
            std::string ext = path.substr(dot + 1);
            for (auto& c : ext)
                c = (char)tolower((unsigned char)c);
            return ext == "mp4" || ext == "mov" || ext == "mkv" || ext == "avi" ||
                   ext == "webm" || ext == "wmv" || ext == "m4v";
        }

        // ----------------------------------------------------------------------------
        // 资源释放与媒体解码
        // ----------------------------------------------------------------------------
        // 通过宿主接口销毁预览关联的 GPU 纹理并清零尺寸记录
        void DestroyTexture(Preview* p)
        {
            if (p->tex && rui::Host() && rui::Host()->texture_destroy)
                rui::Host()->texture_destroy(p->tex);
            p->tex = nullptr;
            p->texW = p->texH = 0;
        }

        // 依次释放预览纹理、COM 源读取器及 Preview 实例本身
        void ReleasePreview(Preview* p)
        {
            DestroyTexture(p);
            if (p->reader)
            {
                p->reader->Release();
                p->reader = nullptr;
            }
            delete p;
        }

        // 通过 WIC 解码首帧图像并统一转换为 32bpp RGBA 像素数据
        bool DecodeImage(const std::wstring& path, std::vector<uint8_t>& out, int& w, int& h)
        {
            IWICImagingFactory* factory = nullptr;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&factory))) || !factory)
                return false;
            bool ok = false;
            IWICBitmapDecoder* decoder = nullptr;
            IWICBitmapFrameDecode* frame = nullptr;
            IWICFormatConverter* conv = nullptr;
            if (SUCCEEDED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                    WICDecodeMetadataCacheOnDemand, &decoder)) && decoder)
            {
                if (SUCCEEDED(decoder->GetFrame(0, &frame)) && frame)
                {
                    UINT uw = 0, uh = 0;
                    if (SUCCEEDED(frame->GetSize(&uw, &uh)) && uw > 0 && uh > 0 &&
                        SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv &&
                        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA,
                            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
                    {
                        w = (int)uw;
                        h = (int)uh;
                        out.resize((size_t)uw * uh * 4);
                        ok = SUCCEEDED(conv->CopyPixels(nullptr, uw * 4, (UINT)out.size(), out.data()));
                    }
                }
            }
            // 按转换器、帧、解码器、工厂的依赖逆序释放 WIC COM 对象
            if (conv) conv->Release();
            if (frame) frame->Release();
            if (decoder) decoder->Release();
            factory->Release();
            return ok;
        }

        // 按需初始化 Media Foundation，打开视频文件并配置 RGB32 解码输出
        bool OpenVideo(Preview* p)
        {
            if (!s_mfUp)
            {
                if (FAILED(MFStartup(MF_VERSION)))
                    return false;
                s_mfUp = true;
            }
            IMFAttributes* attrs = nullptr;
            IMFByteStream* stream = nullptr;
            if (FAILED(MFCreateAttributes(&attrs, 1)))
                return false;
            // 开启视频处理管线以支持源读取器自动完成色彩空间转换
            attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
            if (FAILED(MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST,
                    MF_FILEFLAGS_NONE, Wide(p->path).c_str(), &stream)))
            {
                attrs->Release();
                return false;
            }
            HRESULT hr = MFCreateSourceReaderFromByteStream(stream, attrs, &p->reader);
            attrs->Release();
            stream->Release();
            if (FAILED(hr) || !p->reader)
                return false;

            p->reader->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
            p->reader->SetStreamSelection(p->stream, TRUE);
            IMFMediaType* outType = nullptr;
            if (SUCCEEDED(MFCreateMediaType(&outType)) && outType)
            {
                outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                // 指定输出子类型为 RGB32，便于后续统一重排为 RGBA 上传纹理
                outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
                p->reader->SetCurrentMediaType(p->stream, nullptr, outType);
                outType->Release();
            }
            IMFMediaType* cur = nullptr;
            if (SUCCEEDED(p->reader->GetCurrentMediaType(p->stream, &cur)) && cur)
            {
                UINT32 w = 0, h = 0;
                MFGetAttributeSize(cur, MF_MT_FRAME_SIZE, &w, &h);
                p->width = (int)w;
                p->height = (int)h;
                cur->Release();
            }
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(p->reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE,
                    MF_PD_DURATION, &var)) && var.vt == VT_UI8)
                // Media Foundation 时长单位为 100 纳秒，需除以 1e7 换算为秒
                p->duration = (double)var.uhVal.QuadPart / 1e7;
            PropVariantClear(&var);
            return p->width > 0 && p->height > 0;
        }

        // 从源读取器读取下一帧视频样本，锁定缓冲并转为 RGBA 像素数据
        bool ReadVideoFrame(Preview* p)
        {
            if (!p->reader || p->eof || p->paused)
                return false;
            DWORD flags = 0;
            LONGLONG ts = 0;
            IMFSample* sample = nullptr;
            if (FAILED(p->reader->ReadSample(p->stream, 0, nullptr, &flags, &ts, &sample)))
                return false;
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
            {
                p->eof = true;
                if (sample) sample->Release();
                return false;
            }
            if (!sample)
                return false;

            bool ok = false;
            IMFMediaBuffer* buffer = nullptr;
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) && buffer)
            {
                BYTE* data = nullptr;
                DWORD len = 0;
                LONG srcPitch = 0;
                IMF2DBuffer* buf2d = nullptr;
                bool use2D = false;
                // 优先使用 IMF2DBuffer::Lock2D 获取真实行跨度，失败时回退到 Lock
                if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&buf2d))) && buf2d)
                {
                    BYTE* scan0 = nullptr;
                    if (SUCCEEDED(buf2d->Lock2D(&scan0, &srcPitch)) && scan0)
                    {
                        data = scan0;
                        buffer->GetCurrentLength(&len);
                        use2D = true;
                    }
                    else
                    {
                        buf2d->Release();
                        buf2d = nullptr;
                    }
                }
                if (!use2D && SUCCEEDED(buffer->Lock(&data, nullptr, &len)) && data)
                    srcPitch = 0;

                if (data && p->width > 0 && p->height > 0)
                {
                    const int rowBytes = p->width * 4;
                    p->rgba.resize((size_t)rowBytes * p->height);
                    int stride = (srcPitch != 0) ? (int)srcPitch : rowBytes;
                    // 根据缓冲总字节数与对齐高度反推真实行步幅，兼容未正确上报 pitch 的解码器
                    if (len > 0)
                    {
                        for (int hp = p->height; hp <= p->height + 64; ++hp)
                        {
                            if (len % (DWORD)hp != 0)
                                continue;
                            const int cand = (int)(len / (DWORD)hp);
                            if (cand >= rowBytes && (cand % 4) == 0 && cand != stride)
                            {
                                stride = cand;
                                break;
                            }
                        }
                    }
                    const int absStride = stride < 0 ? -stride : stride;
                    // 负 stride 表示自底向上存储的图像行序，拷贝时需垂直翻转
                    const bool flip = stride < 0;
                    for (int y = 0; y < p->height; ++y)
                    {
                        const int srcY = flip ? (p->height - 1 - y) : y;
                        const size_t off = (size_t)srcY * (size_t)absStride;
                        if (!use2D && off + (size_t)rowBytes > (size_t)len)
                            break;
                        const BYTE* srow = data + off;
                        BYTE* drow = p->rgba.data() + (size_t)y * rowBytes;
                        for (int x = 0; x < p->width; ++x)
                        {
                            // RGB32 实际按 BGRX 排列，逐像素重排为 RGBA 并强制 Alpha 为 255
                            const BYTE b = srow[x * 4 + 0];
                            const BYTE g = srow[x * 4 + 1];
                            const BYTE r = srow[x * 4 + 2];
                            drow[x * 4 + 0] = r;
                            drow[x * 4 + 1] = g;
                            drow[x * 4 + 2] = b;
                            drow[x * 4 + 3] = 255;
                        }
                    }
                    p->frameDirty = true;
                    p->position = (double)ts / 1e7;
                    ok = true;
                    if (!p->loggedFirstFrame)
                    {
                        p->loggedFirstFrame = true;
                        RUI_LOG_INFO("Video: %s first frame %dx%d (stride=%d)", p->title.c_str(),
                            p->width, p->height, stride);
                    }
                }
                if (use2D)
                {
                    buf2d->Unlock2D();
                    buf2d->Release();
                }
                else if (data)
                {
                    buffer->Unlock();
                }
                buffer->Release();
            }
            sample->Release();
            return ok;
        }

        // ----------------------------------------------------------------------------
        // UI 控件与画布渲染
        // ----------------------------------------------------------------------------
        // 播放控制栏矢量图标类型枚举
        enum IconKind { IconPlay, IconPause, IconStop, IconPrev, IconNext };

        // 使用 ImDrawList 矢量图元绘制播放控制按钮图标
        void DrawIcon(ImDrawList* dl, IconKind kind, ImVec2 c, float s, ImU32 col)
        {
            switch (kind)
            {
            case IconPlay:
                dl->AddTriangleFilled(ImVec2(c.x - s * 0.35f, c.y - s * 0.5f),
                    ImVec2(c.x - s * 0.35f, c.y + s * 0.5f),
                    ImVec2(c.x + s * 0.5f, c.y), col);
                break;
            case IconPause:
                dl->AddRectFilled(ImVec2(c.x - s * 0.34f, c.y - s * 0.5f),
                    ImVec2(c.x - s * 0.10f, c.y + s * 0.5f), col);
                dl->AddRectFilled(ImVec2(c.x + s * 0.10f, c.y - s * 0.5f),
                    ImVec2(c.x + s * 0.34f, c.y + s * 0.5f), col);
                break;
            case IconStop:
                dl->AddRectFilled(ImVec2(c.x - s * 0.38f, c.y - s * 0.38f),
                    ImVec2(c.x + s * 0.38f, c.y + s * 0.38f), col);
                break;
            case IconPrev:
                dl->AddTriangleFilled(ImVec2(c.x + s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x + s * 0.30f, c.y + s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y), col);
                dl->AddRectFilled(ImVec2(c.x - s * 0.44f, c.y - s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y + s * 0.45f), col);
                break;
            case IconNext:
                dl->AddTriangleFilled(ImVec2(c.x - s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y + s * 0.45f),
                    ImVec2(c.x + s * 0.30f, c.y), col);
                dl->AddRectFilled(ImVec2(c.x + s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x + s * 0.44f, c.y + s * 0.45f), col);
                break;
            }
        }

        // 创建带悬停高亮效果的自绘矢量图标按钮并检测点击
        bool IconButton(const char* id, IconKind kind, float size)
        {
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
            const bool hovered = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 c(pos.x + size * 0.5f, pos.y + size * 0.5f);
            if (hovered)
                dl->AddRectFilled(pos, ImVec2(pos.x + size, pos.y + size),
                    ImGui::GetColorU32(ImGuiCol_ButtonHovered), 4.0f);
            DrawIcon(dl, kind, c, size * 0.52f,
                ImGui::GetColorU32(hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled));
            return clicked;
        }

        // 将秒数格式化为两位分钟与十分位秒的时间文本
        void FormatTime(char* out, size_t cap, double sec)
        {
            if (sec < 0) sec = 0;
            const int m = (int)(sec / 60.0);
            const double s = sec - m * 60.0;
            std::snprintf(out, cap, "%02d:%04.1f", m, s);
        }

        // 按可用窗口区域等比居中绘制纹理，自动缩放比例不超过原图尺寸
        void DrawFittedImage(void* tex, int w, int h, float zoom)
        {
            const ImVec2 avail = ImGui::GetContentRegionAvail();
            if (w <= 0 || h <= 0 || avail.x <= 0 || avail.y <= 0)
                return;
            float fit = (std::min)((std::min)(avail.x / (float)w, avail.y / (float)h), 1.0f);
            if (fit < 0.02f) fit = 0.02f;
            const ImVec2 size((float)w * fit * zoom, (float)h * fit * zoom);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos(ImVec2(pos.x + (avail.x - size.x) * 0.5f,
                pos.y + (avail.y - size.y) * 0.5f));
            ImGui::Image((ImTextureID)tex, size);
            // 恢复光标至调用前位置，防止居中偏移影响子窗口内后续布局
            ImGui::SetCursorScreenPos(pos);
        }

        // 驱动视频帧更新、纹理上传与 ImGui 预览窗口完整绘制
        void DrawPreview(Preview* p, int* pOpen)
        {
            const RuiHostApi* api = rui::Host();
            if (!*pOpen)
            {
                p->closeRequested = true;
                return;
            }

            if (p->isVideo)
                ReadVideoFrame(p);

            if (!p->rgba.empty() && api && api->texture_create)
            {
                // 视频分辨率变化时先销毁旧纹理再重建，尺寸不变则仅增量更新
                if (p->tex && (p->texW != p->width || p->texH != p->height))
                {
                    api->texture_destroy(p->tex);
                    p->tex = nullptr;
                }
                if (!p->tex)
                {
                    p->tex = api->texture_create(p->width, p->height, p->rgba.data());
                    p->texW = p->width;
                    p->texH = p->height;
                }
                else if (p->frameDirty && api->texture_update)
                {
                    api->texture_update(p->tex, p->width, p->height, p->rgba.data());
                }
                p->frameDirty = false;
            }

            const float barH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 2;
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 availAll = ImGui::GetContentRegionAvail();
            const ImVec2 canvasSize(availAll.x, (std::max)(availAll.y - barH, 40.0f));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(origin, ImVec2(origin.x + canvasSize.x, origin.y + canvasSize.y),
                IM_COL32(0, 0, 0, 255));
            // 禁用滚动条与鼠标滚轮，避免图像缩放或边界溢出触发画布滚动
            ImGui::BeginChild("##canvas", canvasSize, false,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            if (p->tex)
                DrawFittedImage(p->tex, p->width, p->height, p->isVideo ? 1.0f : p->zoom);
            else
            {
                const char* wait = "Waiting for frame...";
                const ImVec2 ts = ImGui::CalcTextSize(wait);
                ImGui::SetCursorPos(ImVec2((canvasSize.x - ts.x) * 0.5f, (canvasSize.y - ts.y) * 0.5f));
                ImGui::TextDisabled("%s", wait);
            }
            {
                char info[128];
                if (p->isVideo)
                    std::snprintf(info, sizeof(info), "%d x %d   %.1fs", p->width, p->height, p->duration);
                else
                    std::snprintf(info, sizeof(info), "%d x %d", p->width, p->height);
                const ImVec2 tp = ImGui::GetWindowPos();
                dl->AddText(ImVec2(tp.x + 8, tp.y + 6), IM_COL32(200, 200, 200, 150), info);
            }
            ImGui::EndChild();

            if (p->isVideo)
            {
                if (IconButton("##prev", IconPrev, barH - 4.0f))
                {
                    const double target = (std::max)(0.0, p->position - 1.0);
                    if (p->reader)
                    {
                        PROPVARIANT v; PropVariantInit(&v);
                        v.vt = VT_I8; v.hVal.QuadPart = (LONGLONG)(target * 1e7);
                        p->reader->SetCurrentPosition(GUID_NULL, v);
                        PropVariantClear(&v);
                        // 跳转后清除 eof 标志并立即解码一帧，确保暂停状态下画面同步刷新
                        p->position = target; p->eof = false; ReadVideoFrame(p);
                    }
                }
                ImGui::SameLine(0, 2);
                if (IconButton("##playpause", p->paused ? IconPlay : IconPause, barH - 4.0f))
                    p->paused = !p->paused;
                ImGui::SameLine(0, 2);
                if (IconButton("##next", IconNext, barH - 4.0f))
                {
                    const double target = (std::min)(p->duration, p->position + 1.0);
                    if (p->reader)
                    {
                        PROPVARIANT v; PropVariantInit(&v);
                        v.vt = VT_I8; v.hVal.QuadPart = (LONGLONG)(target * 1e7);
                        p->reader->SetCurrentPosition(GUID_NULL, v);
                        PropVariantClear(&v);
                        p->position = target; p->eof = false; ReadVideoFrame(p);
                    }
                }
                ImGui::SameLine(0, 10);
                char cur[32], dur[32];
                FormatTime(cur, sizeof(cur), p->position);
                FormatTime(dur, sizeof(dur), p->duration);
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s / %s", cur, dur);
                ImGui::SameLine(0, 10);

                const float sliderW = ImGui::GetContentRegionAvail().x - 4.0f;
                if (sliderW > 40.0f)
                {
                    float pos = (float)p->position;
                    ImGui::SetNextItemWidth(sliderW);
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, 2));
                    if (ImGui::SliderFloat("##pos", &pos, 0.0f,
                            (float)(p->duration > 0 ? p->duration : 0.001), "",
                            ImGuiSliderFlags_NoInput))
                    {
                        if (p->reader)
                        {
                            PROPVARIANT v; PropVariantInit(&v);
                            v.vt = VT_I8; v.hVal.QuadPart = (LONGLONG)((double)pos * 1e7);
                            p->reader->SetCurrentPosition(GUID_NULL, v);
                            PropVariantClear(&v);
                            p->position = pos; p->eof = false; ReadVideoFrame(p);
                        }
                    }
                    ImGui::PopStyleVar();
                }
            }
            else
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("Zoom");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160.0f);
                ImGui::SliderFloat("##zoom", &p->zoom, 0.1f, 4.0f, "%.2fx");
                ImGui::SameLine();
                if (ImGui::SmallButton("1:1"))
                    p->zoom = 1.0f;
                ImGui::SameLine();
                if (ImGui::SmallButton("Fit"))
                    p->zoom = 1.0f;
            }
        }

        void DrawThunk(void* user, int* pOpen)
        {
            DrawPreview(static_cast<Preview*>(user), pOpen);
        }

        // 基于基础文件名生成不与现有预览窗口冲突的唯一标题
        std::string UniqueTitle(const std::string& base)
        {
            std::string title = base;
            int n = 1;
            while (true)
            {
                bool used = false;
                for (const auto* p : s_items)
                    if (p->title == title) { used = true; break; }
                if (!used)
                    return title;
                ++n;
                title = base + " (" + std::to_string(n) + ")";
            }
        }
    }

    // ----------------------------------------------------------------------------
    // 宿主回调与生命周期管理
    // ----------------------------------------------------------------------------
    // 响应宿主打开文件事件，去重唤醒或新建媒体预览窗口
    void OnHostOpenFile(void* user, const char* pathUtf8)
    {
        (void)user;
        const RuiHostApi* api = rui::Host();
        if (!api || !pathUtf8 || !*pathUtf8)
            return;

        // 若同一路径已有预览实例，直接激活对应窗口而不重复创建
        for (auto* p : s_items)
        {
            if (p->path == pathUtf8)
            {
                if (api->window_set_open)
                    api->window_set_open(p->title.c_str(), 1);
                return;
            }
        }

        auto* p = new Preview();
        p->path = pathUtf8;
        p->title = UniqueTitle(Utf8FileName(p->path));
        p->isVideo = IsVideoExt(p->path);

        bool ok = false;
        if (p->isVideo)
        {
            ok = OpenVideo(p);
            if (!ok)
                RUI_LOG_ERROR("Video: failed to open %s", p->title.c_str());
        }
        else
        {
            ok = DecodeImage(Wide(p->path), p->rgba, p->width, p->height);
            p->frameDirty = true;
            if (!ok)
                RUI_LOG_ERROR("Image: failed to decode %s", p->title.c_str());
        }
        if (!ok)
        {
            ReleasePreview(p);
            return;
        }

        if (!api->window_add)
        {
            ReleasePreview(p);
            return;
        }
        // 向宿主注册窗口失败时需立即释放实例，防止内存与解码器泄漏
        p->handle = api->window_add(p->title.c_str(), &DrawThunk, p);
        if (p->handle < 0)
        {
            ReleasePreview(p);
            return;
        }
        s_items.push_back(p);
        if (api->window_set_open)
            api->window_set_open(p->title.c_str(), 1);
        if (!p->isVideo)
            RUI_LOG_INFO("Image: %s (%dx%d)", p->title.c_str(), p->width, p->height);
        else
            RUI_LOG_INFO("Video: %s (%.1fs)", p->title.c_str(), p->duration);
    }

    // 每帧遍历预览列表，移除并释放用户已关闭的预览窗口
    void OnTick(void* user, float dt)
    {
        (void)user;
        (void)dt;
        const RuiHostApi* api = rui::Host();
        for (size_t i = 0; i < s_items.size();)
        {
            Preview* p = s_items[i];
            // 在帧轮询中延迟销毁关闭窗口，避免在 ImGui 绘制回调内释放自身
            if (!p->closeRequested)
            {
                ++i;
                continue;
            }
            if (api && api->window_remove && p->handle >= 0)
                api->window_remove(p->handle);
            ReleasePreview(p);
            s_items.erase(s_items.begin() + (std::ptrdiff_t)i);
        }
    }

    // 销毁所有预览窗口及资源，并在需要时关闭 Media Foundation
    void ShutdownAll()
    {
        const RuiHostApi* api = rui::Host();
        for (auto* p : s_items)
        {
            if (api && api->window_remove && p->handle >= 0)
                api->window_remove(p->handle);
            ReleasePreview(p);
        }
        s_items.clear();
        if (s_mfUp)
        {
            MFShutdown();
            s_mfUp = false;
        }
    }
}
