#pragma once
// ==========================================================================
// Command.h — 撤销/重做命令接口
// --------------------------------------------------------------------------
// 专业编辑器的撤销栈存“操作”，而不是每帧/每次编辑的完整文档快照。
// 复杂操作（导入、批量替换）仍可用 SnapshotCommand 作为兜底。
// ==========================================================================
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <utility>

class ICommand
{
public:
    virtual ~ICommand() = default;

    virtual void Undo() = 0;
    virtual void Redo() = 0;

    // 连续操作合并：拖动 100 帧、连续输入，只保留一条命令。
    // 返回 true 表示 other 已被吸收，调用方不应再入栈。
    virtual bool TryMerge(const ICommand& /*other*/) { return false; }
};

class CommandHistory
{
public:
    void Clear()
    {
        m_Undo.clear();
        m_Redo.clear();
    }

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
        while (m_Undo.size() > m_Max)
            m_Undo.pop_front();
        m_Redo.clear();
    }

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

// 复杂/不可逆操作的兜底：保存操作前后的完整文档文本。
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

// 轻量命令：用两个闭包表达 Undo/Redo，适合坐标、选择等简单状态。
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
