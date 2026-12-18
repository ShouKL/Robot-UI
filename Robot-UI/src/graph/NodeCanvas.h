#pragma once
// ==========================================================================
// NodeCanvas.h — 两个节点图共用的画布生命周期工具
// --------------------------------------------------------------------------
// 统一的 node editor 配置、生命周期、坐标与“节点注册前位置排队”。
// 目标是让 Logic / Video 不再各自维护一套画布输入与坐标逻辑。
// ==========================================================================
#include <unordered_map>
#include "imgui.h"
#include "imgui_node_editor.h"

namespace nodecanvas
{
    class PendingPositions
    {
    public:
        void Set(int id, ImVec2 pos) { m_Positions[id] = pos; }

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

    // 统一的 node editor 生命周期/坐标入口：Logic 和 Video 都使用同一套配置。
    class Canvas
    {
    public:
        Canvas()
        {
            ax::NodeEditor::Config cfg;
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
        ImVec2 ScreenToCanvas(const ImVec2& p) const
        {
            ax::NodeEditor::EditorContext* prev = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            const ImVec2 out = ax::NodeEditor::ScreenToCanvas(p);
            ax::NodeEditor::SetCurrentEditor(prev);
            return out;
        }
        ImVec2 GetNodePosition(int id) const
        {
            ax::NodeEditor::EditorContext* prev = ax::NodeEditor::GetCurrentEditor();
            ax::NodeEditor::SetCurrentEditor(m_Editor);
            const ImVec2 out = ax::NodeEditor::GetNodePosition(ax::NodeEditor::NodeId(id));
            ax::NodeEditor::SetCurrentEditor(prev);
            return out;
        }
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
