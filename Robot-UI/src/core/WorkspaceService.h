#pragma once
// ==========================================================================
// WorkspaceService.h — 工作区重载的唯一入口
// --------------------------------------------------------------------------
// App 只把具体实现绑定进来；所有调用方只提交 scope，不再直接调
// ReloadRuntimeConfig / ReloadVideoResources / ReloadWorkspace。
// ==========================================================================
#include <functional>
#include <string>

class WorkspaceService
{
public:
    enum class Scope
    {
        Runtime,
        Video,
        RuntimeAndVideo,
        All
    };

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

    void Open(const std::string& path)
    {
        if (m_Open) m_Open(path);
        m_Root = path;
    }
    void Close()
    {
        if (m_Close) m_Close();
        m_Root.clear();
    }
    bool IsOpen() const { return !m_Root.empty(); }
    const std::string& Root() const { return m_Root; }
    void SetRoot(const std::string& path) { m_Root = path; }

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
        case Scope::RuntimeAndVideo:
            if (m_Runtime) m_Runtime();
            if (m_Video) m_Video();
            break;
        case Scope::All:
            if (m_All) m_All();
            break;
        }
    }

private:
    std::function<void()> m_Runtime;
    std::function<void()> m_Video;
    std::function<void()> m_All;
    std::function<void(const std::string&)> m_Open;
    std::function<void()> m_Close;
    std::string m_Root;
};
