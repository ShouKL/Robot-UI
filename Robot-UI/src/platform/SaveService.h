// ============================================================================
// File   : Robot-UI/src/platform/SaveService.h
// Module : Platform / IO
// Brief  : 声明异步文档保存单例 SaveService 及其任务队列结构
// Details:
//   - 定义单例 SaveService，禁止拷贝并通过 Submit、QueryResult、Flush、Stop 控制保存
//   - 内部声明 Job 与 Result 结构体，以队列 m_Jobs 和映射 m_Results 追踪代数状态
//   - 持有互斥锁、条件变量与工作线程成员，配合 DocumentKind 与 LastWriteMs 调度
// ============================================================================
#pragma once

#include "document/DocumentEvent.h"
#include <condition_variable>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>

// 基于单工作线程的异步文档保存服务，支持同路径合并与结果代数追踪
class SaveService
{
public:

    // ----------------------------------------------------------------------------
    // 公共接口
    // ----------------------------------------------------------------------------
    static SaveService& Get();
    ~SaveService();

    // 异步提交保存请求并返回任务代数，路径或内容为空时返回 0
    uint64_t Submit(DocumentKind kind, const std::string& path, std::string text);
    // 查询指定路径是否已完成不低于 generation 的保存任务并输出状态
    bool QueryResult(const std::string& path, uint64_t generation,
        bool& success, std::string& error) const;
    // 阻塞当前线程直到所有已提交保存任务完成落盘
    void Flush();
    // 通知并等待后台工作线程结束，未完成任务会先写完再退出
    void Stop();
    static long long LastWriteMs();

// ----------------------------------------------------------------------------
// 内部任务数据结构与同步原语
// ----------------------------------------------------------------------------
private:
    SaveService() = default;
    SaveService(const SaveService&) = delete;
    SaveService& operator=(const SaveService&) = delete;
    void Worker();

    // 表示排队等待落盘的单个文档保存任务及其版本号
    struct Job
    {
        DocumentKind kind = DocumentKind::Unknown;
        std::string  path;
        std::string  text;
        uint64_t     generation = 0;
    };
    // 记录某路径最近一次落盘完成时的代数、成功标记与错误信息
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
