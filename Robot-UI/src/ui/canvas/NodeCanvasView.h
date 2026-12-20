// ============================================================================
// File   : Robot-UI/src/ui/canvas/NodeCanvasView.h
// Module : UI / Canvas
// Brief  : 封装节点编辑器上下文 Canvas 与延迟坐标缓存 PendingPositions
// Details:
//   - PendingPositions 用哈希表缓存待提交节点的 ImVec2 坐标并按需应用
//   - Canvas 管理 EditorContext 创建销毁及鼠标拖拽、框选、平移键位配置
//   - 提供 Begin/End、ScreenToCanvas 及节点位置读写等上下文安全封装
// ============================================================================
#pragma once

#include <unordered_map>
#include "imgui.h"
#include "imgui_node_editor.h"

namespace nodecanvas
{
    // ----------------------------------------------------------------------------
    // 待应用节点坐标缓存
    // ----------------------------------------------------------------------------
    // 暂存待施加到 NodeEditor 节点上的初始画布坐标映射
    class PendingPositions
    {
    public:
        void Set(int id, ImVec2 pos) { m_Positions[id] = pos; }

        // 若存在指定节点的待应用坐标则写入 NodeEditor 并返回是否命中
        bool Apply(int id)
        {
            auto it = m_Positions.find(id);
            if (it == m_Positions.end())
                return false;
            ax::NodeEditor::SetNodePosition(
                ax::NodeEditor::NodeId(id), it->second);
            return true;
        }

        void Erase(int id) { m_Positions.erase(id); }
        bool Empty() const { return m_Positions.empty(); }
        void Clear() { m_Positions.clear(); }

    private:
        std::unordered_map<int, ImVec2> m_Positions;
    };

    // ----------------------------------------------------------------------------
    // NodeEditor 画布封装
    // ----------------------------------------------------------------------------
    // 管理 ax::NodeEditor 上下文生命周期及多画布隔离切换
    class Canvas
    {
    public:
        Canvas()
        {
            ax::NodeEditor::Config cfg;
            // 禁用内置 SettingsFile 持久化，并指定右拖左选与中键导航按键
            cfg.SettingsFile = nullptr;
            cfg.DragButtonIndex = ImGuiMouseButton_Right;
            cfg.SelectButtonIndex = ImGuiMouseButton_Left;
            cfg.NavigateButtonIndex = ImGuiMouseButton_Middle;
            m_Editor = ax::NodeEditor::CreateEditor(&cfg);
        }

        ~Canvas()
        {
            if (m_Editor)
                ax::NodeEditor::DestroyEditor(m_Editor);
        }

        Canvas(const Canvas&) = delete;
        Canvas& operator=(const Canvas&) = delete;

        // 激活当前编辑器上下文并开启本帧节点画布绘制作用域
        void Begin(const char* id)
        {
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            ax::NodeEditor::Begin(id);
        }

        void End()
        {
            ax::NodeEditor::End();
        }

        void Release() { ax::NodeEditor::SetCurrentEditor(nullptr); }
        void Activate() { ax::NodeEditor::SetCurrentEditor(m_Editor); }

        ax::NodeEditor::EditorContext* Context() const { return m_Editor; }

        // ----------------------------------------------------------------------------
        // 上下文安全的画布查询与修改
        // ----------------------------------------------------------------------------
        // 将屏幕坐标转换为画布坐标，调用期间临时切换并恢复全局编辑器上下文
        ImVec2 ScreenToCanvas(const ImVec2& p) const
        {
            // 保存并恢复 prev 上下文，防止跨画布查询污染外部活动编辑器状态
            ax::NodeEditor::EditorContext* prev = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            const ImVec2 out = ax::NodeEditor::ScreenToCanvas(p);
            ax::NodeEditor::SetCurrentEditor(prev);
            return out;
        }
        // 在临时切换编辑器上下文后读取指定节点的当前画布坐标
        ImVec2 GetNodePosition(int id) const
        {
            ax::NodeEditor::EditorContext* prev = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            const ImVec2 out = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(id));
            ax::NodeEditor::SetCurrentEditor(prev);
            return out;
        }
        // 在临时切换编辑器上下文后设置指定节点的画布坐标
        void SetNodePosition(int id, ImVec2 p)
        {
            ax::NodeEditor::EditorContext* prev = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            ax::NodeEditor::SetNodePosition(ax::NodeEditor::NodeId(id), p);
            ax::NodeEditor::SetCurrentEditor(prev);
        }
        PendingPositions& Pending() { return m_Pending; }

    private:
        ax::NodeEditor::EditorContext* m_Editor = nullptr;
        PendingPositions m_Pending;
    };
}
