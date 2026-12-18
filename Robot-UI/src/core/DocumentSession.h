#pragma once
// ==========================================================================
// DocumentSession.h — 编辑器文档状态唯一实现
// --------------------------------------------------------------------------
// baseline / dirty / saving / 外部重载规则只在这里维护。
// 编辑器只负责：SerializeCurrent / Load / Draw。
// 撤销栈复用 core/Command.h 的 CommandHistory（合并/上限只有一份实现）。
// ==========================================================================
#include "PanelSupport.h"
#include "Command.h"
#include "..\io\SaveService.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

class DocumentSession
{
public:
    static std::string Normalize(std::string text)
    {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        return text;
    }

    void Open(const std::string& path)
    {
        m_Path = path;
        m_History.Clear();
        m_Baseline.clear();
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    void Loaded(const std::string& text)
    {
        m_Baseline = Normalize(text);
        m_LastSeen = m_Baseline;
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    // 编辑器每帧交当前序列化结果；返回“刚刚变成脏”（用于排一次防抖）
    bool Edited(const std::string& current)
    {
        m_LastSeen = Normalize(current);
        const bool wasDirty = m_Dirty;
        m_Dirty = m_LastSeen != m_Baseline;
        return m_Dirty && (!wasDirty || m_Pending);
    }

    uint64_t Save(DocumentKind kind, const std::string& text)
    {
        const uint64_t gen = SaveService::Get().Submit(kind, m_Path, text);
        if (gen == 0)
            return 0;
        m_Submitted = Normalize(text);
        m_Generation = gen;
        m_Pending = true;
        return gen;
    }

    // 保存完成返回 true；ok/error 为结果
    bool Poll(bool& ok, std::string& error)
    {
        if (!m_Pending)
            return false;
        bool success = false;
        std::string err;
        if (!SaveService::Get().QueryResult(m_Path, m_Generation, success, err))
            return false;
        m_Pending = false;
        m_Generation = 0;
        ok = success;
        error = std::move(err);
        if (success)
        {
            m_Baseline = m_Submitted;
            m_Dirty = Normalize(m_LastSeen) != m_Baseline;
            filepanel::RefreshStamp(m_Path, m_Stamp);
        }
        else
            m_Dirty = true;
        return true;
    }

    void ExternalLoaded(const std::string& text)
    {
        m_Baseline = Normalize(text);
        m_History.Clear();
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    bool Dirty() const { return m_Dirty; }
    void MarkDirty()
    {
        // 撤销/重做或新编辑后，旧的异步保存结果不能再推进 baseline
        m_Pending = false;
        m_Generation = 0;
        m_Dirty = true;
    }
    bool Saving() const { return m_Pending; }
    const std::string& Baseline() const { return m_Baseline; }
    const std::string& Path() const { return m_Path; }
    bool ExternalChanged() { return !m_Pending && filepanel::StampChanged(m_Path, m_Stamp); }

    // ---- 撤销/重做：命令自己修改模型，out/command 仅为兼容编辑器侧旧签名 ----
    bool CanUndoHistory() const { return m_History.CanUndo(); }
    bool CanRedoHistory() const { return m_History.CanRedo(); }
    bool Undo(const std::string& /*current*/, std::string& out, bool& command)
    {
        if (!m_History.Undo())
            return false;
        out.clear();
        command = true;
        return true;
    }
    bool Redo(const std::string& /*current*/, std::string& out, bool& command)
    {
        if (!m_History.Redo())
            return false;
        out.clear();
        command = true;
        return true;
    }
    void PushCommand(std::unique_ptr<ICommand> command) { m_History.Push(std::move(command)); }
    void ClearHistory() { m_History.Clear(); }

private:
    std::string m_Path;
    std::string m_Baseline;
    std::string m_Submitted;
    std::string m_LastSeen;
    bool        m_Dirty = false;
    bool        m_Pending = false;
    uint64_t    m_Generation = 0;
    std::filesystem::file_time_type m_Stamp{};
    CommandHistory m_History;
};
