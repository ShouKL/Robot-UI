// ============================================================================
// File   : Robot-UI/src/document/WorkspaceService.h
// Module : Document / Workspace
// Brief  : 定义工作区根路径管理与分层重载调度类 WorkspaceService
// Details:
//   - Bind 注入打开、关闭及各作用域重载回调闭包
//   - 维护根目录 m_Root，提供 Open、Close、IsOpen 与 Root
//   - Reload 按 Scope 枚举分别触发 Runtime、Video 或 All 重载
// ============================================================================
#pragma once

#include <functional>
#include <string>

// 协调工作区打开关闭、根目录状态维护与分作用域重载回调
class WorkspaceService
{
public:

    // ----------------------------------------------------------------------------
    // 重载作用域与回调绑定
    // ----------------------------------------------------------------------------
    // 指定工作区重载触发的目标子系统范围
    enum class Scope
    {
        Runtime,
        Video,
        RuntimeAndVideo,
        All
    };

    // 注入运行时、视频、全量重载及工作区开关回调函数
    void Bind(std::function<void()> runtime,
        std::function<void()> video,
        std::function<void()> all,
        std::function<void(const std::string&)> open,
        std::function<void()> close)
    {
        m_Runtime = std::move(runtime);
        m_Video = std::move(video);
        m_All = std::move(all);
        m_Open = std::move(open);
        m_Close = std::move(close);
    }

    // ----------------------------------------------------------------------------
    // 工作区生命周期与重载分发
    // ----------------------------------------------------------------------------
    // 触发打开回调并记录当前工作区根目录路径
    void Open(const std::string& path)
    {
        if (m_Open) m_Open(path);
        m_Root = path;
    }
    // 触发关闭回调并清空当前工作区根目录路径
    void Close()
    {
        if (m_Close) m_Close();
        m_Root.clear();
    }
    bool IsOpen() const { return !m_Root.empty(); }
    const std::string& Root() const { return m_Root; }
    void SetRoot(const std::string& path) { m_Root = path; }

    // 根据指定 Scope 分发执行对应的子系统重载回调
    void Reload(Scope scope)
    {
        switch (scope)
        {
        case Scope::Runtime:
            if (m_Runtime) m_Runtime();
            break;
        case Scope::Video:
            if (m_Video) m_Video();
            break;
        // 组合作用域依次调用运行时与视频重载回调而非触发 All 回调
        case Scope::RuntimeAndVideo:
            if (m_Runtime) m_Runtime();
            if (m_Video) m_Video();
            break;
        case Scope::All:
            if (m_All) m_All();
            break;
        }
    }

// ----------------------------------------------------------------------------
// 注入回调与根路径状态
// ----------------------------------------------------------------------------
private:
    std::function<void()> m_Runtime;
    std::function<void()> m_Video;
    std::function<void()> m_All;
    std::function<void(const std::string&)> m_Open;
    std::function<void()> m_Close;
    std::string m_Root;
};
