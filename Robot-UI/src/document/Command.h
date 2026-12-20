// ============================================================================
// File   : Robot-UI/src/document/Command.h
// Module : Document / Undo
// Brief  : 定义撤销重做命令接口、历史栈及常用命令实现
// Details:
//   - 定义 ICommand 接口，支持 Undo、Redo 及 TryMerge 合并
//   - 实现 CommandHistory 撤销重做栈，支持合并与 128 条上限裁剪
//   - 提供字符串快照命令 SnapshotCommand 与回调命令 LambdaCommand
// ============================================================================
#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <utility>

// ----------------------------------------------------------------------------
// 命令接口定义
// ----------------------------------------------------------------------------
// 抽象可撤销命令基类，规定撤销、重做与合并接口
class ICommand
{
public:
    virtual ~ICommand() = default;

    virtual void Undo() = 0;
    virtual void Redo() = 0;

    // 尝试将后续同类命令合并至当前命令以减少历史条目
    virtual bool TryMerge(const ICommand&  ) { return false; }
};

// ----------------------------------------------------------------------------
// 命令历史栈管理
// ----------------------------------------------------------------------------
// 维护撤销与重做双栈并控制历史记录上限
class CommandHistory
{
public:
    void Clear()
    {
        m_Undo.clear();
        m_Redo.clear();
    }

    // 压入新命令并尝试与栈顶合并，同时清空重做栈
    void Push(std::unique_ptr<ICommand> command)
    {
        if (!command)
            return;
        if (!m_Undo.empty() && m_Undo.back()->TryMerge(*command))
        {
            m_Redo.clear();
            return;
        }
        m_Undo.push_back(std::move(command));
        // 超出 m_Max 上限时从队列头部淘汰最旧历史记录
        while (m_Undo.size() > m_Max)
            m_Undo.pop_front();
        m_Redo.clear();
    }

    // 执行栈顶撤销操作并将命令移入重做栈
    bool Undo()
    {
        if (m_Undo.empty())
            return false;
        std::unique_ptr<ICommand> command = std::move(m_Undo.back());
        m_Undo.pop_back();
        command->Undo();
        m_Redo.push_back(std::move(command));
        return true;
    }

    // 执行栈顶重做操作并将命令移回撤销栈
    bool Redo()
    {
        if (m_Redo.empty())
            return false;
        std::unique_ptr<ICommand> command = std::move(m_Redo.back());
        m_Redo.pop_back();
        command->Redo();
        m_Undo.push_back(std::move(command));
        return true;
    }

    bool CanUndo() const { return !m_Undo.empty(); }
    bool CanRedo() const { return !m_Redo.empty(); }

private:
    size_t m_Max = 128;
    std::deque<std::unique_ptr<ICommand>> m_Undo;
    std::deque<std::unique_ptr<ICommand>> m_Redo;
};

// ----------------------------------------------------------------------------
// 通用命令实现
// ----------------------------------------------------------------------------
// 基于操作前后状态快照与回调实现的通用命令类
class SnapshotCommand : public ICommand{
public:
    using ApplyFn = std::function<void(const std::string&)>;

    SnapshotCommand(std::string before, std::string after, ApplyFn apply)
        : m_Before(std::move(before)), m_After(std::move(after)), m_Apply(std::move(apply))
    {
    }

    void Undo() override { if (m_Apply) m_Apply(m_Before); }
    void Redo() override { if (m_Apply) m_Apply(m_After); }

private:
    std::string m_Before;
    std::string m_After;
    ApplyFn m_Apply;
};

// 通过可调用对象封装自定义撤销与重做逻辑的命令类
class LambdaCommand : public ICommand
{
public:
    LambdaCommand(std::function<void()> undo, std::function<void()> redo)
        : m_Undo(std::move(undo)), m_Redo(std::move(redo))
    {
    }

    void Undo() override { if (m_Undo) m_Undo(); }
    void Redo() override { if (m_Redo) m_Redo(); }

private:
    std::function<void()> m_Undo;
    std::function<void()> m_Redo;
};
