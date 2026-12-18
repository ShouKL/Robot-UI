#include "EnvironmentCheck.h"

#include "Walnut/Application.h"
#include "Walnut/Core/Log.h"
#include "..\model\Project.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstring>

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>
#include <windows.h>

namespace fs = std::filesystem;

namespace envcheck
{
    bool Report::HasBlocking() const
    {
        for (const auto& i : items)
            if (i.blocking && i.level == Level::Error)
                return true;
        return false;
    }

    int Report::Count(Level level) const
    {
        int n = 0;
        for (const auto& i : items)
            if (i.level == level) ++n;
        return n;
    }

    namespace
    {
        void Add(Report& r, const char* id, const char* title, Level level, bool blocking,
            std::string detail, std::string hint = {})
        {
            Item item;
            item.id = id;
            item.title = title;
            item.level = level;
            item.blocking = blocking;
            item.detail = std::move(detail);
            item.hint = std::move(hint);
            r.items.push_back(item);
        }

        bool HasFactory(const char* name)
        {
            GstRegistry* reg = gst_registry_get();
            if (!reg) return false;
            GstPluginFeature* f = gst_registry_find_feature(reg, name, GST_TYPE_ELEMENT_FACTORY);
            if (!f) return false;
            gst_object_unref(f);
            return true;
        }

        void CheckVulkan(Report& r)
        {
            VkPhysicalDevice dev = Walnut::Application::GetPhysicalDevice();
            if (dev == VK_NULL_HANDLE)
            {
                Add(r, "vulkan", "Vulkan", Level::Error, true,
                    "没有可用的 Vulkan 物理设备", "更新显卡驱动或检查 Vulkan 运行库");
                return;
            }
            VkPhysicalDeviceProperties p{};
            vkGetPhysicalDeviceProperties(dev, &p);
            char buf[512];
            std::snprintf(buf, sizeof(buf), "%s / driver %u.%u.%u",
                p.deviceName,
                VK_API_VERSION_MAJOR(p.driverVersion),
                VK_API_VERSION_MINOR(p.driverVersion),
                VK_API_VERSION_PATCH(p.driverVersion));
            Add(r, "vulkan", "Vulkan", Level::Info, false, buf);
        }

        void CheckGStreamer(Report& r)
        {
            GError* err = nullptr;
            if (!gst_init_check(nullptr, nullptr, &err))
            {
                std::string msg = err ? err->message : "gst_init 失败";
                if (err) g_error_free(err);
                Add(r, "gstreamer", "GStreamer", Level::Error, true, msg,
                    "检查 GStreamer 安装和 PATH / GST_PLUGIN_PATH");
                return;
            }
            Add(r, "gstreamer", "GStreamer", Level::Info, false, gst_version_string());

            const char* required[] = {
                "rtspsrc", "rtph264depay", "h264parse", "videoconvert",
                "appsink", "mp4mux", "splitmuxsink", "x264enc"
            };
            std::string missing;
            for (const char* name : required)
                if (!HasFactory(name))
                    missing += std::string(missing.empty() ? "" : ", ") + name;
            if (!missing.empty())
                Add(r, "gstreamer.elements", "GStreamer elements", Level::Error, true,
                    "缺少必需插件: " + missing, "安装 gst-plugins-good/bad/ugly/libav");
            else
                Add(r, "gstreamer.elements", "GStreamer elements", Level::Info, false, "必需插件齐全");

            const char* hw[] = { "nvh264dec", "d3d11h264dec", "qsvh264dec" };
            std::string found;
            for (const char* name : hw)
                if (HasFactory(name))
                    found += std::string(found.empty() ? "" : ", ") + name;
            if (found.empty())
                Add(r, "gstreamer.hw", "Hardware decoder", Level::Warning, false,
                    "未找到硬件 H.264 解码器", "将使用软件解码，CPU 占用会更高");
            else
                Add(r, "gstreamer.hw", "Hardware decoder", Level::Info, false, found);
        }

