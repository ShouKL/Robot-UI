// ============================================================================
// File   : Robot-UI/src/ui/editors/VideoEditor.h
// Module : UI / Editors
// Brief  : 声明继承 IFilePanel 的视频图编辑器面板包装类
// Details:
//   - 声明 VideoEditorPanel 类，重写 SaveNow、Draw、Undo 等接口
//   - 提供 Open、Graph、ToggleRun 及 SetRuntimeCallbacks 等运行控制方法
//   - 通过 std::unique_ptr<VideoGraphEditor> m_Editor 持有并封装底层实现
// ============================================================================
#pragma once

#include "document/EditorRegistry.h"
#include "ui/editors/VideoGraphCanvas.h"

#include <memory>
#include <string>

// 视频图编辑器面板类，实现 IFilePanel 接口并将职责委托给内部 VideoGraphEditor
class VideoEditorPanel : public IFilePanel
{
public:
    VideoEditorPanel();
    ~VideoEditorPanel() override;

    // ----------------------------------------------------------------------------
    // IFilePanel 接口重写
    // ----------------------------------------------------------------------------
    bool        SaveNow() override;
    bool        IsDirty() const override;
    bool        IsOpen() const override;
    void        Focus() override;
    void        RequestDock() override;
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

    // ----------------------------------------------------------------------------
    // 文件操作与运行时控制
    // ----------------------------------------------------------------------------
    // 加载指定路径的视频图文件并初始化编辑器状态
    void Open(const std::string& path);
    const std::string& Path() const;
    const VideoGraph& Graph() const;
    // 切换视频图的运行时启动或停止状态
    void ToggleRun();
    bool IsRunning() const;
    bool IsPreviewRunning() const;
    // 注册用于启动和停止外部视频图运行时的回调函数
    void SetRuntimeCallbacks(VideoGraphEditor::StartRuntimeFn start, std::function<void()> stop);
    void SetRuntimeManager(RuntimeManager* runtime);
    // 在当前编辑的图文件被重命名后同步更新内部路径
    void OnFileRenamed(const std::string& newPath);
    // 在外部视频流重命名后同步更新图节点中的流引用
    void OnStreamRenamed(const std::string& oldName, const std::string& newName);

// ----------------------------------------------------------------------------
// 内部状态成员
// ----------------------------------------------------------------------------
private:
    std::unique_ptr<VideoGraphEditor> m_Editor;
};
