#pragma once
// ==========================================================================
// SaveService.h — 统一异步保存服务
// --------------------------------------------------------------------------
// 所有编辑器都通过 Submit 提交文本；小文件由调用方同步写，大文件（logic）
// 在这里后台写。写入统一走 AtomicFile，成功后发 DocumentChange。
// ==========================================================================
#include "..\core\DocumentEvent.h"
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

class SaveService
{
public:
    static SaveService& Get();
    ~SaveService();

    // 返回本次提交的 generation；0 = 未提交
    uint64_t Submit(DocumentKind kind, const std::string& path, std::string text);
    // 查询某次提交是否已经完成；generation 匹配最新结果即可
    bool QueryResult(const std::string& path, uint64_t generation,
        bool& success, std::string& error) const;
    void Flush();
    void Stop();
    // 最近一次成功写盘的时间（steady ms），用于 watcher 忽略自写事件
    static long long LastWriteMs();

private:
    SaveService() = default;
    SaveService(const SaveService&) = delete;
    SaveService& operator=(const SaveService&) = delete;
    void Worker();

    struct Job
    {
        DocumentKind kind = DocumentKind::Unknown;
        std::string  path;
        std::string  text;
        uint64_t     generation = 0;
    };
    struct Result
    {
        uint64_t    generation = 0;
        bool        success = false;
        std::string error;
    };
    mutable std::mutex m_Mutex;
    std::condition_variable m_Cv;
    std::deque<Job> m_Jobs;
    std::map<std::string, Result> m_Results;
    std::thread m_Thread;
    uint64_t m_NextGeneration = 0;
    bool m_Stop = false;
    bool m_Active = false;
};
