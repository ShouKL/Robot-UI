// ============================================================================
// File   : Robot-UI/src/ui/editors/VideoGraphCanvas.h
// Module : UI / Editors
// Brief  : 声明继承 NodeGraphEditor 的视频处理图画布编辑器类
// Details:
//   - 声明 VideoGraphEditor，重写状态快照、剪贴板操作与节点移动等基类虚函数
//   - 提供 StartRuntimeFn 回调注册、ToggleRun 启停、YAML 开关及重命名响应接口
//   - 持有 VideoGraph、DocumentSession、LiveStream 映射与 RuntimeManager 指针
// ============================================================================
#pragma once

#include "document/EditorSupport.h"
#include "document/DocumentSession.h"
#include "ui/canvas/NodeCanvasView.h"
#include "ui/canvas/NodeGraphEditorBase.h"
#include "model/VideoGraphModel.h"
#include "model/StreamModel.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

class VideoRuntime;
class RuntimeManager;

// 视频处理节点图编辑器，继承 NodeGraphEditor 管理画布交互、文档会话与运行时启停
class VideoGraphEditor : public NodeGraphEditor
{
public:
    VideoGraphEditor();
    ~VideoGraphEditor() override;

    // ----------------------------------------------------------------------------
    // 状态快照与剪贴板接口重写
    // ----------------------------------------------------------------------------
    std::string CaptureState() const override;
    void RestoreState(const std::string& state) override;
    ImVec2 GetNodePosition(int id) const override;
    void SetNodePosition(int id, ImVec2 pos) override;
    int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) override;
    void CreateLinkFromClipboard(const YAML::Node& link,
        const std::map<int, int>& remap) override;

    // ----------------------------------------------------------------------------
    // 文档打开、绘制与运行时控制
    // ----------------------------------------------------------------------------
    void Open(const std::string& path);
    void Draw(bool* pOpen);
    void ToggleRun();
    bool IsRunning() const;
    bool IsPreviewRunning() const;
    // 运行时启动回调类型，接收 VideoGraph 与 LiveStream 映射并返回错误列表
    using StartRuntimeFn = std::function<bool(const VideoGraph&,
        const std::map<std::string, LiveStream>&, std::vector<std::string>&)>;
    void SetRuntimeCallbacks(StartRuntimeFn start, std::function<void()> stop)
    {
        m_StartRuntime = std::move(start);
        m_StopRuntime = std::move(stop);
    }
    void SetRuntimeManager(RuntimeManager* runtime) { m_Runtime = runtime; }
    void SetOwner(IFilePanel* owner) { m_Owner = owner; }
    void OnFileRenamed(const std::string& newPath);
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);
    bool IsOpen() const { return m_Open; }
    void SetOpen(bool open) { m_Open = open; }
    void Focus() { m_Open = true; m_Window.RequestFocus(8); }
    void RequestDock() { m_Window.RequestDock(); }
    void SetShowYaml(bool v) { m_ShowYaml = v; }
    const std::string& Path() const { return m_Path; }
    const VideoGraph& Graph() const { return m_Graph; }

    // ----------------------------------------------------------------------------
    // 文档保存与撤销重做接口
    // ----------------------------------------------------------------------------
    bool        SaveNow();
    bool        IsDirty() const { return m_Session.Dirty(); }
    std::string PanelPath() const { return m_Path; }
    void        Undo();
    void        Redo();
    bool        CanUndo() const { return m_Session.CanUndoHistory(); }
    bool        CanRedo() const { return m_Session.CanRedoHistory(); }
    void        Close();
    void        SaveAs();

protected:

    // ----------------------------------------------------------------------------
    // 受保护的图查询与布局回调
    // ----------------------------------------------------------------------------
    bool NodeExists(int id) const override;
    void ForEachNodeId(const std::function<void(int)>& fn) const override;
    void ForEachLinkEditorId(const std::function<void(int)>& fn) const override;
    void OnSelectionCleared() override;
    void OnNodePositionSet(int id, ImVec2 pos) override;
    void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) override;

private:

    // ----------------------------------------------------------------------------
    // 私有图编辑与画布渲染辅助
    // ----------------------------------------------------------------------------
    bool Load();
    void CommitAddNode(const VideoNode& node);
    void RemoveLinkWithCommand(int from, int to);
    void DuplicateSelectedNodes();
    std::string SerializeSelection() const override;
    bool PasteSelection(const std::string& yaml) override;
    void CutSelection() override;
    void RemoveNode(int id) override;
    void RemoveLinkById(uint64_t linkId) override;
    bool IsReadOnly() const override;
    void MarkDirty();
    void QueueNodePositions();
    void ScanStreams();
    void DrawCanvas();
    void StartRuntime();
    void DrawNode(VideoNode& node);
    void AddElementNode(const std::string& factory, float x, float y);
    void AddStreamNode(const std::string& streamName, float x, float y);
    void AddSinkNode(const std::string& role, float x, float y);
    void DeleteNode(int id);
    bool CheckNewLink(int from, int to, std::string& why) const;
    std::string PropValue(const VideoNode& node, const char* key, const std::string& def) const;

    // ----------------------------------------------------------------------------
    // 文档会话、图模型与画布交互状态
    // ----------------------------------------------------------------------------
    std::string m_Path;
    std::string m_Dir;
    bool        m_Open = false;
    filepanel::WindowChrome m_Window;
    DocumentSession m_Session;
    bool        m_ShowYaml = false;
    bool        m_AutoRun = false;

    VideoGraph  m_Graph;
    int         m_Selected = 0;
    unsigned long long m_LinkSourcePin = 0;
    ImVec2      m_LinkSourceMouse = ImVec2(0, 0);

    int         m_CtxNodeId = 0;
    unsigned long long m_CtxLinkId = 0;
    bool        m_NavRequest = false;
    filepanel::Status m_Status;

    std::vector<std::string> m_StreamNames;
    std::map<std::string, LiveStream> m_Streams;
    bool m_MoveCapture = false;
    int m_RightPressNode = 0;
    ImVec2 m_RightPressPos = ImVec2(0, 0);
    bool m_RightDragged = false;

    IFilePanel* m_Owner = nullptr;
    std::map<std::string, std::vector<char>> m_StringBufs;

    // ----------------------------------------------------------------------------
    // 运行时回调与错误列表成员
    // ----------------------------------------------------------------------------
    StartRuntimeFn              m_StartRuntime;
    std::function<void()>       m_StopRuntime;
    RuntimeManager*             m_Runtime = nullptr;
    std::vector<std::string>      m_RunErrors;

};
