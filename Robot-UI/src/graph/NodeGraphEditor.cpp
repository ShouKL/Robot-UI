// ==========================================================================
// NodeGraphEditor.cpp — 公共画布/选择/坐标实现
// ==========================================================================
#include "NodeGraphEditor.h"

#include "../core/Clipboard.h"
#include "../core/PanelSupport.h"

#include <vector>
#include <cfloat>

namespace ed = ax::NodeEditor;

bool NodeGraphEditor::HasNode(int id) const
{
    return NodeExists(id);
}

void NodeGraphEditor::SelectAll()
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ForEachNodeId([](int id) { ed::SelectNode(ed::NodeId(id), true); });
    ForEachLinkEditorId([](int id) { ed::SelectLink(ed::LinkId(id), true); });
    ed::SetCurrentEditor(prev);
}

void NodeGraphEditor::ClearSelection()
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ed::ClearSelection();
    ed::SetCurrentEditor(prev);
    OnSelectionCleared();
}

void NodeGraphEditor::NavigateToContent()
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ed::NavigateToContent();
    ed::SetCurrentEditor(prev);
}


ImVec2 NodeGraphEditor::GetNodePosition(int id) const
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    const ImVec2 out = ed::GetNodePosition(ed::NodeId(id));
    ed::SetCurrentEditor(prev);
    return out;
}

void NodeGraphEditor::SetNodePosition(int id, ImVec2 pos)
{
    if (!NodeExists(id))
        return;
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ed::SetNodePosition(ed::NodeId(id), pos);
    ed::SetCurrentEditor(prev);
    OnNodePositionSet(id, pos);
}

void NodeGraphEditor::BeginMoveCapture()
{
    m_MoveBefore.clear();
    // 必须取 node editor 里的实际位置：Video 的 GetNodePosition 返回的是图数据坐标，
    // 拿它做基准会导致“拖了但数据没变”，保存后又被 tick 回位。
    ForEachNodeId([&](int id) {
        const ImVec2 p = m_Canvas.GetNodePosition(id);
        if (p.x == FLT_MAX || p.y == FLT_MAX)
            return;
        m_MoveBefore[id] = p;
    });
}

std::vector<nodecanvas::NodeMove> NodeGraphEditor::EndMoveCapture()
{
    std::vector<nodecanvas::NodeMove> moves;
    ForEachNodeId([&](int id) {
        auto it = m_MoveBefore.find(id);
        if (it == m_MoveBefore.end())
            return;
        const ImVec2 now = m_Canvas.GetNodePosition(id);
        if (now.x == FLT_MAX || now.y == FLT_MAX)
            return;
        if (now.x != it->second.x || now.y != it->second.y)
            moves.push_back({ id, it->second, now });
    });
    m_MoveBefore.clear();
    ApplyNodeMoves(moves);
    return moves;
}
// ==========================================================================
//  事务化历史
// ==========================================================================
void NodeGraphEditor::Transact(const std::function<void()>& fn)
{
    const std::string before = CaptureState();
    fn();
    const std::string after = CaptureState();
    if (after != before && m_HistorySink)
        m_HistorySink(std::make_unique<nodecanvas::ModelSnapshotCommand>(this, before, after));
}

void NodeGraphEditor::BeginEditScope()
{
    if (m_EditScopeOpen)
        return;
    m_EditScopeOpen = true;
    m_HistoryPushedInScope = false;
    m_EditScopeBefore = CaptureState();
}

void NodeGraphEditor::CommitEditScope()
{
    if (!m_EditScopeOpen)
        return;
    m_EditScopeOpen = false;
    if (m_HistoryPushedInScope)
    {
        m_HistoryPushedInScope = false;
        m_EditScopeBefore.clear();
        return;
    }
    const std::string after = CaptureState();
    if (after != m_EditScopeBefore && m_HistorySink)
        m_HistorySink(std::make_unique<nodecanvas::ModelSnapshotCommand>(this, m_EditScopeBefore, after));
    m_EditScopeBefore.clear();
}

void NodeGraphEditor::NotifyHistoryPushed()
{
    if (m_EditScopeOpen)
        m_HistoryPushedInScope = true;
}

void NodeGraphEditor::TickEditScope(bool interacting)
{
    if (interacting)
        BeginEditScope();
    else
        CommitEditScope();
}
// ==========================================================================
//  统一剪贴板
// ==========================================================================
void NodeGraphEditor::HandleClipboard(const std::string& path)
{
    filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None;
    std::string reqText;
    filepanel::TakeClipboard(path, req, reqText);
    if (req == filepanel::ClipboardRequest::None)
        return;
    if (IsReadOnly())
    {
        filepanel::SetClipboardResult(false, "Read-only while running");
        return;
    }

    const bool copy = req == filepanel::ClipboardRequest::Copy ||
                      req == filepanel::ClipboardRequest::Cut;
    const bool cut = req == filepanel::ClipboardRequest::Cut;
    const bool paste = req == filepanel::ClipboardRequest::Paste;

    if (copy)
    {
        const std::string text = SerializeSelection();
        if (text.empty())
        {
            filepanel::SetClipboardResult(false, "Nothing selected");
            return;
        }
        m_ClipboardText = text;
        clipboard::Set(m_ClipboardText);
        filepanel::SetClipboardResult(true, cut ? "Cut nodes" : "Copied nodes");
        if (cut)
            Transact([this] { CutSelection(); });
    }
    else if (paste)
    {
        const std::string text = reqText.empty() ? m_ClipboardText : reqText;
        bool ok = false;
        if (!text.empty())
            Transact([&] { ok = PasteSelection(text); });
        if (!ok && !m_ClipboardText.empty() && m_ClipboardText != text)
            Transact([&] { ok = PasteSelection(m_ClipboardText); });
        if (!text.empty() || !m_ClipboardText.empty())
            filepanel::SetClipboardResult(ok, ok ? "Pasted nodes"
                : "Clipboard does not contain nodes");
    }
}
// ==========================================================================
//  统一删除
// ==========================================================================
void NodeGraphEditor::HandleDeletes()
{
    std::vector<int> nodes;
    std::vector<uint64_t> links;

    if (ed::BeginDelete())
    {
        ed::NodeId nodeId = 0;
        while (ed::QueryDeletedNode(&nodeId))
            if (ed::AcceptDeletedItem())
                nodes.push_back((int)nodeId.Get());

        ed::LinkId linkId = 0;
        while (ed::QueryDeletedLink(&linkId))
            if (ed::AcceptDeletedItem())
                links.push_back((uint64_t)linkId.Get());
    }
    ed::EndDelete();

    if (nodes.empty() && links.empty())
        return;
    if (IsReadOnly())
        return;

    Transact([&] {
        for (uint64_t id : links)
            RemoveLinkById(id);
        for (int id : nodes)
            RemoveNode(id);
    });
}
