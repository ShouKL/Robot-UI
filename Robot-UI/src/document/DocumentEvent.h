// ============================================================================
// File   : Robot-UI/src/document/DocumentEvent.h
// Module : Document / Event
// Brief  : 定义文档类型枚举及线程安全的保存结果事件队列
// Details:
//   - 定义 DocumentKind、DocumentChange 与 DocumentSaveFailure
//   - docevents 用互斥锁维护已保存队列及自增 generation
//   - 提供 NotifySaved、TakeSavedChange 及保存失败队列读写函数
// ============================================================================
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// ----------------------------------------------------------------------------
// 文档事件数据结构
// ----------------------------------------------------------------------------
// 标识参与保存事件通知的文档类型枚举
enum class DocumentKind
{
    Unknown,
    Logic,
    Video,
    Protocol,
    Input,
    Stream,
    Rbt
};

// 记录单次文档保存成功的类型、路径与递增代号
struct DocumentChange
{
    DocumentKind kind = DocumentKind::Unknown;
    std::string  path;
    uint64_t     generation = 0;
};

// 记录单次文档保存失败的类型、路径与错误信息
struct DocumentSaveFailure
{
    DocumentKind kind = DocumentKind::Unknown;
    std::string  path;
    std::string  error;
};

// ----------------------------------------------------------------------------
// 线程安全事件队列
// ----------------------------------------------------------------------------
// 提供跨线程文档保存成功与失败事件的发布和消费接口
namespace docevents
{
    // 使用函数内静态局部变量确保头文件内联单例安全初始化
    inline std::mutex& Registry_SaveMutex()
    {
        static std::mutex m;
        return m;
    }
    inline std::vector<DocumentChange>& Registry_Saves()
    {
        static std::vector<DocumentChange> q;
        return q;
    }
    inline uint64_t& Registry_Generation()
    {
        static uint64_t g = 0;
        return g;
    }
    // 加锁生成递增代号并将保存成功事件写入队列
    inline void NotifySaved(DocumentKind kind, const std::string& path)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveMutex());
        DocumentChange c;
        c.kind = kind;
        c.path = path;
        c.generation = ++Registry_Generation();
        Registry_Saves().push_back(std::move(c));
    }
    // 加锁从队首取出一条保存成功事件供主循环消费
    inline bool TakeSavedChange(DocumentChange& out)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveMutex());
        auto& q = Registry_Saves();
        if (q.empty())
            return false;
        out = std::move(q.front());
        q.erase(q.begin());
        return true;
    }
    // 加锁清空待消费的保存成功事件队列
    inline void ClearSavedChanges()
    {
        std::lock_guard<std::mutex> lock(Registry_SaveMutex());
        Registry_Saves().clear();
    }
    inline std::mutex& Registry_SaveFailMutex()
    {
        static std::mutex m;
        return m;
    }
    inline std::vector<DocumentSaveFailure>& Registry_SaveFailures()
    {
        static std::vector<DocumentSaveFailure> q;
        return q;
    }
    // 加锁记录一次文档保存失败事件及错误描述
    inline void NotifySaveFailed(DocumentKind kind, const std::string& path,
        const std::string& error)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveFailMutex());
        Registry_SaveFailures().push_back({ kind, path, error });
    }
    // 加锁从队首取出一条保存失败事件
    inline bool TakeSaveFailure(DocumentSaveFailure& out)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveFailMutex());
        auto& q = Registry_SaveFailures();
        if (q.empty())
            return false;
        out = std::move(q.front());
        q.erase(q.begin());
        return true;
    }

}
