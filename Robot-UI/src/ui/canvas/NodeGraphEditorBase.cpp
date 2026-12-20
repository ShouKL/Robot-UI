// ============================================================================
// File   : Robot-UI/src/ui/canvas/NodeGraphEditorBase.cpp
// Module : UI / Canvas
// Brief  : 实现 NodeGraphEditor 基类的画布交互、编辑事务、剪贴板与删除逻辑
// Details:
//   - 实现 SelectAll、ClearSelection、NavigateToContent 及节点位置存取
//   - BeginMoveCapture 与 Transact/CommitEditScope 捕获位移并提交历史记录
//   - HandleClipboard 与 HandleDeletes 处理只读校验、剪切复制粘贴及图元删除
// ============================================================================
#include "ui/canvas/NodeGraphEditorBase.h"

#include "core/ClipboardService.h"
#include "document/EditorSupport.h"

#include <vector>
#include <cfloat>

namespace ed = ax::NodeEditor;

bool NodeGraphEditor::HasNode(int id) const
{
    return NodeExists(id);
}

// ----------------------------------------------------------------------------
// 画布选择与视图控制
// ----------------------------------------------------------------------------
// 在临时激活当前画布上下文后选中全部节点与连线
void NodeGraphEditor::SelectAll()
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ForEachNodeId([](int id) { ed::SelectNode(ed::NodeId(id), true); });
    ForEachLinkEditorId([](int id) { ed::SelectLink(ed::LinkId(id), true); });
    ed::SetCurrentEditor(prev);
}

// 清空 NodeEditor 选区并触发子类选区清空回调
void NodeGraphEditor::ClearSelection()
{
    ed::EditorContext* prev = ed::GetCurrentEditor();
    ed::SetCurrentEditor(m_Canvas.Context());
    ed::ClearSelection();
    ed::SetCurrentEditor(prev);
    OnSelectionCleared();
}

// 在临时激活当前画布上下文后将视图缩放平移至内容区域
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

// 更新已存在节点的画布坐标并通知子类同步模型位置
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

// ----------------------------------------------------------------------------
// 节点拖拽位移捕获
// ----------------------------------------------------------------------------
// 记录拖拽开始前各有效节点的画布坐标快照
void NodeGraphEditor::BeginMoveCapture()
{
    m_MoveBefore.clear();
    ForEachNodeId([&](int id) {
        const ImVec2 p = m_Canvas.GetNodePosition(id);
        // 跳过坐标为 FLT_MAX 的未布局节点，避免误记录无效位移
        if (p.x == FLT_MAX || p.y == FLT_MAX)
            return;
        m_MoveBefore[id] = p;
    });
}

// 对比拖拽前后坐标生成移动列表并交由子类应用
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

// ----------------------------------------------------------------------------
// 事务与交互编辑作用域
// ----------------------------------------------------------------------------
// 将回调封装为前后状态快照对比事务，有变更时提交撤销命令
void NodeGraphEditor::Transact(const std::function<void()>& fn)
{
    const std::string before = CaptureState();
    fn();
    const std::string after = CaptureState();
    if (after != before && m_HistorySink)
        m_HistorySink(std::make_unique<nodecanvas::ModelSnapshotCommand>(this, before, after));
}

// 开启连续交互编辑作用域并缓存初始状态快照
void NodeGraphEditor::BeginEditScope()
{
    if (m_EditScopeOpen)
        return;
    m_EditScopeOpen = true;
    m_HistoryPushedInScope = false;
    m_EditScopeBefore = CaptureState();
}

// 结束交互编辑作用域，未产生子命令时按状态差补交撤销快照
void NodeGraphEditor::CommitEditScope()
{
    if (!m_EditScopeOpen)
        return;
    m_EditScopeOpen = false;
    // 作用域内已显式推送历史时直接放弃外层快照，防止重复入栈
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

// 标记当前开放的编辑作用域内已由内部操作提交过历史记录
void NodeGraphEditor::NotifyHistoryPushed()
{
    if (m_EditScopeOpen)
        m_HistoryPushedInScope = true;
}

// 按逐帧交互状态自动开启或提交连续编辑作用域
void NodeGraphEditor::TickEditScope(bool interacting)
{
    if (interacting)
        BeginEditScope();
    else
        CommitEditScope();
}

// ----------------------------------------------------------------------------
// 剪贴板与删除交互处理
// ----------------------------------------------------------------------------
// 轮询并执行面板剪贴板复制、剪切与粘贴请求，受只读状态保护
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
        // 同时写入内部缓冲 m_ClipboardText 与系统剪贴板作为回退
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
        // 外部剪贴板文本粘贴失败时回退尝试内部缓存 m_ClipboardText
        if (!ok && !m_ClipboardText.empty() && m_ClipboardText != text)
            Transact([&] { ok = PasteSelection(m_ClipboardText); });
        if (!text.empty() || !m_ClipboardText.empty())
            filepanel::SetClipboardResult(ok, ok ? "Pasted nodes"
                : "Clipboard does not contain nodes");
    }
}
// 收集 NodeEditor 待删除节点与连线并在事务中先删线后删点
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
    // 先调用 EndDelete 平衡 BeginDelete 状态，再判断空集或只读返回
    ed::EndDelete();

    if (nodes.empty() && links.empty())
        return;
    if (IsReadOnly())
        return;

    Transact([&] {
        // 先移除连线再移除节点，避免删除节点时关联状态处理异常
        for (uint64_t id : links)
            RemoveLinkById(id);
        for (int id : nodes)
            RemoveNode(id);
    });
}
