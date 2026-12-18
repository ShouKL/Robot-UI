// ==========================================================================
// SaveService.cpp — 统一异步保存
// ==========================================================================
#include "SaveService.h"
#include "AtomicFile.h"
#include "../core/NotificationBus.h"
#include "Walnut/Core/Log.h"
#include <chrono>

namespace
{
    std::atomic<long long> g_LastWriteMs{ 0 };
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

SaveService& SaveService::Get()
{
    static SaveService service;
    return service;
}

SaveService::~SaveService()
{
    Stop();
}

uint64_t SaveService::Submit(DocumentKind kind, const std::string& path, std::string text)
{
    if (path.empty() || text.empty())
        return 0;
    std::lock_guard<std::mutex> lock(m_Mutex);
    const uint64_t generation = ++m_NextGeneration;
    // 同一文件只保留最后一次内容，避免连续编辑堆积写盘任务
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
    if (!m_Thread.joinable())
        m_Thread = std::thread([this] { Worker(); });
    m_Cv.notify_one();
    return generation;
}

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

void SaveService::Stop()
{
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Stop = true;
    }
    m_Cv.notify_all();
    if (m_Thread.joinable())
        m_Thread.join();
    m_Stop = false;
    WL_INFO_TAG("SAVE", "worker stopped");
}

void SaveService::Worker()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_Mutex);
            m_Cv.wait(lock, [this] { return m_Stop || !m_Jobs.empty(); });
            if (m_Stop && m_Jobs.empty())
                return;
            job = std::move(m_Jobs.front());
            m_Jobs.pop_front();
            m_Active = true;
        }

        std::string error;
        const auto started = std::chrono::steady_clock::now();
        const bool ok = atomicfile::WriteText(std::filesystem::u8path(job.path), job.text, &error);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started).count();
        if (ok)
        {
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
