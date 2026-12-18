#include "WorkspaceThumbs.h"
#include "Walnut/Application.h"
#include "Walnut/Image.h"
#include "Walnut/Core/Log.h"
#include "..\core\I18n.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_set>
#include <functional>

#include <gst/gst.h>
#include <gst/app/gstappsink.h>

#include "../../../Walnut/vendor/stb_image/stb_image.h"

namespace fs = std::filesystem;

namespace
{
    constexpr int kImageMax = 256;
    constexpr int kVideoW = 320;
    constexpr int kVideoH = 180;

    std::string Lower(std::string s)
    {
        for (auto& c : s) c = (char)std::tolower((unsigned char)c);
        return s;
    }

    std::string Utf8Path(const fs::path& p)
    {
        const auto u8 = p.u8string();
        return std::string(u8.begin(), u8.end());
    }

    bool IsImage(const std::string& ext)
    {
        static const std::unordered_set<std::string> k = {
            ".png", ".jpg", ".jpeg", ".bmp", ".webp", ".gif", ".tga"
        };
        return k.count(ext) != 0;
    }

    bool IsVideo(const std::string& ext)
    {
        static const std::unordered_set<std::string> k = {
            ".mp4", ".mkv", ".mov", ".avi", ".webm", ".m4v", ".wmv"
        };
        return k.count(ext) != 0;
    }

    bool IsText(const std::string& ext)
    {
        static const std::unordered_set<std::string> k = {
            ".logic", ".graph", ".video", ".stream", ".input", ".protocol",
            ".gamepad", ".rbt", ".yaml", ".yml", ".json"
        };
        return k.count(ext) != 0;
    }

    WorkspaceThumb ResizeNearest(const uint8_t* src, int sw, int sh, int maxW, int maxH)
    {
        WorkspaceThumb out;
        if (!src || sw <= 0 || sh <= 0)
            return out;
        const float scale = std::min({ 1.0f, (float)maxW / sw, (float)maxH / sh });
        out.width = std::max(1, (int)(sw * scale));
        out.height = std::max(1, (int)(sh * scale));
        out.rgba.resize((size_t)out.width * out.height * 4);
        for (int y = 0; y < out.height; ++y)
        {
            const int sy = std::min(sh - 1, y * sh / out.height);
            for (int x = 0; x < out.width; ++x)
            {
                const int sx = std::min(sw - 1, x * sw / out.width);
                const uint8_t* s = src + ((size_t)sy * sw + sx) * 4;
                uint8_t* d = out.rgba.data() + ((size_t)y * out.width + x) * 4;
                d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
            }
        }
        return out;
    }

    struct CacheHeader
    {
        char magic[4];
        int width;
        int height;
    };
    constexpr char kMagic[4] = { 'R', 'T', 'H', '1' };
}

WorkspaceThumbs& WorkspaceThumbs::Get()
{
    static WorkspaceThumbs s;
    return s;
}

void WorkspaceThumbs::Clear()
{
    m_Root.clear();
    m_Thumbs.clear();
    m_Images.clear();
}

const WorkspaceThumb* WorkspaceThumbs::Find(const std::string& path) const
{
    const auto it = m_Thumbs.find(path);
    return it == m_Thumbs.end() ? nullptr : &it->second;
}

std::string WorkspaceThumbs::CachePathFor(const std::string& path) const
{
    std::error_code ec;
    const auto size = fs::file_size(fs::u8path(path), ec);
    const auto stamp = fs::last_write_time(fs::u8path(path), ec).time_since_epoch().count();
    const std::string key = path + "|" + std::to_string(size) + "|" + std::to_string(stamp);
    const size_t h = std::hash<std::string>{}(key);
    char name[48];
    std::snprintf(name, sizeof(name), "%016llx.rth", (unsigned long long)h);
    return (fs::u8path(m_Root) / ".cache" / "thumbs" / name).string();
}

bool WorkspaceThumbs::LoadDisk(const std::string& path, WorkspaceThumb& out) const
{
    if (m_Root.empty())
        return false;
    std::ifstream in(fs::u8path(CachePathFor(path)), std::ios::binary);
    if (!in.is_open())
        return false;
    CacheHeader h{};
    in.read((char*)&h, sizeof(h));
    if (!in || std::memcmp(h.magic, kMagic, 4) != 0 || h.width <= 0 || h.height <= 0 ||
        h.width > 4096 || h.height > 4096)
        return false;
    out.width = h.width;
    out.height = h.height;
    out.rgba.resize((size_t)out.width * out.height * 4);
    in.read((char*)out.rgba.data(), (std::streamsize)out.rgba.size());
    return in.good() || in.eof();
}

