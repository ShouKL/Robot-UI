// ============================================================================
// File   : Robot-UI/src/document/DocumentSession.h
// Module : Document / Session
// Brief  : 定义文档编辑会话 DocumentSession 与面板基类 FileEditorBase
// Details:
//   - DocumentSession 跟踪文本基线、脏状态、时间戳与撤销历史
//   - 通过 SaveService 异步提交保存并轮询结果，处理保存中编辑
//   - FileEditorBase 继承 IFilePanel，封装窗口状态与关闭清理
// ============================================================================
#pragma once

#include "document/EditorSupport.h"
#include "document/Command.h"
#include "platform/SaveService.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

// 管理文档基准文本、脏状态、异步保存代次、文件时间戳与命令历史
class DocumentSession
{
public:

    // ----------------------------------------------------------------------------
    // 文本归一化与会话状态生命周期
    // ----------------------------------------------------------------------------
    // 剥离文本末尾的换行与回车符以统一脏状态比较基准
    static std::string Normalize(std::string text)
    {
        while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        return text;
    }

    // 打开新路径时重置会话状态、命令历史与磁盘时间戳
    void Open(const std::string& path)
    {
        m_Path = path;
        m_History.Clear();
        m_Baseline.clear();
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_PendingInvalidated = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    // 载入文件内容后更新基准文本、清空挂起状态并刷新时间戳
    void Loaded(const std::string& text)
    {
        m_Baseline = Normalize(text);
        m_LastSeen = m_Baseline;
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_PendingInvalidated = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    // 记录当前编辑文本并判断是否首次变脏或存在在途保存
    bool Edited(const std::string& current)
    {
        m_LastSeen = Normalize(current);
        const bool wasDirty = m_Dirty;
        m_Dirty = m_LastSeen != m_Baseline;
        // 当已变脏且属于首次变脏或存在挂起保存时返回 true
        return m_Dirty && (!wasDirty || m_Pending);
    }

    // ----------------------------------------------------------------------------
    // 异步保存与外部变更检测
    // ----------------------------------------------------------------------------
    // 提交异步保存请求并记录已提交文本与生成代次号
    uint64_t Save(DocumentKind kind, const std::string& text)
    {
        const uint64_t gen = SaveService::Get().Submit(kind, m_Path, text);
        if (gen == 0)
            return 0;
        m_Submitted = Normalize(text);
        m_Generation = gen;
        m_Pending = true;
        m_PendingInvalidated = false;
        return gen;
    }

    // 轮询在途保存结果并在成功后按失效标记更新基准与脏状态
    bool Poll(bool& ok, std::string& error)
    {
        if (!m_Pending)
            return false;
        bool success = false;
        std::string err;
        if (!SaveService::Get().QueryResult(m_Path, m_Generation, success, err))
            return false;
        const bool invalidated = m_PendingInvalidated;
        m_Pending = false;
        m_PendingInvalidated = false;
        m_Generation = 0;
        ok = success;
        error = std::move(err);
        if (success)
        {
            filepanel::RefreshStamp(m_Path, m_Stamp);
            // 若在途期间被标脏则保留脏状态而不以旧提交覆盖基准
            if (!invalidated)
            {
                m_Baseline = m_Submitted;
                m_Dirty = Normalize(m_LastSeen) != m_Baseline;
            }
            else
            {
                m_Dirty = true;
            }
        }
        else
            m_Dirty = true;
        return true;
    }

    // 外部重载文档后重置基准文本、撤销历史与在途保存状态
    void ExternalLoaded(const std::string& text)
    {
        m_Baseline = Normalize(text);
        m_History.Clear();
        m_Submitted.clear();
        m_Dirty = false;
        m_Pending = false;
        m_PendingInvalidated = false;
        m_Generation = 0;
        filepanel::RefreshStamp(m_Path, m_Stamp);
    }

    bool Dirty() const { return m_Dirty; }
    // 强制标记文档为脏并在存在在途保存时置位失效标记
    void MarkDirty()
    {
        if (m_Pending)
            m_PendingInvalidated = true;
        m_Dirty = true;
    }
    bool Saving() const { return m_Pending; }
    const std::string& Baseline() const { return m_Baseline; }
    const std::string& Path() const { return m_Path; }
    // 仅在无在途保存时检查磁盘文件修改时间是否发生外部变化
    bool ExternalChanged() { return !m_Pending && filepanel::StampChanged(m_Path, m_Stamp); }

    bool CanUndoHistory() const { return m_History.CanUndo(); }
    bool CanRedoHistory() const { return m_History.CanRedo(); }

    // ----------------------------------------------------------------------------
    // 命令历史撤销与重做
    // ----------------------------------------------------------------------------
    // 执行命令栈撤销并输出命令模式标记，不修改文本缓冲区
    bool Undo(const std::string&  , std::string& out, bool& command)
    {
        if (!m_History.Undo())
            return false;
        out.clear();
        command = true;
        return true;
    }
    // 执行命令栈重做并输出命令模式标记，不修改文本缓冲区
    bool Redo(const std::string&  , std::string& out, bool& command)
    {
        if (!m_History.Redo())
            return false;
        out.clear();
        command = true;
        return true;
    }
    void PushCommand(std::unique_ptr<ICommand> command) { m_History.Push(std::move(command)); }
    void ClearHistory() { m_History.Clear(); }

// ----------------------------------------------------------------------------
// 会话状态与命令历史成员
// ----------------------------------------------------------------------------
private:
    std::string m_Path;
    std::string m_Baseline;
    std::string m_Submitted;
    std::string m_LastSeen;
    bool        m_Dirty = false;
    bool        m_Pending = false;
    bool        m_PendingInvalidated = false;
    uint64_t    m_Generation = 0;
    std::filesystem::file_time_type m_Stamp{};
    CommandHistory m_History;
};

// ----------------------------------------------------------------------------
// 面板编辑器基类
// ----------------------------------------------------------------------------
// 实现 IFilePanel 通用状态接口并自动管理自动保存与焦点注销
class FileEditorBase : public IFilePanel
{
public:
    // 析构时注销自动保存任务并从全局焦点注册表移除自身
    ~FileEditorBase() override
    {
        filepanel::CancelAutoSaveFor(this);
        filepanel::Forget(this);
    }

    bool        IsOpen() const override { return m_Open; }
    void        SetOpen(bool open) override { m_Open = open; }
    void        SetShowYaml(bool v) override { m_ShowYaml = v; }
    void        Focus() override { m_Open = true; m_Window.RequestFocus(); }
    void        RequestDock() override { m_Window.RequestDock(); }
    std::string PanelPath() const override { return m_Path; }
    const std::string& Path() const { return m_Path; }
    bool        IsDirty() const override { return m_Session.Dirty(); }
    bool        CanUndo() const override { return m_Session.CanUndoHistory(); }
    bool        CanRedo() const override { return m_Session.CanRedoHistory(); }
    // 关闭面板前取消自动保存、清除焦点引用并隐藏窗口
    void        Close() override
    {
        filepanel::CancelAutoSaveFor(this);
        filepanel::Forget(this);
        m_Open = false;
    }

protected:
    std::string             m_Path;
    bool                    m_Open = false;
    bool                    m_ShowYaml = false;
    filepanel::Status       m_Status;
    filepanel::WindowChrome m_Window;
    DocumentSession         m_Session;
};
