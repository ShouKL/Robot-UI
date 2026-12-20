// ============================================================================
// File   : Robot-UI/src/runtime/bus/RuntimeMode.h
// Module : Runtime / Bus
// Brief  : 定义运行时运行模式管理类，维护全局原子状态与预览归属权
// Details:
//   - 声明 RuntimeManager 类及 Mode 枚举（Stopped、Preview、Live）
//   - 通过静态 std::atomic<int> 提供 GlobalMode() 与 SetGlobalMode() 原子读写
//   - 提供 StartPreview()、IsPreviewOwner() 与 Stop() 管理预览归属与状态切换
// ============================================================================
#pragma once

#include <atomic>
// 管理实例运行模式与预览所有权，并同步全局原子模式状态
class RuntimeManager
{
public:
    // 定义停止、预览与在线运行三种生命周期模式
    enum class Mode { Stopped, Preview, Live };

    // ----------------------------------------------------------------------------
    // 全局原子模式读写
    // ----------------------------------------------------------------------------
    static int GlobalMode()
    {
        return GlobalModeRef().load();
    }
    static void SetGlobalMode(Mode m)
    {
        GlobalModeRef().store((int)m);
    }

    // ----------------------------------------------------------------------------
    // 实例模式与预览所有权控制
    // ----------------------------------------------------------------------------
    Mode Get() const { return m_Mode; }
    bool IsStopped() const { return m_Mode == Mode::Stopped; }
    bool IsPreview() const { return m_Mode == Mode::Preview; }
    bool IsLive() const { return m_Mode == Mode::Live; }

    // 设置实例当前运行模式并同步刷新全局原子模式
    void Set(Mode mode) { m_Mode = mode; SetGlobalMode(mode); }
    // 以指定持有者身份进入预览模式并记录预览所有权指针
    void StartPreview(void* owner) { m_Mode = Mode::Preview; m_PreviewOwner = owner; SetGlobalMode(Mode::Preview); }
    // 校验当前是否处于预览模式且由指定对象持有预览权
    bool IsPreviewOwner(const void* owner) const { return IsPreview() && m_PreviewOwner == owner; }
    // 停止运行并清空预览持有者，同时将全局模式重置为 Stopped
    void Stop() { m_Mode = Mode::Stopped; m_PreviewOwner = nullptr; SetGlobalMode(Mode::Stopped); }

private:
    // 通过函数内静态局部变量维持跨编译单元安全的全局原子状态
    static std::atomic<int>& GlobalModeRef()
    {
        static std::atomic<int> mode{ 0 };
        return mode;
    }
    Mode m_Mode = Mode::Stopped;
    void* m_PreviewOwner = nullptr;
};
