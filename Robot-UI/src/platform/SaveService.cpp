// ============================================================================
// File   : Robot-UI/src/platform/SaveService.cpp
// Module : Platform / IO
// Brief  : 实现异步后台保存服务 SaveService 的任务队列与原子落盘线程
// Details:
//   - 实现 Submit 与 Worker，按路径合并待写任务并调用 atomicfile::WriteText 落盘
//   - 提供 QueryResult、Flush、Stop 与 LastWriteMs，支持代数查询及同步等待刷盘
//   - 写盘成败后更新全局时间戳，并通过 docevents 与 NotificationBus 派发结果
// ============================================================================
#include "platform/SaveService.h"
#include "platform/AtomicFile.h"
#include "core/NotificationBus.h"
#include "Walnut/Core/Log.h"
#include <chrono>

// ----------------------------------------------------------------------------
// 内部状态与辅助函数
// ----------------------------------------------------------------------------
namespace
{
    // 使用原子时间戳记录最近一次成功落盘时刻，供外部无锁轮询
    std::atomic<long long> g_LastWriteMs{ 0 };
    // 将 DocumentKind 枚举映射为日志输出用的短名称
    const char* KindName(DocumentKind kind)
    {
        switch (kind)
        {
        case DocumentKind::Logic: return "Logic";
        case DocumentKind::Video: return "Video";
        case DocumentKind::Protocol: return "Protocol";
        case DocumentKind::Input: return "Input";
        case DocumentKind::Stream: return "Stream";
        case DocumentKind::Rbt: return "Rbt";
        default: return "Unknown";
        }
    }
}

long long SaveService::LastWriteMs()
{
    return g_LastWriteMs.load();
}

// ----------------------------------------------------------------------------
// 单例与生命周期管理
// ----------------------------------------------------------------------------
// 获取全局唯一的异步保存服务实例
SaveService& SaveService::Get()
{
    static SaveService service;
    return service;
}

// 析构时停止后台保存线程并确保队列安全退出
SaveService::~SaveService()
{
    Stop();
}

// ----------------------------------------------------------------------------
// 任务提交、查询与同步控制
// ----------------------------------------------------------------------------
// 提交异步保存任务并按路径合并覆盖未执行的旧任务，返回递增代数
uint64_t SaveService::Submit(DocumentKind kind, const std::string& path, std::string text)
{
    // 空路径或空文本直接忽略，返回 0 表示未入队
    if (path.empty() || text.empty())
        return 0;
    std::lock_guard<std::mutex> lock(m_Mutex);
    const uint64_t generation = ++m_NextGeneration;
    // 同一路径若仍在队列等待则就地替换为最新内容与代数，避免重复写盘
    for (auto& job : m_Jobs)
        if (job.path == path)
        {
            job.kind = kind;
            job.text = std::move(text);
            job.generation = generation;
            WL_TRACE_TAG("SAVE", "queue kind={} gen={} bytes={} path={}",
                KindName(kind), (unsigned long long)generation,
                (int)job.text.size(), path);
            m_Cv.notify_one();
            return generation;
        }
    m_Jobs.push_back({ kind, path, std::move(text), generation });
    WL_TRACE_TAG("SAVE", "queue kind={} gen={} bytes={} path={}",
        KindName(kind), (unsigned long long)generation,
        (int)m_Jobs.back().text.size(), path);
    // 工作线程按需惰性启动，在持有互斥锁期间创建以避免并发重复启动
    if (!m_Thread.joinable())
        m_Thread = std::thread([this] { Worker(); });
    m_Cv.notify_one();
    return generation;
}

// 非阻塞查询指定路径不低于目标代数的最近一次落盘结果
bool SaveService::QueryResult(const std::string& path, uint64_t generation,
    bool& success, std::string& error) const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    const auto it = m_Results.find(path);
    if (it == m_Results.end() || it->second.generation < generation)
        return false;
    success = it->second.success;
    error = it->second.error;
    return true;
}

// 阻塞等待所有已排队及正在执行的保存任务完成
void SaveService::Flush()
{
    std::unique_lock<std::mutex> lock(m_Mutex);
    if (!m_Thread.joinable())
        return;
    if (!m_Jobs.empty() || m_Active)
        WL_INFO_TAG("SAVE", "flush wait: {} job(s), active={}", (int)m_Jobs.size(), m_Active);
    m_Cv.wait(lock, [this] { return m_Jobs.empty() && !m_Active; });
    WL_INFO_TAG("SAVE", "flush done");
}

// 置位停止标志并等待后台工作线程安全退出
void SaveService::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Stop = true;
    }
    m_Cv.notify_all();
    if (m_Thread.joinable())
        m_Thread.join();
    // 线程 join 完成后复位停止标志，允许后续 Submit 重新拉起工作线程
    m_Stop = false;
    WL_INFO_TAG("SAVE", "worker stopped");
}

// ----------------------------------------------------------------------------
// 后台落盘工作线程
// ----------------------------------------------------------------------------
// 后台串行消费保存队列，执行原子写入并广播成功或失败事件
void SaveService::Worker()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Cv.wait(lock, [this] { return m_Stop || !m_Jobs.empty(); });
            // 收到停止信号后仍需将队列内剩余任务全部落盘再退出线程
            if (m_Stop && m_Jobs.empty())
                return;
            job = std::move(m_Jobs.front());
            m_Jobs.pop_front();
            m_Active = true;
        }

        std::string error;
        const auto started = std::chrono::steady_clock::now();
        // 在释放互斥锁后执行耗时磁盘原子写入，避免阻塞前端 Submit 提交
        const bool ok = atomicfile::WriteText(std::filesystem::u8path(job.path), job.text, &error);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        if (ok)
        {
            g_LastWriteMs.store(std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
            WL_INFO_TAG("SAVE", "done kind={} gen={} bytes={} ms={} path={}",
                KindName(job.kind), (unsigned long long)job.generation,
                (int)job.text.size(), (long long)elapsed, job.path);
            docevents::NotifySaved(job.kind, job.path);
        }
        else
        {
            WL_ERROR_TAG("SAVE", "failed kind={} gen={} ms={} path={} error={}",
                KindName(job.kind), (unsigned long long)job.generation,
                (long long)elapsed, job.path, error);
            NotificationBus::Get().Post(NotificationBus::Level::Error,
                "Save failed: " + job.path + ": " + error);
            docevents::NotifySaveFailed(job.kind, job.path, error);
        }

        {
            // 写盘结果入表与清除 m_Active 须在同一锁域内完成，随后唤醒 Flush
            std::lock_guard<std::mutex> lock(m_Mutex);
            Result& r = m_Results[job.path];
            r.generation = job.generation;
            r.success = ok;
            r.error = error;
            m_Active = false;
        }
        m_Cv.notify_all();
    }
}
