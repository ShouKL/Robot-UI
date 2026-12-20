// ============================================================================
// File   : Robot-UI/src/document/EditorSupport.h
// Module : Document / Support
// Brief  : 提供 filepanel 剪贴板、自动保存、窗口状态与焦点辅助设施
// Details:
//   - 提供 ClipboardRequest 与 ClipboardResult 剪贴板收发机制
//   - 管理 AutoSaveTask 定时自动保存队列及全局结构锁标志
//   - 定义 WindowChrome、Status、时间戳比对及跨帧焦点跟踪函数
// ============================================================================
#pragma once

#include "document/IFileEditor.h"
#include "document/DocumentEvent.h"
#include "core/NotificationBus.h"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>
#include "imgui.h"

// 提供文件面板共享的剪贴板、自动保存、窗口状态与时间戳工具
namespace filepanel
{
    // ----------------------------------------------------------------------------
    // 面板剪贴板请求与结果传递
    // ----------------------------------------------------------------------------
    // 定义路由至当前焦点文档面板的剪贴板操作类型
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
    // 向指定目标路径的面板投递一次剪贴板操作请求与负载文本
    inline void RequestClipboard(ClipboardRequest r, const std::string& target, const std::string& text = {})
    {
        ClipboardRequestRef() = r;
        ClipboardTargetRef() = target;
        ClipboardTextRef() = text;
    }
    // 仅当目标路径匹配时消费并清空待处理的剪贴板请求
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
    // 封装剪贴板操作执行后的成功状态与提示信息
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
    // 取出并清空最近一次非空剪贴板操作反馈结果
    inline bool TakeClipboardResult(ClipboardResult& out)
    {
        if (ClipboardResultRef().message.empty())
            return false;
        out = std::move(ClipboardResultRef());
        ClipboardResultRef() = {};
        return true;
    }

    // ----------------------------------------------------------------------------
    // 自动保存调度与结构锁定状态
    // ----------------------------------------------------------------------------
    // 描述单个面板的延迟自动保存回调及到期时间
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
    // 切换全局自动保存开关，禁用时立即清空已调度任务队列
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
    // 为指定面板注册或防抖重置延迟自动保存任务
    inline void ScheduleAutoSaveFor(void* owner, std::function<bool()> save, double delay = 0.6)
    {
        if (!owner || !save)
            return;
        auto& tasks = Registry_AutoSave();
        // 同一 owner 已存在任务时直接刷新到期时间实现防抖合并
        for (auto& t : tasks)
            if (t.owner == owner)
            {
                t.dueAt = ImGui::GetTime() + delay;
                t.save = std::move(save);
                return;
            }
        tasks.push_back({ owner, ImGui::GetTime() + delay, std::move(save) });
    }
    // 移除指定面板所有待执行的自动保存任务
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
    // 每帧检查并在无控件激活时执行到期的自动保存回调
    inline void TickAutoSave()
    {
        if (!AutoSaveEnabled())
            return;
        // 有 ImGui 控件处于交互激活状态时跳过触发以免打断输入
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
            // 先移出并擦除队列元素再执行回调，避免回调内重入导致越界
            AutoSaveTask task = std::move(t);
            tasks.erase(tasks.begin() + (std::ptrdiff_t)i);
            task.save();
        }
    }

    // ----------------------------------------------------------------------------
    // 窗口外观、焦点与状态栏辅助
    // ----------------------------------------------------------------------------
    // 管理跨多帧延迟生效的 ImGui 窗口焦点请求计数
    struct FocusState
    {
        int frames = 0;
        void Request(int n = 1) { frames = n; }
        // 在剩余请求帧数大于零时调用 SetNextWindowFocus 并递减
        void Apply()
        {
            if (frames > 0)
            {
                ImGui::SetNextWindowFocus();
                --frames;
            }
        }
    };

    // 封装文档窗口所需的停靠帧计数与焦点请求状态
    struct WindowChrome
    {
        int        dockFrames = 0;
        FocusState focus;

        void RequestDock(int frames = 3) { dockFrames = frames; }
        void RequestFocus(int frames = 1) { focus.Request(frames); }
    };

    void    SetDefaultDocumentDockId(ImGuiID dockId);
    ImGuiID DefaultDocumentDockId();
    // 声明开启文档窗口、应用停靠几何属性并追踪焦点的接口
    bool    BeginDocumentWindow(IFilePanel* owner, const char* title, bool* pOpen,
        WindowChrome& chrome, ImVec2 defaultSize, ImGuiWindowFlags flags = 0,
        bool centerOnFirstUse = false);

    // 维护面板底部状态栏消息、错误级别及定时淡化显示
    struct Status
    {
        std::string text;
        bool        error = false;
        double      at = 0.0;

        // 更新状态提示文本与时间戳，错误级别同步推送至 NotificationBus
        void Set(const std::string& t, bool err = false)
        {
            text = t;
            error = err;
            at = ImGui::GetTime();
            if (err)
                NotificationBus::Get().Post(NotificationBus::Level::Error, t);
        }
        void Clear() { text.clear(); error = false; }
        // 绘制带分隔线的状态文本并按错误状态或 5 秒时效着色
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

    // ----------------------------------------------------------------------------
    // 文件时间戳检测与全局焦点跟踪
    // ----------------------------------------------------------------------------
    // 比较磁盘文件最后修改时间是否变化并更新缓存时间戳
    inline bool StampChanged(const std::string& path, std::filesystem::file_time_type& stamp)
    {
        std::error_code ec;
        // 使用 std::filesystem::u8path 解析 UTF-8 路径并容错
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
    // 静默刷新缓存的文件最后修改时间，查询失败时忽略错误码
    inline void RefreshStamp(const std::string& path, std::filesystem::file_time_type& stamp)
    {
        std::error_code ec;
        stamp = std::filesystem::last_write_time(std::filesystem::u8path(path), ec);
    }

    std::string PickSavePath(const char* filter, const char* defaultExt);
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
    // 在新帧开始时滚动保存上一帧焦点命中状态并复位本帧标记
    inline void BeginFocusFrame()
    {
        FocusLastFrameRef() = FocusThisFrameRef();
        FocusThisFrameRef() = false;
    }
    // 记录当前帧获得焦点的面板指针并置位本帧焦点标记
    inline void MarkFocused(IFilePanel* p)
    {
        Registry_Focused() = p;
        FocusThisFrameRef() = true;
    }
    // 面板销毁或关闭时清除悬空的全局焦点指针引用
    inline void Forget(IFilePanel* p) { if (Registry_Focused() == p) Registry_Focused() = nullptr; }
    inline IFilePanel* Focused() { return Registry_Focused(); }
    inline bool HadFocusLastFrame() { return FocusLastFrameRef(); }
}