bool WorkspaceThumbs::SaveDisk(const std::string& path, const WorkspaceThumb& t) const
{
    if (m_Root.empty() || t.width <= 0 || t.height <= 0)
        return false;
    std::error_code ec;
    const fs::path dir = fs::u8path(m_Root) / ".cache" / "thumbs";
    fs::create_directories(dir, ec);
    const fs::path outPath = fs::u8path(CachePathFor(path));
    const fs::path tmpPath = outPath.string() + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary);
        if (!out.is_open())
            return false;
        CacheHeader h{};
        std::memcpy(h.magic, kMagic, 4);
        h.width = t.width;
        h.height = t.height;
        out.write((const char*)&h, sizeof(h));
        out.write((const char*)t.rgba.data(), (std::streamsize)t.rgba.size());
        if (!out.good())
            return false;
    }
    fs::rename(tmpPath, outPath, ec);
    return !ec;
}

bool WorkspaceThumbs::MakeImageThumb(const std::string& path, WorkspaceThumb& out) const
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in.is_open())
        return false;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)),
        std::istreambuf_iterator<char>());
    if (bytes.empty())
        return false;
    int w = 0, h = 0, ch = 0;
    unsigned char* px = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &w, &h, &ch, 4);
    if (!px)
        return false;
    out = ResizeNearest(px, w, h, kImageMax, kImageMax);
    stbi_image_free(px);
    return out.width > 0 && out.height > 0;
}

bool WorkspaceThumbs::MakeVideoThumb(const std::string& path, WorkspaceThumb& out) const
{
    static bool gstReady = false;
    if (!gstReady)
    {
        gst_init(nullptr, nullptr);
        gstReady = true;
    }

    GError* err = nullptr;
    gchar* uri = gst_filename_to_uri(path.c_str(), &err);
    if (!uri)
    {
        if (err) g_error_free(err);
        return false;
    }

    const std::string uriStr(uri);
    g_free(uri);

    GstElement* playbin = gst_element_factory_make("playbin", "thumb-playbin");
    GstElement* vbin = gst_element_factory_make("bin", "thumb-vbin");
    GstElement* conv = gst_element_factory_make("videoconvert", nullptr);
    GstElement* scale = gst_element_factory_make("videoscale", nullptr);
    GstElement* filter = gst_element_factory_make("capsfilter", nullptr);
    GstElement* sink = gst_element_factory_make("appsink", "thumb");
    GstElement* audio = gst_element_factory_make("fakesink", "thumb-audio");
    if (!playbin || !vbin || !conv || !scale || !filter || !sink || !audio)
    {
        if (playbin) gst_object_unref(playbin);
        if (vbin) gst_object_unref(vbin);
        if (conv) gst_object_unref(conv);
        if (scale) gst_object_unref(scale);
        if (filter) gst_object_unref(filter);
        if (sink) gst_object_unref(sink);
        if (audio) gst_object_unref(audio);
        return false;
    }

    GstCaps* caps = gst_caps_from_string(
        ("video/x-raw,format=RGBA,width=" + std::to_string(kVideoW) +
         ",height=" + std::to_string(kVideoH)).c_str());
    g_object_set(filter, "caps", caps, nullptr);
    gst_caps_unref(caps);
    g_object_set(sink, "max-buffers", 1u, "sync", FALSE, "emit-signals", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(vbin), conv, scale, filter, sink, nullptr);
    gst_element_link_many(conv, scale, filter, sink, nullptr);
    GstPad* pad = gst_element_get_static_pad(conv, "sink");
    gst_element_add_pad(vbin, gst_ghost_pad_new("sink", pad));
    gst_object_unref(pad);

    g_object_set(playbin, "uri", uriStr.c_str(), "video-sink", vbin, "audio-sink", audio, nullptr);
    bool ok = false;
    gst_element_set_state(playbin, GST_STATE_PLAYING);
    GstSample* sample = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 2 * GST_SECOND);
    if (sample)
    {
        GstCaps* scaps = gst_sample_get_caps(sample);
        GstBuffer* buf = gst_sample_get_buffer(sample);
        if (scaps && buf)
        {
            GstStructure* s = gst_caps_get_structure(scaps, 0);
            int w = 0, h = 0;
            if (gst_structure_get_int(s, "width", &w) &&
                gst_structure_get_int(s, "height", &h) && w > 0 && h > 0)
            {
                GstMapInfo map{};
                if (gst_buffer_map(buf, &map, GST_MAP_READ))
                {
                    const size_t need = (size_t)w * h * 4;
                    if (map.size >= need)
                    {
                        out.width = w;
                        out.height = h;
                        out.rgba.assign(map.data, map.data + need);
                        ok = true;
                    }
                    gst_buffer_unmap(buf, &map);
                }
            }
        }
        gst_sample_unref(sample);
    }
    else
    {
        GstBus* bus = gst_element_get_bus(playbin);
        if (GstMessage* msg = gst_bus_timed_pop_filtered(bus, 0, GST_MESSAGE_ERROR))
        {
            GError* e = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_error(msg, &e, &dbg);
            if (e)
            {
                WL_WARN_TAG("WARM", "video decode: {}", e->message);
                g_error_free(e);
            }
            g_free(dbg);
            gst_message_unref(msg);
        }
        if (bus) gst_object_unref(bus);
    }
    gst_element_set_state(playbin, GST_STATE_NULL);
    gst_object_unref(playbin);
    return ok;
}

