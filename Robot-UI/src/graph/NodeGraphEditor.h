#pragma once
// ==========================================================================
// NodeGraphEditor.h — Logic / Video 两个节点图编辑器的公共基类
// --------------------------------------------------------------------------
// 只放与"图内容"无关的部分：画布生命周期、选择/删除、节点坐标读写。
// 具体的节点/连线枚举由子类通过 NodeExists / ForEachNodeId /
// ForEachLinkEditorId 提供；落盘与剪贴板仍由子类实现。
// ==========================================================================
#include "NodeCanvas.h"
#include "NodeCanvasModel.h"
#include "NodeCanvasCommands.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include <functional>

class NodeGraphEditor : public nodecanvas::INodeCanvasModel
{
public:
    nodecanvas::Canvas& GetCanvas() { return m_Canvas; }
    const nodecanvas::Canvas& GetCanvas() const { return m_Canvas; }
    ax::NodeEditor::EditorContext* GetEditorContext() const { return m_Canvas.Context(); }

    // ---- INodeCanvasModel（通用实现）----
    bool HasNode(int id) const override;
    void SelectAll() override;
    void ClearSelection() override;
    void NavigateToContent() override;
    ImVec2 GetNodePosition(int id) const override;
    void SetNodePosition(int id, ImVec2 pos) override;

    // 移动捕获：右键拖动前后取位置差，供面板提交 MoveNodesCommand
    void BeginMoveCapture();
    std::vector<nodecanvas::NodeMove> EndMoveCapture();

    // ---- 事务化历史：一次用户操作 = 一条快照 ----
    using HistorySink = std::function<void(std::unique_ptr<ICommand>)>;
    void SetHistorySink(HistorySink sink) { m_HistorySink = std::move(sink); }
    // 包住一次离散操作（新建/删除/粘贴/剪切/复制后的修改）
    void Transact(const std::function<void()>& fn);
    // 连续编辑（拖拽、改参数）：交互开始建快照，结束提交
    void BeginEditScope();
    void CommitEditScope();
    void TickEditScope(bool interacting);
    // 事务期间若有离散命令入栈，提交时不再重复压快照
    void NotifyHistoryPushed();

    // ---- 统一剪贴板 ----
    // 请求（Ctrl+C/X/V）→ 序列化选中 → 系统剪贴板 → 粘贴，全部由基类完成；
    // 子类只提供“选中节点+连线的文本”和“粘贴文本”两个模型操作。
    void HandleClipboard(const std::string& path);
    virtual std::string SerializeSelection() const = 0;
    virtual bool PasteSelection(const std::string& text) = 0;
    virtual void CutSelection() = 0;

    // ---- 统一删除 ----
    // node editor 的删除事件（Delete 键 / 右键菜单触发）由基类收集并包成一个事务；
    // 子类只负责从模型里移除节点/连线。
    void HandleDeletes();
    virtual void RemoveNode(int id) = 0;
    virtual void RemoveLinkById(uint64_t linkId) = 0;
    virtual bool IsReadOnly() const { return false; }

    // 数据层钩子：坐标写入文档（子类实现）
    virtual void OnNodePositionSet(int id, ImVec2 pos) { (void)id; (void)pos; }
    virtual void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) { (void)moves; }

protected:
    virtual bool NodeExists(int id) const = 0;
    virtual void ForEachNodeId(const std::function<void(int)>& fn) const = 0;
    virtual void ForEachLinkEditorId(const std::function<void(int)>& fn) const = 0;
    // 选择被清空后的附加处理（例如清掉自己的 selected 索引）
    virtual void OnSelectionCleared() {}

    nodecanvas::Canvas m_Canvas;
    std::map<int, ImVec2> m_MoveBefore;
    HistorySink m_HistorySink;
    bool m_EditScopeOpen = false;
    bool m_HistoryPushedInScope = false;
    std::string m_EditScopeBefore;
    std::string m_ClipboardText;    // 内部兜底：系统剪贴板不可用/为空时使用
};
