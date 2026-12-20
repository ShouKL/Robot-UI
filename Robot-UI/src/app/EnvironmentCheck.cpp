// ============================================================================
// File   : Robot-UI/src/app/EnvironmentCheck.cpp
// Module : App / Diagnostics
// Brief  : 实现启动期 Vulkan、GStreamer、工作区及工程配置文件的诊断检查
// Details:
//   - 实现 Report::HasBlocking 与 Report::Count 统计各等级诊断项与阻塞状态
//   - 通过 CheckVulkan 与 CheckGStreamer 检测显卡设备、必需插件及硬解支持
//   - 校验工作区可写性与空间、kernel 配置解析及工程完整性并输出汇总日志
// ============================================================================
#include "app/EnvironmentCheck.h"
#include "platform/FileService.h"

#include "Walnut/Application.h"
#include "Walnut/Core/Log.h"
#include "model/ProjectModel.h"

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
    // ----------------------------------------------------------------------------
    // 诊断报告查询方法
    // ----------------------------------------------------------------------------
    // 检查报告中是否存在阻塞运行的 Error 级别条目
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

    // ----------------------------------------------------------------------------
    // 分项环境检查实现
    // ----------------------------------------------------------------------------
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

        // 查询 GStreamer 注册表中是否存在指定名称的元素工厂
        bool HasFactory(const char* name)
        {
            GstRegistry* reg = gst_registry_get();
            if (!reg) return false;
            GstPluginFeature* f = gst_registry_find_feature(reg, name, GST_TYPE_ELEMENT_FACTORY);
            if (!f) return false;
            // gst_registry_find_feature 返回对象须调用 gst_object_unref 释放
            gst_object_unref(f);
            return true;
        }

        // 检测可用的 Vulkan 物理设备并记录显卡名称与驱动版本号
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

        // 初始化 GStreamer 并核查必需媒体插件及硬件 H.264 解码器
        void CheckGStreamer(Report& r)
        {
            GError* err = nullptr;
            // gst_init_check 探测失败时需手动通过 g_error_free 释放错误信息
            if (!gst_init_check(nullptr, nullptr, &err))
            {
                std::string msg = err ? err->message : "gst_init 失败";
                if (err) g_error_free(err);
                Add(r, "gstreamer", "GStreamer", Level::Error, true, msg,
                    "检查 GStreamer 安装和 PATH / GST_PLUGIN_PATH");
                return;
            }
            gchar* gstVer = gst_version_string();
            Add(r, "gstreamer", "GStreamer", Level::Info, false, gstVer ? gstVer : "");
            // gst_version_string 返回 GLib 堆字符串须调用 g_free 释放
            g_free(gstVer);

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

        // 校验工作区目录存在性、缓存目录写入权限及磁盘可用空间
        void CheckWorkspace(Report& r, const std::string& root)
        {
            std::error_code ec;
            // 使用 fs::u8path 解析 UTF-8 路径以兼容含非 ASCII 字符的目录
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
                    ".cache 不可写: " + FileService::PathToUtf8(cache), "检查目录权限或杀毒软件");
            else
            {
                fs::remove(probe, ec);
                Add(r, "workspace.write", "Workspace write", Level::Info, false, FileService::PathToUtf8(cache));
            }

            ULARGE_INTEGER freeBytes{};
            // 调用宽字符 Win32 接口 GetDiskFreeSpaceExW 查询磁盘剩余容量
            if (GetDiskFreeSpaceExW(fs::u8path(root).c_str(), &freeBytes, nullptr, nullptr))
            {
                const double gb = (double)freeBytes.QuadPart / (1024.0 * 1024.0 * 1024.0);
                char buf[128];
                std::snprintf(buf, sizeof(buf), "%.1f GB free", gb);
                Add(r, "disk", "Disk", gb < 1.0 ? Level::Warning : Level::Info, false, buf,
                    gb < 1.0 ? "剩余空间不足，录制可能失败" : "");
            }
        }

        // 检查 .kernel 状态文件是否存在并验证其 YAML 格式可解析性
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
            // YAML 解析失败仅记录 Warning，确保可回退到默认 UI 状态
            try
            {
                YAML::Load(FileService::ReadTextOrThrow(kernelPath));
                Add(r, "kernel", "Kernel", Level::Info, false, kernelPath);
            }
            catch (const std::exception& e)
            {
                Add(r, "kernel", "Kernel", Level::Warning, false,
                    std::string("解析失败: ") + e.what(), "将使用默认 UI 状态");
            }
        }

        // 查找工作区 .rbt 工程文件并校验图、协议与流引用文件完整性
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
            // 工程文件解析失败记为阻塞 Error，防止加载损坏工程状态
            if (!pm.Load(FileService::PathToUtf8(rbt)))
            {
                Add(r, "project", "Project", Level::Error, true,
                    "工程无法解析: " + FileService::PathToUtf8(rbt.filename()), "检查 .rbt 格式或从备份恢复");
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
            }
            for (const auto& s : pm.Streams())
                need(s.streamFile);
            need(pm.VideoFile());

            if (!missing.empty())
                Add(r, "project.files", "Project files", Level::Warning, false,
                    "引用文件缺失: " + missing, "打开工作区后补齐或重新指定");
            else
                Add(r, "project", "Project", Level::Info, false, FileService::PathToUtf8(rbt.filename()));
        }
    }

    // ----------------------------------------------------------------------------
    // 环境诊断总入口
    // ----------------------------------------------------------------------------
    // 依次执行图形、媒体、工作区与工程检查并汇总输出诊断日志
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
