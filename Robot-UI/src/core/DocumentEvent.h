#pragma once
// ==========================================================================
// DocumentEvent.h — 文档保存事件的公共类型
// --------------------------------------------------------------------------
// 编辑器保存成功后只发事件；宿主（app）负责按 kind 决定怎么重载。
// 放在 core/ 是为了让 io/SaveService 与 editor/FilePanel 都向下依赖它，
// 而不是 io 反过来包含 editor。
// ==========================================================================
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// 保存事件的“作用域”。宿主只根据这个枚举决定怎么应用，不再靠一堆全局 bool。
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

struct DocumentChange
{
    DocumentKind kind = DocumentKind::Unknown;
    std::string  path;
    uint64_t     generation = 0;
};

struct DocumentSaveFailure
{
    DocumentKind kind = DocumentKind::Unknown;
    std::string  path;
    std::string  error;
};

// ==========================================================================
// 保存事件总线 —— 生产者：io/SaveService；消费者：app（每帧 Drain）
// ==========================================================================
namespace docevents
{
    // 编辑器保存成功后只负责发事件（Notify*）；宿主每帧 Take* 取走并应用。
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
    inline void NotifySaved(DocumentKind kind, const std::string& path)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveMutex());
        DocumentChange c;
        c.kind = kind;
        c.path = path;
        c.generation = ++Registry_Generation();
        Registry_Saves().push_back(std::move(c));
    }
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
    inline void NotifySaveFailed(DocumentKind kind, const std::string& path,
        const std::string& error)
    {
        std::lock_guard<std::mutex> lock(Registry_SaveFailMutex());
        Registry_SaveFailures().push_back({ kind, path, error });
    }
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

} // namespace docevents
