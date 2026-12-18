#pragma once
// ==========================================================================
// RuntimeManager.h — Preview / Live / Stopped 的唯一宿主状态
// ==========================================================================
#include <atomic>
class RuntimeManager
{
public:
    enum class Mode { Stopped, Preview, Live };

    static int GlobalMode()
    {
        return GlobalModeRef().load();
    }
    static void SetGlobalMode(Mode m)
    {
        GlobalModeRef().store((int)m);
    }

    Mode Get() const { return m_Mode; }
    bool IsStopped() const { return m_Mode == Mode::Stopped; }
    bool IsPreview() const { return m_Mode == Mode::Preview; }
    bool IsLive() const { return m_Mode == Mode::Live; }

    void Set(Mode mode) { m_Mode = mode; SetGlobalMode(mode); }
    void StartPreview(void* owner) { m_Mode = Mode::Preview; m_PreviewOwner = owner; SetGlobalMode(Mode::Preview); }
    bool IsPreviewOwner(const void* owner) const { return IsPreview() && m_PreviewOwner == owner; }
    void Stop() { m_Mode = Mode::Stopped; m_PreviewOwner = nullptr; SetGlobalMode(Mode::Stopped); }

private:
    static std::atomic<int>& GlobalModeRef()
    {
        static std::atomic<int> mode{ 0 };
        return mode;
    }
    Mode m_Mode = Mode::Stopped;
    void* m_PreviewOwner = nullptr;
};
