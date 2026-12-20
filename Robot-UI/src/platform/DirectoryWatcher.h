// ============================================================================
// File   : Robot-UI/src/platform/DirectoryWatcher.h
// Module : Platform / IO
// Brief  : 声明运行时目录变更监听类 RuntimeDirWatcher
// Details:
//   - 公开 Start、Stop 与 ConsumeChange 控制监听并消费变更状态
//   - 封装平台句柄、std::thread 与原子状态标记以支持线程安全监听
// ============================================================================
#pragma once

#include <atomic>
#include <string>
#include <thread>

// ----------------------------------------------------------------------------
// 运行时目录监听
// ----------------------------------------------------------------------------
// 基于 Windows 重叠 I/O 异步监听运行时配置目录的变更
class RuntimeDirWatcher
{
public:
    // 析构并自动停止监听线程
    ~RuntimeDirWatcher();

    // 开启对指定 UTF-8 目录路径的递归文件变更监听
    void Start(const std::string& dir);
    // 阻塞停止后台监听线程并释放系统资源
    void Stop();
    // 轮询并消费有效的文件变更事件，内部执行防抖与自保存过滤
    bool ConsumeChange();

private:

    // ----------------------------------------------------------------------------
    // 内部线程与同步状态
    // ----------------------------------------------------------------------------
    // 关闭所有 Win32 目录与事件句柄
    void CloseHandles();
    // 获取单调时钟毫秒时间戳
    static long long NowMs();
    // 判断变更文件名是否属于关注的项目配置后缀
    static bool Relevant(const wchar_t* name, unsigned long chars);
    // 后台监听线程入口循环
    void Loop();

    // 使用 void* 隐藏 Windows HANDLE 类型以避免头文件污染
    void* m_Dir = nullptr;
    void* m_IoEvent = nullptr;
    void* m_StopEvent = nullptr;
    std::thread m_Thread;
    std::atomic<bool> m_Stop{ false };
    std::atomic<bool> m_Dirty{ false };
    std::atomic<long long> m_LastMs{ 0 };
};
