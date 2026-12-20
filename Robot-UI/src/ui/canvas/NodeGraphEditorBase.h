// ============================================================================
// File   : Robot-UI/src/ui/canvas/NodeGraphEditorBase.h
// Module : UI / Canvas
// Brief  : 声明继承 INodeCanvasModel 的节点图编辑器基类 NodeGraphEditor
// Details:
//   - 持有 nodecanvas::Canvas 与 HistorySink，提供编辑作用域及事务封装
//   - 声明剪贴板序列化、粘贴、剪切及节点与连线删除的纯虚扩展钩子
//   - 通过 NodeExists、ForEachNodeId 等保护虚函数向子类解耦图数据存储
// ============================================================================
#pragma once

#include "ui/canvas/NodeCanvasView.h"
#include "ui/canvas/NodeCanvasModel.h"
#include "ui/canvas/NodeCanvasCommands.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include <functional>

// 节点图编辑器通用基类，封装画布操作、事务历史、剪贴板与删除骨架
class NodeGraphEditor : public nodecanvas::INodeCanvasModel
{
public:

    // ----------------------------------------------------------------------------
    // 画布访问与模型接口实现
    // ----------------------------------------------------------------------------
    nodecanvas::Canvas& GetCanvas() { return m_Canvas; }
    const nodecanvas::Canvas& GetCanvas() const { return m_Canvas; }
    ax::NodeEditor::EditorContext* GetEditorContext() const { return m_Canvas.Context(); }

    bool HasNode(int id) const override;
    void SelectAll() override;
    void ClearSelection() override;
    void NavigateToContent() override;
    ImVec2 GetNodePosition(int id) const override;
    void SetNodePosition(int id, ImVec2 pos) override;

    // ----------------------------------------------------------------------------
    // 拖拽位移与撤销事务接口
    // ----------------------------------------------------------------------------
    // 开始捕获节点拖拽前的初始位置，需与 EndMoveCapture 成对调用
    void BeginMoveCapture();
    std::vector<nodecanvas::NodeMove> EndMoveCapture();

    using HistorySink = std::function<void(std::unique_ptr<ICommand>)>;
    void SetHistorySink(HistorySink sink) { m_HistorySink = std::move(sink); }
    // 以状态快照对比方式执行编辑回调并自动提交撤销命令
    void Transact(const std::function<void()>& fn);
    // 开启连续交互编辑作用域并记录起始状态快照
    void BeginEditScope();
    // 提交连续交互编辑作用域，无内部历史提交时按前后快照生成命令
    void CommitEditScope();
    void TickEditScope(bool interacting);
    void NotifyHistoryPushed();

    // ----------------------------------------------------------------------------
    // 剪贴板与删除扩展契约
    // ----------------------------------------------------------------------------
    void HandleClipboard(const std::string& path);
    // 将当前选中的节点与连线序列化为剪贴板文本
    virtual std::string SerializeSelection() const = 0;
    virtual bool PasteSelection(const std::string& text) = 0;
    virtual void CutSelection() = 0;

    // 处理画布删除事件并在事务中依次调度子类移除连线与节点
    void HandleDeletes();
    virtual void RemoveNode(int id) = 0;
    virtual void RemoveLinkById(uint64_t linkId) = 0;
    virtual bool IsReadOnly() const { return false; }

    virtual void OnNodePositionSet(int id, ImVec2 pos) { (void)id; (void)pos; }
    // 批量节点拖拽结束后由子类将位移结果写回领域模型
    virtual void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) { (void)moves; }

protected:

    // ----------------------------------------------------------------------------
    // 子类图元遍历与扩展点
    // ----------------------------------------------------------------------------
    virtual bool NodeExists(int id) const = 0;
    virtual void ForEachNodeId(const std::function<void(int)>& fn) const = 0;
    virtual void ForEachLinkEditorId(const std::function<void(int)>& fn) const = 0;
    virtual void OnSelectionCleared() {}

    // ----------------------------------------------------------------------------
    // 编辑器内部状态成员
    // ----------------------------------------------------------------------------
    nodecanvas::Canvas m_Canvas;
    std::map<int, ImVec2> m_MoveBefore;
    HistorySink m_HistorySink;
    bool m_EditScopeOpen = false;
    bool m_HistoryPushedInScope = false;
    std::string m_EditScopeBefore;
    std::string m_ClipboardText;
};
