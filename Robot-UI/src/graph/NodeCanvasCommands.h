#pragma once
// ==========================================================================
// NodeCanvasCommands.h — 两种节点图共用的基础命令
// ==========================================================================
#include "../core/Command.h"
#include "NodeCanvasModel.h"

namespace nodecanvas
{
    class ModelSnapshotCommand : public ICommand
    {
    public:
        ModelSnapshotCommand(INodeCanvasModel* model, std::string before,
            std::string after = {}, bool lazyAfter = false)
            : m_Model(model), m_Before(std::move(before))
            , m_After(std::move(after)), m_LazyAfter(lazyAfter)
        {
        }
        void Undo() override
        {
            if (!m_Model) return;
            if (m_LazyAfter)
                m_After = m_Model->CaptureState();
            m_Model->RestoreState(m_Before);
        }
        void Redo() override { if (m_Model) m_Model->RestoreState(m_After); }

    private:
        INodeCanvasModel* m_Model = nullptr;
        std::string m_Before, m_After;
        bool m_LazyAfter = false;
    };

    struct NodeMove
    {
        int id = 0;
        ImVec2 before{};
        ImVec2 after{};
    };

    class MoveNodesCommand : public ICommand
    {
    public:
        MoveNodesCommand(INodeCanvasModel* model, std::vector<NodeMove> moves)
            : m_Model(model), m_Moves(std::move(moves))
        {
        }

        void Undo() override { Apply(true); }
        void Redo() override { Apply(false); }

    private:
        void Apply(bool before)
        {
            if (!m_Model) return;
            for (const auto& m : m_Moves)
                if (m_Model->HasNode(m.id))
                    m_Model->SetNodePosition(m.id, before ? m.before : m.after);
        }

        INodeCanvasModel* m_Model = nullptr;
        std::vector<NodeMove> m_Moves;
    };
}