        void CheckWorkspace(Report& r, const std::string& root)
        {
            std::error_code ec;
            if (root.empty() || !fs::is_directory(fs::u8path(root), ec))
            {
                Add(r, "workspace", "Workspace", Level::Warning, false,
                    "工作区目录不存在: " + root);
                return;
            }
            const fs::path cache = fs::u8path(root) / ".cache";
            fs::create_directories(cache, ec);
            const fs::path probe = cache / ".envcheck.tmp";
            {
                std::ofstream out(probe, std::ios::binary);
                out << "ok";
            }
            if (!fs::exists(probe, ec))
                Add(r, "workspace.write", "Workspace write", Level::Warning, false,
                    ".cache 不可写: " + cache.string(), "检查目录权限或杀毒软件");
            else
            {
                fs::remove(probe, ec);
                Add(r, "workspace.write", "Workspace write", Level::Info, false, cache.string());
            }

            ULARGE_INTEGER freeBytes{};
            if (GetDiskFreeSpaceExW(fs::u8path(root).c_str(), &freeBytes, nullptr, nullptr))
            {
                const double gb = (double)freeBytes.QuadPart / (1024.0 * 1024.0 * 1024.0);
                char buf[128];
                std::snprintf(buf, sizeof(buf), "%.1f GB free", gb);
                Add(r, "disk", "Disk", gb < 1.0 ? Level::Warning : Level::Info, false, buf,
                    gb < 1.0 ? "剩余空间不足，录制可能失败" : "");
            }
        }

        void CheckKernel(Report& r, const std::string& kernelPath)
        {
            if (kernelPath.empty())
                return;
            std::error_code ec;
            if (!fs::exists(fs::u8path(kernelPath), ec))
            {
                Add(r, "kernel", "Kernel", Level::Info, false, "没有 .kernel（首次启动）");
                return;
            }
            try
            {
                YAML::LoadFile(kernelPath);
                Add(r, "kernel", "Kernel", Level::Info, false, kernelPath);
            }
            catch (const std::exception& e)
            {
                Add(r, "kernel", "Kernel", Level::Warning, false,
                    std::string("解析失败: ") + e.what(), "将使用默认 UI 状态");
            }
        }

        void CheckProject(Report& r, const std::string& root)
        {
            std::error_code ec;
            if (root.empty() || !fs::is_directory(fs::u8path(root), ec))
                return;
            fs::path rbt;
            for (const auto& de : fs::directory_iterator(fs::u8path(root), ec))
            {
                if (!ec && de.is_regular_file() && de.path().extension() == ".rbt")
                {
                    rbt = de.path();
                    break;
                }
            }
            if (rbt.empty())
            {
                Add(r, "project", "Project", Level::Warning, false, "工作区没有 .rbt");
                return;
            }

            project::Model pm;
            if (!pm.Load(rbt.string()))
            {
                Add(r, "project", "Project", Level::Error, true,
                    "工程无法解析: " + rbt.filename().string(), "检查 .rbt 格式或从备份恢复");
                return;
            }

            std::string missing;
            auto need = [&](const std::string& rel) {
                if (rel.empty()) return;
                if (!fs::exists(fs::u8path(root) / fs::u8path(rel), ec))
                    missing += std::string(missing.empty() ? "" : ", ") + rel;
            };
            for (const auto& g : pm.Graphs())
            {
                need(g.files.graph);
                for (const auto& x : g.files.protocols) need(x);
                for (const auto& x : g.files.inputs) need(x);
                need(!g.files.inputs.empty() ? g.files.inputs.front().c_str() : "");
            }
            for (const auto& s : pm.Streams())
                need(s.streamFile);
            need(pm.VideoFile());

            if (!missing.empty())
                Add(r, "project.files", "Project files", Level::Warning, false,
                    "引用文件缺失: " + missing, "打开工作区后补齐或重新指定");
            else
                Add(r, "project", "Project", Level::Info, false, rbt.filename().string());
        }
    } // namespace

    Report Run(const std::string& workspaceRoot, const std::string& kernelPath)
    {
        Report r;
        CheckVulkan(r);
        CheckGStreamer(r);
        CheckWorkspace(r, workspaceRoot);
        CheckKernel(r, kernelPath);
        CheckProject(r, workspaceRoot);

        for (const auto& i : r.items)
        {
            const char* tag = i.level == Level::Error ? "ERROR" :
                (i.level == Level::Warning ? "WARN" : "INFO");
            if (!i.hint.empty())
                WL_INFO_TAG("ENV", "[{}] {}: {} ({}) — {}", tag, i.title, i.detail, i.hint,
                    i.blocking ? "blocking" : "non-blocking");
            else
                WL_INFO_TAG("ENV", "[{}] {}: {}", tag, i.title, i.detail);
        }
        WL_INFO_TAG("ENV", "诊断完成: {} error / {} warning / {} info",
            r.Count(Level::Error), r.Count(Level::Warning), r.Count(Level::Info));
        return r;
    }
}
