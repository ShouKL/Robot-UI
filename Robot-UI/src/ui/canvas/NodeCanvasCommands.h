// ============================================================================
// File   : Robot-UI/src/ui/canvas/NodeCanvasCommands.h
// Module : UI / Canvas
// Brief  : 定义节点画布的快照撤销与节点位移 Undo/Redo 命令类
// Details:
//   - ModelSnapshotCommand 继承 ICommand，支持即时或延迟捕获画布状态快照
//   - NodeMove 结构体记录节点 ID 及其移动前后的 ImVec2 画布坐标
//   - MoveNodesCommand 基于 INodeCanvasModel 批量回退或重做节点位置变更
// ============================================================================
#pragma once

#include "document/Command.h"
#include "ui/canvas/NodeCanvasModel.h"

// 节点画布编辑撤销重做命令命名空间
namespace nodecanvas
{
    // ----------------------------------------------------------------------------
    // 画布快照命令
    // ----------------------------------------------------------------------------
    // 基于模型序列化快照实现画布编辑的通用撤销与重做命令
    class ModelSnapshotCommand : public ICommand
    {
    public:
        ModelSnapshotCommand(INodeCanvasModel* model, std::string before,
            std::string after = {}, bool lazyAfter = false)
            : m_Model(model), m_Before(std::move(before))
            , m_After(std::move(after)), m_LazyAfter(lazyAfter)
        {
        }
        // 恢复画布到编辑前的序列化状态快照
        void Undo() override
        {
            if (!m_Model) return;
            // 延迟模式下在首次撤销前捕获当前状态作为重做目标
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

    // ----------------------------------------------------------------------------
    // 节点移动命令
    // ----------------------------------------------------------------------------
    // 记录单个节点移动前后的画布坐标
    struct NodeMove
    {
        int id = 0;
        ImVec2 before{};
        ImVec2 after{};
    };

    // 批量撤销与重做多个节点的位置移动操作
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
        // 按目标状态批量更新画布中仍存在节点的坐标位置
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
