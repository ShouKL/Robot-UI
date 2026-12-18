#pragma once
// ==========================================================================
// AssetEditor.h — .input / .stream 的可视化编辑器（复用旧编辑器）
// --------------------------------------------------------------------------
// 不新做界面：
// .input → InputEditor::DrawContent()（手柄映射画布）
// .stream  → LiveStreamManager::DrawContent()  （旧图传配置面板）
// 文件读写按新格式：
// gamepad: { name, device, axes[{key}], buttons[{key}] }
// stream:  { name, link{url,transport}, codec, latency_ms }
// ==========================================================================
#include "FilePanel.h"
#include "..\core\DocumentSession.h"
#include "..\model\Input.h"
#include "..\model\Stream.h"
#include <memory>
#include <vector>
#include <string>
class InputEditor;
class LiveStreamManager;
class LiveStream;
class InputMapper;
// 新格式文件读写（AssetEditorPanel.cpp 里实现，工程加载/编辑器共用）
bool LoadInputFile(const std::string& path, InputMapper& out);
class AssetEditorPanel : public IFilePanel
{
public:
    enum class Kind { None, Input, Stream };
    AssetEditorPanel();
    ~AssetEditorPanel();
    // ---- IFilePanel：统一的保存契约 ----
    bool        SaveNow() override;
    bool        IsDirty() const override { return m_Session.Dirty(); }
    std::string PanelPath() const override { return m_Path; }
    void        Close() override { m_Open = false; }
    void        SaveAs() override;
    void OpenInput(const std::string& path);
    void OpenStream(const std::string& path);
    // .stream 文件被重命名：更新面板路径和内部流名字
    void OnStreamRenamed(const std::string& newPath, const std::string& newName);
    void Draw(bool* pOpen);
    bool IsOpen() const { return m_Open; }
    void SetOpen(bool v) { m_Open = v; }
    void SetShowYaml(bool v) { m_ShowYaml = v; }
    void Focus() { m_Open = true; m_Focus.Request(); }
    Kind GetKind() const { return m_Kind; }
    const std::string& Path() const { return m_Path; }
    // 撤销 / 重做（文件内容快照）
    bool CanUndo() const { return m_Session.CanUndoHistory(); }
    bool CanRedo() const { return m_Session.CanRedoHistory(); }
    void Undo();
    void Redo();
private:
    bool Load();
    bool ApplySnapshot(const std::string& snapshot);
    std::string SerializeCurrent();
    bool Save();
    Kind        m_Kind = Kind::None;
    DocumentSession m_Session;
    bool        m_AutoSaveScheduled = false;
    bool        m_EditSnapshotPushed = false;
    InputMapper m_BeforePad;
    std::vector<LiveStream> m_BeforeStreams;
    InputMapper m_CommittedPad;
    std::vector<LiveStream> m_CommittedStreams;
    bool        m_EditStateValid = false;
    bool        m_Open = false;
    int         m_DockFrames = 0;
    std::string m_Path;
    bool        m_ShowYaml = false;
    filepanel::Status m_Status;
    filepanel::FocusState m_Focus;
    std::unique_ptr<InputEditor> m_PadMgr;
    std::unique_ptr<LiveStreamManager>    m_StreamMgr;
};
