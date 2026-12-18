#pragma once
// ==========================================================================
// PanelSupport.h — 文件面板的公共设施（不属于契约本身）
// --------------------------------------------------------------------------
// · 剪贴板命令队列：App 每帧统一监听 Ctrl+C/X/V，面板只消费自己的请求
// · 统一自动保存调度（停手 0.6s 写盘）
// · 焦点登记（Ctrl+S 只保存当前聚焦面板）
// · 统一状态栏 Status / 外部修改时间戳检测 / 面板级另存为
// 契约见 IFilePanel.h。
// ==========================================================================
#include "IFilePanel.h"
#include "DocumentEvent.h"
#include "NotificationBus.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>
#include "imgui.h"

namespace filepanel
{
    // ---- 剪贴板命令队列：App 每帧统一监听 Ctrl+C/X/V，面板只消费自己的请求 ----
    enum class ClipboardRequest { None, Copy, Cut, Paste };
    inline ClipboardRequest& ClipboardRequestRef()
    {
        static ClipboardRequest r = ClipboardRequest::None;
        return r;
    }
    inline std::string& ClipboardTargetRef()
    {
        static std::string path;
        return path;
    }
    inline std::string& ClipboardTextRef()
    {
        static std::string text;
        return text;
    }
    inline void RequestClipboard(ClipboardRequest r, const std::string& target, const std::string& text = {})
    {
        ClipboardRequestRef() = r;
        ClipboardTargetRef() = target;
        ClipboardTextRef() = text;
    }
    inline bool TakeClipboard(const std::string& target, ClipboardRequest& r, std::string& text)
    {
        if (ClipboardRequestRef() == ClipboardRequest::None || ClipboardTargetRef() != target)
            return false;
        r = ClipboardRequestRef();
        text = std::move(ClipboardTextRef());
        ClipboardRequestRef() = ClipboardRequest::None;
        ClipboardTargetRef().clear();
        return true;
    }
    struct ClipboardResult
    {
        bool ok = false;
        std::string message;
    };
    inline ClipboardResult& ClipboardResultRef()
    {
        static ClipboardResult r;
        return r;
    }
    inline void SetClipboardResult(bool ok, const std::string& message)
    {
        ClipboardResultRef() = { ok, message };
    }
    inline bool TakeClipboardResult(ClipboardResult& out)
    {
        if (ClipboardResultRef().message.empty())
            return false;
        out = std::move(ClipboardResultRef());
        ClipboardResultRef() = {};
        return true;
    }
    // ---- 统一自动保存调度 ------------------------------------------------
    // 每个面板只登记一个任务；App 每帧调用 TickAutoSave()。
    // 统一使用 0.6s 防抖，和具体编辑器无关。
    struct AutoSaveTask
    {
        void* owner = nullptr;
        double dueAt = 0.0;
        std::function<bool()> save;
    };
    inline std::vector<AutoSaveTask>& Registry_AutoSave()
    {
        static std::vector<AutoSaveTask> tasks;
        return tasks;
    }
    inline bool& AutoSaveEnabledRef()
    {
        static bool enabled = true;
        return enabled;
    }
    inline void SetAutoSaveEnabled(bool enabled)
    {
        AutoSaveEnabledRef() = enabled;
        if (!enabled)
            Registry_AutoSave().clear();
    }
    inline bool& StructureLockRef()
    {
        static bool locked = false;
        return locked;
    }
    inline void SetStructureLocked(bool locked) { StructureLockRef() = locked; }
    inline bool StructureLocked() { return StructureLockRef(); }
    inline bool AutoSaveEnabled() { return AutoSaveEnabledRef(); }
    inline void ScheduleAutoSaveFor(void* owner, std::function<bool()> save, double delay = 0.6)
    {
        if (!owner || !save)
            return;
        auto& tasks = Registry_AutoSave();
        for (auto& t : tasks)
            if (t.owner == owner)
            {
                t.dueAt = ImGui::GetTime() + delay;
                t.save = std::move(save);
                return;
            }
        tasks.push_back({ owner, ImGui::GetTime() + delay, std::move(save) });
    }
    inline void CancelAutoSaveFor(void* owner)
    {
        auto& tasks = Registry_AutoSave();
        for (auto it = tasks.begin(); it != tasks.end();)
        {
            if (it->owner == owner)
                it = tasks.erase(it);
            else
                ++it;
        }
    }
    inline void TickAutoSave()
    {
        if (!AutoSaveEnabled())
            return;
        if (ImGui::IsAnyItemActive())
            return;
        auto& tasks = Registry_AutoSave();
        const double now = ImGui::GetTime();
        for (size_t i = 0; i < tasks.size();)
        {
            AutoSaveTask& t = tasks[i];
            if (now < t.dueAt)
            {
                ++i;
                continue;
            }
            // 先移出再执行，回调里可以重新登记
            AutoSaveTask task = std::move(t);
            tasks.erase(tasks.begin() + (std::ptrdiff_t)i);
            task.save();
        }
    }
    // ---- 统一的“请求切到本面板标签页”状态 ----
    // 文件面板的 Focus() 只改状态，Draw() 在 Begin() 前统一调用 Apply()。
    struct FocusState
    {
        int frames = 0;
        void Request(int n = 1) { frames = n; }
        void Apply()
        {
            if (frames > 0)
            {
                ImGui::SetNextWindowFocus();
                --frames;
            }
        }
    };

