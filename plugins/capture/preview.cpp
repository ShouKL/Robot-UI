// ==========================================================================
// preview.cpp — 每个文件一个预览窗口（图片 WIC / 视频 MF）
// ==========================================================================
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
        struct Preview
        {
            std::string path;    // UTF-8 全路径
            std::string title;   // 窗口标题 = 文件名
            int         handle = -1;
            bool        isVideo = false;
            bool        closeRequested = false;

            // 纹理
            void*       tex = nullptr;
            int         texW = 0;
            int         texH = 0;
            bool        frameDirty = false;
            int         width = 0;
            int         height = 0;
            float       zoom = 1.0f;

            // 图片
            std::vector<uint8_t> rgba;

            // 视频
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

        std::string Utf8FileName(const std::string& path)
        {
            const size_t slash = path.find_last_of("\\/");
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }

        std::wstring Wide(const std::string& utf8)
        {
            if (utf8.empty())
                return {};
            const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
            std::wstring w(n > 0 ? n - 1 : 0, L'\0');
            if (n > 0)
                MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), n);
            return w;
        }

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

        void DestroyTexture(Preview* p)
        {
            if (p->tex && rui::Host() && rui::Host()->texture_destroy)
                rui::Host()->texture_destroy(p->tex);
            p->tex = nullptr;
            p->texW = p->texH = 0;
        }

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

        // ---------------- 图片：WIC ----------------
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
            if (conv) conv->Release();
            if (frame) frame->Release();
            if (decoder) decoder->Release();
            factory->Release();
            return ok;
        }

        // ---------------- 视频：Media Foundation ----------------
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
                p->duration = (double)var.uhVal.QuadPart / 1e7;
            PropVariantClear(&var);
            return p->width > 0 && p->height > 0;
        }

        // 解一帧到 p->rgba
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
                    // 真实行宽：缓冲可能比媒体类型报的大（带对齐 padding）
                    int stride = (srcPitch != 0) ? (int)srcPitch : rowBytes;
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
                        RUI_LOG_INFO("Video: %s 首帧 %dx%d (stride=%d)", p->title.c_str(),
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

        // ---------------- 绘制 ----------------
        // ---- codicon 风格矢量图标（VS Code 的 media 图标形状）----
        enum IconKind { IconPlay, IconPause, IconStop, IconPrev, IconNext };

        void DrawIcon(ImDrawList* dl, IconKind kind, ImVec2 c, float s, ImU32 col)
        {
            switch (kind)
            {
            case IconPlay:      // 实心三角（codicon: debug-start）
                dl->AddTriangleFilled(ImVec2(c.x - s * 0.35f, c.y - s * 0.5f),
                    ImVec2(c.x - s * 0.35f, c.y + s * 0.5f),
                    ImVec2(c.x + s * 0.5f, c.y), col);
                break;
            case IconPause:     // 两条竖条（codicon: debug-pause）
                dl->AddRectFilled(ImVec2(c.x - s * 0.34f, c.y - s * 0.5f),
                    ImVec2(c.x - s * 0.10f, c.y + s * 0.5f), col);
                dl->AddRectFilled(ImVec2(c.x + s * 0.10f, c.y - s * 0.5f),
                    ImVec2(c.x + s * 0.34f, c.y + s * 0.5f), col);
                break;
            case IconStop:      // 实心方块（codicon: debug-stop）
                dl->AddRectFilled(ImVec2(c.x - s * 0.38f, c.y - s * 0.38f),
                    ImVec2(c.x + s * 0.38f, c.y + s * 0.38f), col);
                break;
            case IconPrev:      // 左向三角 + 竖线（上一帧）
                dl->AddTriangleFilled(ImVec2(c.x + s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x + s * 0.30f, c.y + s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y), col);
                dl->AddRectFilled(ImVec2(c.x - s * 0.44f, c.y - s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y + s * 0.45f), col);
                break;
            case IconNext:      // 右向三角 + 竖线（下一帧）
                dl->AddTriangleFilled(ImVec2(c.x - s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x - s * 0.30f, c.y + s * 0.45f),
                    ImVec2(c.x + s * 0.30f, c.y), col);
                dl->AddRectFilled(ImVec2(c.x + s * 0.30f, c.y - s * 0.45f),
                    ImVec2(c.x + s * 0.44f, c.y + s * 0.45f), col);
                break;
            }
        }

        // 正方形图标按钮（悬停高亮），返回是否点击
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

        // 时间码 mm:ss.t
        void FormatTime(char* out, size_t cap, double sec)
        {
            if (sec < 0) sec = 0;
            const int m = (int)(sec / 60.0);
            const double s = sec - m * 60.0;
            std::snprintf(out, cap, "%02d:%04.1f", m, s);
        }

        // 让图片按可用区域居中显示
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
            ImGui::SetCursorScreenPos(pos);
        }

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

            // 纹理：尺寸变化就重建（descriptor 会变）
            if (!p->rgba.empty() && api && api->texture_create)
            {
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

            // ---- 画面区：黑底居中（播放器观感）----
            const float barH = ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y * 2;
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            const ImVec2 availAll = ImGui::GetContentRegionAvail();
            const ImVec2 canvasSize(availAll.x, (std::max)(availAll.y - barH, 40.0f));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(origin, ImVec2(origin.x + canvasSize.x, origin.y + canvasSize.y),
                IM_COL32(0, 0, 0, 255));
            ImGui::BeginChild("##canvas", canvasSize, false,
                ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            if (p->tex)
                DrawFittedImage(p->tex, p->width, p->height, p->isVideo ? 1.0f : p->zoom);
            else
            {
                const char* wait = "等待画面…";
                const ImVec2 ts = ImGui::CalcTextSize(wait);
                ImGui::SetCursorPos(ImVec2((canvasSize.x - ts.x) * 0.5f, (canvasSize.y - ts.y) * 0.5f));
                ImGui::TextDisabled("%s", wait);
            }
            // 画面左上角信息（分辨率 / 时长）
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

            // ---- 底部控制条 ----
            if (p->isVideo)
            {
                if (IconButton("##prev", IconPrev, barH - 4.0f))
                {
                    // 后退 1 秒
                    const double target = (std::max)(0.0, p->position - 1.0);
                    if (p->reader)
                    {
                        PROPVARIANT v; PropVariantInit(&v);
                        v.vt = VT_I8; v.hVal.QuadPart = (LONGLONG)(target * 1e7);
                        p->reader->SetCurrentPosition(GUID_NULL, v);
                        PropVariantClear(&v);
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

                // 进度条：占满剩余宽度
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
                ImGui::TextDisabled("缩放");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160.0f);
                ImGui::SliderFloat("##zoom", &p->zoom, 0.1f, 4.0f, "%.2fx");
                ImGui::SameLine();
                if (ImGui::SmallButton("1:1"))
                    p->zoom = 1.0f;
                ImGui::SameLine();
                if (ImGui::SmallButton("适应"))
                    p->zoom = 1.0f;   // fit 已经是默认行为，这里复位
            }
        }

        void DrawThunk(void* user, int* pOpen)
        {
            DrawPreview(static_cast<Preview*>(user), pOpen);
        }

        // 生成不重复的窗口标题（同名不同文件时加 (2)、(3)…）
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
    } // namespace

    void OnHostOpenFile(void* user, const char* pathUtf8)
    {
        (void)user;
        const RuiHostApi* api = rui::Host();
        if (!api || !pathUtf8 || !*pathUtf8)
            return;

        // 同一个文件已经开着 → 只置前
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
                RUI_LOG_ERROR("Video: 打不开 %s", p->title.c_str());
        }
        else
        {
            ok = DecodeImage(Wide(p->path), p->rgba, p->width, p->height);
            p->frameDirty = true;
            if (!ok)
                RUI_LOG_ERROR("Image: 解不开 %s", p->title.c_str());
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

    void OnTick(void* user, float dt)
    {
        (void)user;
        (void)dt;
        const RuiHostApi* api = rui::Host();
        for (size_t i = 0; i < s_items.size();)
        {
            Preview* p = s_items[i];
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
} // namespace cappreview