void WorkspaceThumbs::Scan(const std::string& root)
{
    Clear();
    std::error_code ec;
    fs::path base = fs::u8path(root);
    if (fs::is_regular_file(base, ec))
        base = base.parent_path();
    if (!fs::is_directory(base, ec))
        return;
    m_Root = Utf8Path(base);

    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(base,
        fs::directory_options::skip_permission_denied, ec);
        it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        if (ec) { ec.clear(); continue; }
        const fs::path& p = it->path();
        if (it->is_directory(ec))
        {
            const std::string name = p.filename().string();
            if (name == ".git" || name == ".cache" || name == "node_modules")
                it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec))
            continue;
        const std::string ext = Lower(p.extension().string());
        if (IsImage(ext) || IsVideo(ext) || IsText(ext))
            files.push_back(p);
    }

    const int total = (int)files.size();
    for (int i = 0; i < total; ++i)
    {
        const fs::path& p = files[(size_t)i];
        const std::string path = Utf8Path(p);
        const std::string ext = Lower(p.extension().string());
        const float progress = total > 0 ? 0.5f + 0.4f * ((float)i / total) : 0.5f;
        Walnut::Application::SetSplashProgress(progress, TR("Prewarming Assets"));
        Walnut::Application::PumpSplash();

        if (IsText(ext))
        {
            // 预热文件系统缓存；解析缓存留给各编辑器自己的 Load。
            std::ifstream in(p, std::ios::binary);
            if (in.is_open())
            {
                std::vector<char> buf(64 * 1024);   // 栈上 64KB 会触发 C6262，改堆分配
                while (in.read(buf.data(), (std::streamsize)buf.size()) || in.gcount() > 0)
                    if (in.gcount() <= 0) break;
            }
            continue;
        }

        WorkspaceThumb t;
        if (LoadDisk(path, t))
        {
            m_Thumbs[path] = std::move(t);
            continue;
        }
        const bool ok = IsImage(ext) ? MakeImageThumb(path, t) : MakeVideoThumb(path, t);
        if (ok)
        {
            SaveDisk(path, t);
            m_Thumbs[path] = std::move(t);
        }
    }
    WL_INFO_TAG("WARM", "工作区预热完成：{} 个缩略图 / {} 个文件", (int)m_Thumbs.size(), total);
    Walnut::Application::PumpSplash();
}

Walnut::Image* WorkspaceThumbs::ImageFor(const std::string& path)
{
    const auto cached = m_Images.find(path);
    if (cached != m_Images.end())
        return cached->second.get();
    const WorkspaceThumb* t = Find(path);
    if (!t || t->rgba.empty())
        return nullptr;
    auto img = std::make_shared<Walnut::Image>((uint32_t)t->width, (uint32_t)t->height,
        Walnut::ImageFormat::RGBA, t->rgba.data());
    Walnut::Image* raw = img.get();
    m_Images[path] = std::move(img);
    return raw;
}

