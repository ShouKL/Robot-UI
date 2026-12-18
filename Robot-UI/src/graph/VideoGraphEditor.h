#pragma once
// ==========================================================================
// VideoEditor.h — .video 节点图编辑器（R4）
// --------------------------------------------------------------------------
// 画布 + 可选 YAML 面板；节点属性直接在节点卡片上编辑（没有独立属性栏）。
// 画布用 imgui-node-editor；Run 直接用 VideoRuntime 展开并启动；
// 预览画面只由监视墙显示（MonitorWallPanel），编辑器内不再铺预览。
// ==========================================================================
#include "..\core\PanelSupport.h"
#include "..\core\DocumentSession.h"
#include "NodeCanvas.h"
#include "NodeGraphEditor.h"
#include "..\graph\VideoGraph.h"
#include "..\model\Stream.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

class VideoRuntime;
class RuntimeManager;

class VideoGraphEditor : public NodeGraphEditor
{
public:
    VideoGraphEditor();
    ~VideoGraphEditor() override;

    std::string CaptureState() const override;
    void RestoreState(const std::string& state) override;
    ImVec2 GetNodePosition(int id) const override;
    void SetNodePosition(int id, ImVec2 pos) override;
    int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) override;
    void CreateLinkFromClipboard(const YAML::Node& link,
        const std::map<int, int>& remap) override;

    void Open(const std::string& path);
    void Draw(bool* pOpen);
    void ToggleRun();
    bool IsRunning() const;
    // 只表示“这个编辑器启动的预览”，不把工程 Flow 的视频运行时算进来
    bool IsPreviewRunning() const;
    // 与宿主工程级 VideoRuntime 共用；编辑器和 Flow 不各跑一条管线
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
    // .stream 文件改名：同步图里的引用和缓存
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);
    bool IsOpen() const { return m_Open; }
    void SetOpen(bool open) { m_Open = open; }
    void Focus() { m_Open = true; m_Focus.Request(8); }
    void SetShowYaml(bool v) { m_ShowYaml = v; }
    const std::string& Path() const { return m_Path; }
    const VideoGraph& Graph() const { return m_Graph; }

    // ---- 文件操作（由 editor/VideoEditor 面板转发）----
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
    bool NodeExists(int id) const override;
    void ForEachNodeId(const std::function<void(int)>& fn) const override;
    void ForEachLinkEditorId(const std::function<void(int)>& fn) const override;
    void OnSelectionCleared() override;
    void OnNodePositionSet(int id, ImVec2 pos) override;
    void ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves) override;

private:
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
    // 用与 logic 相同的 pending 队列把数据坐标应用一次
    void QueueNodePositions();
    void ScanStreams();                 // 同目录 *.stream → 名字列表 + LiveStream 缓存
    void MarkStreamDirty(const std::string& name);
    void SaveDirtyStream();
    void DrawCanvas();
    void StartRuntime();
    void DrawNode(VideoNode& node);
    void AddElementNode(const std::string& factory, float x, float y);
    void AddStreamNode(const std::string& streamName, float x, float y);
    void AddSinkNode(const std::string& role, float x, float y);
    void DeleteNode(int id);
    bool CheckNewLink(int from, int to, std::string& why) const;
    std::string PropValue(const VideoNode& node, const char* key, const std::string& def) const;

    std::string m_Path;
    std::string m_Dir;
    bool        m_Open = false;
    filepanel::FocusState m_Focus;
    DocumentSession m_Session;
    int         m_DockFrames = 0;
    bool        m_ShowYaml = false;
    bool        m_AutoRun = false;

    VideoGraph  m_Graph;
    int         m_Selected = 0;          // 选中节点 id（0 = 无）
    unsigned long long m_LinkSourcePin = 0;
    ImVec2      m_LinkSourceMouse = ImVec2(0, 0);

    int         m_CtxNodeId = 0;
    unsigned long long m_CtxLinkId = 0;
    ImVec2      m_CtxCanvasPos = ImVec2(0, 0);
    bool        m_NavRequest = false;
    filepanel::Status m_Status;

    std::vector<std::string> m_StreamNames;
    std::map<std::string, LiveStream> m_Streams;
    bool m_MoveCapture = false;
    int m_RightPressNode = 0;
    ImVec2 m_RightPressPos = ImVec2(0, 0);
    bool m_RightDragged = false;

    // 属性输入缓冲（节点卡片上的内联编辑用）
    IFilePanel* m_Owner = nullptr;   // 所属文件面板（焦点/自动保存登记用）
    std::map<std::string, std::vector<char>> m_StringBufs;

    StartRuntimeFn              m_StartRuntime;
    std::function<void()>       m_StopRuntime;
    RuntimeManager*             m_Runtime = nullptr;
    std::vector<std::string>      m_RunErrors;

};
