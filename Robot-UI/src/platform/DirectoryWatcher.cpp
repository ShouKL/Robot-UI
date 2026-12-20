// ============================================================================
// File   : Robot-UI/src/platform/DirectoryWatcher.cpp
// Module : Platform / IO
// Brief  : 基于 Win32 重叠 I/O 实现运行时目录监控与去抖逻辑
// Details:
//   - Start 与 Stop 管理目录句柄、同步事件及后台监控线程
//   - Loop 调用 ReadDirectoryChangesW 并由 Relevant 过滤扩展名
//   - ConsumeChange 结合 SaveService::LastWriteMs 做 200ms 去抖
// ============================================================================
#include "platform/DirectoryWatcher.h"
#include "platform/SaveService.h"

#include <chrono>
#include <cwctype>
#include <filesystem>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

// ----------------------------------------------------------------------------
// 生命周期与控制接口
// ----------------------------------------------------------------------------
// 析构时停止后台监听线程并释放系统句柄
RuntimeDirWatcher::~RuntimeDirWatcher()
{
    Stop();
}

// 启动异步目录监听线程，监视指定目录及其子目录变更
void RuntimeDirWatcher::Start(const std::string& dir)
{
    Stop();
    if (dir.empty())
        return;
    const std::wstring wdir = std::filesystem::u8path(dir).wstring();
    // 以备份语义与重叠 I/O 标志打开目录句柄以支持异步取消
    HANDLE hDir = CreateFileW(wdir.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (hDir == INVALID_HANDLE_VALUE)
        return;
    m_Dir = hDir;
    // 使用手动重置事件分别驱动重叠 I/O 完成通知与退出信号
    m_IoEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_StopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_IoEvent || !m_StopEvent)
    {
        CloseHandles();
        return;
    }
    m_Stop = false;
    m_Thread = std::thread([this] { Loop(); });
}

// 通知监听线程退出、取消挂起 I/O 并回收所有句柄
void RuntimeDirWatcher::Stop()
{
    m_Stop = true;
    // 先发停止事件再调用 CancelIoEx，确保阻塞的等待立即唤醒
    if (m_StopEvent)
        SetEvent(static_cast<HANDLE>(m_StopEvent));
    if (m_Dir)
        CancelIoEx(static_cast<HANDLE>(m_Dir), nullptr);
    if (m_Thread.joinable())
        m_Thread.join();
    CloseHandles();
}

// 消费并清除目录变更标记，内置自身保存抑制与防抖窗口
bool RuntimeDirWatcher::ConsumeChange()
{
    if (!m_Dirty.load())
        return false;
    // 忽略 SaveService 自身写入后 500ms 内的变更以避免回环刷新
    if (SaveService::LastWriteMs() > 0 && NowMs() - SaveService::LastWriteMs() < 500)
    {
        m_Dirty = false;
        return false;
    }
    const long long last = m_LastMs.load();
    const long long now = NowMs();
    // 对连续变更应用 200ms 防抖延迟，等待批量写操作落稳
    if (now - last < 200)
        return false;
    m_Dirty = false;
    return true;
}

// ----------------------------------------------------------------------------
// 内部辅助与后台监听线程
// ----------------------------------------------------------------------------
// 安全关闭目录与事件句柄并将指针置空
void RuntimeDirWatcher::CloseHandles()
{
    if (m_Dir)
    {
        CloseHandle(static_cast<HANDLE>(m_Dir));
        m_Dir = nullptr;
    }
    if (m_IoEvent)
    {
        CloseHandle(static_cast<HANDLE>(m_IoEvent));
        m_IoEvent = nullptr;
    }
    if (m_StopEvent)
    {
        CloseHandle(static_cast<HANDLE>(m_StopEvent));
        m_StopEvent = nullptr;
    }
}

// 返回基于 steady_clock 的单调毫秒时间戳
long long RuntimeDirWatcher::NowMs()
{
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// 按不区分大小写的扩展名过滤运行时关心的配置文件
bool RuntimeDirWatcher::Relevant(const wchar_t* name, unsigned long chars)
{
    std::wstring s(name, name + chars);
    const size_t dot = s.find_last_of(L'.');
    if (dot == std::wstring::npos)
        return false;
    std::wstring ext = s.substr(dot);
    for (wchar_t& c : ext)
        c = (wchar_t)::towlower(c);
    return ext == L".rbt" || ext == L".protocol" || ext == L".logic"
        || ext == L".input" || ext == L".stream" || ext == L".video";
}

// 后台线程主循环，持续通过 ReadDirectoryChangesW 监听变更
void RuntimeDirWatcher::Loop()
{
    std::vector<BYTE> buf(64 * 1024);
    HANDLE hDir = static_cast<HANDLE>(m_Dir);
    HANDLE hIo = static_cast<HANDLE>(m_IoEvent);
    HANDLE hStop = static_cast<HANDLE>(m_StopEvent);
    HANDLE waitHandles[2] = { hStop, hIo };
    while (!m_Stop.load())
    {
        // 每次发起异步读取前手动复位事件并重置 OVERLAPPED 结构
        ResetEvent(hIo);
        OVERLAPPED ov{};
        ov.hEvent = hIo;
        DWORD bytes = 0;
        BOOL ok = ReadDirectoryChangesW(hDir, buf.data(), (DWORD)buf.size(), TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE,
            &bytes, &ov, nullptr);
        if (!ok)
        {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING)
                break;
        }
        const DWORD waited = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        // 收到停止信号时同步等待 CancelIoEx 完成，防止内核写悬空缓冲区
        if (waited != WAIT_OBJECT_0 + 1 || m_Stop.load())
        {
            CancelIoEx(hDir, &ov);
            DWORD dummy = 0;
            GetOverlappedResult(hDir, &ov, &dummy, TRUE);
            break;
        }
        if (!GetOverlappedResult(hDir, &ov, &bytes, FALSE))
            break;
        // 缓冲区溢出时内核可能返回零字节通知，直接进入下一轮监听
        if (bytes == 0)
            continue;
        BYTE* p = buf.data();
        for (;;)
        {
            // 按 NextEntryOffset 步进遍历变长通知结构体链表
            auto* info = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(p);
            const DWORD chars = info->FileNameLength / sizeof(wchar_t);
            if (Relevant(info->FileName, chars))
            {
                m_LastMs = NowMs();
                m_Dirty = true;
            }
            if (info->NextEntryOffset == 0)
                break;
            p += info->NextEntryOffset;
        }
    }
}