    // ---- 统一状态栏：一行文字，5 秒内高亮，之后变灰 ----
    struct Status
    {
        std::string text;
        bool        error = false;
        double      at = 0.0;

        void Set(const std::string& t, bool err = false)
        {
            text = t;
            error = err;
            at = ImGui::GetTime();
            if (err)
                NotificationBus::Get().Post(NotificationBus::Level::Error, t);
        }
        void Clear() { text.clear(); error = false; }
        void Draw() const
        {
            if (text.empty())
                return;
            const bool fresh = (ImGui::GetTime() - at) < 5.0;
            const ImVec4 col = error ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                : fresh ? ImVec4(0.45f, 0.9f, 0.55f, 1.0f)
                : ImVec4(0.6f, 0.6f, 0.6f, 1.0f);
            ImGui::Separator();
            ImGui::TextColored(col, "%s", text.c_str());
        }
    };

    // ---- 外部修改检测：磁盘时间戳变了就返回 true（并更新记录）----
    inline bool StampChanged(const std::string& path, std::filesystem::file_time_type& stamp)
    {
        std::error_code ec;
        const auto t = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
        if (ec)
            return false;
        if (stamp == std::filesystem::file_time_type{})
        {
            stamp = t;
            return false;
        }
        if (t != stamp)
        {
            stamp = t;
            return true;
        }
        return false;
    }
    inline void RefreshStamp(const std::string& path, std::filesystem::file_time_type& stamp)
    {
        std::error_code ec;
        stamp = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
    }

    // ---- 面板级"另存为"：弹系统保存框（实现见 FilePanel.cpp，避免头文件牵连 FileManager） ----
    std::string PickSavePath(const char* filter, const char* defaultExt);
    // 焦点登记（面板 Draw 里调用 MarkFocused，析构里调用 Forget）
    inline IFilePanel*& Registry_Focused()
    {
        static IFilePanel* p = nullptr;
        return p;
    }
    inline bool& FocusThisFrameRef()
    {
        static bool v = false;
        return v;
    }
    inline bool& FocusLastFrameRef()
    {
        static bool v = false;
        return v;
    }
    // App 每帧开始时调用：把上一帧的焦点状态冻结下来供命令分发使用
    inline void BeginFocusFrame()
    {
        FocusLastFrameRef() = FocusThisFrameRef();
        FocusThisFrameRef() = false;
    }
    inline void MarkFocused(IFilePanel* p)
    {
        Registry_Focused() = p;
        FocusThisFrameRef() = true;
    }
    inline void Forget(IFilePanel* p) { if (Registry_Focused() == p) Registry_Focused() = nullptr; }
    inline IFilePanel* Focused() { return Registry_Focused(); }
    inline bool HadFocusLastFrame() { return FocusLastFrameRef(); }
} // namespace filepanel
