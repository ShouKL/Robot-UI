#pragma once
// ==========================================================================
// VideoEditor.h — .video 文件面板（薄壳）
// --------------------------------------------------------------------------
// 编辑器实现位于 graph/VideoGraphEditor（与 graph/LogicGraphEditor 并列）；
// 本面板只负责 IFilePanel 契约转发，以及 App/DocumentManager 用到的运行控制。
// ==========================================================================
#include "FilePanel.h"
#include "..\graph\VideoGraphEditor.h"

#include <memory>
#include <string>

class VideoEditorPanel : public IFilePanel
{
public:
    VideoEditorPanel();
    ~VideoEditorPanel() override;

    // ---- IFilePanel ----
    bool        SaveNow() override;
    bool        IsDirty() const override;
    bool        IsOpen() const override;
    void        Focus() override;
    void        Draw(bool* pOpen) override;
    void        SetOpen(bool open) override;
    void        SetShowYaml(bool v) override;
    std::string PanelPath() const override;
    void        Undo() override;
    void        Redo() override;
    bool        CanUndo() const override;
    bool        CanRedo() const override;
    void        Close() override;
    void        SaveAs() override;

    // ---- 文件 / 运行控制（App 与 DocumentManager 使用） ----
    void Open(const std::string& path);
    const std::string& Path() const;
    const VideoGraph& Graph() const;
    void ToggleRun();
    bool IsRunning() const;
    bool IsPreviewRunning() const;
    void SetRuntimeCallbacks(VideoGraphEditor::StartRuntimeFn start, std::function<void()> stop);
    void SetRuntimeManager(RuntimeManager* runtime);
    void OnFileRenamed(const std::string& newPath);
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);

private:
    std::unique_ptr<VideoGraphEditor> m_Editor;
};