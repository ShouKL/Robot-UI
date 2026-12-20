// ============================================================================
// File   : Robot-UI/src/ui/editors/VideoEditor.cpp
// Module : UI / Editors
// Brief  : 实现视频编辑器面板，转发文件会话与图运行控制接口至底层编辑器
// Details:
//   - 在 VideoEditorPanel 构造时创建 VideoGraphEditor 并绑定 SetOwner(this)
//   - 将 SaveNow、Undo/Redo、Draw 等 IFilePanel 接口转发至 m_Editor
//   - 透传 ToggleRun、SetRuntimeCallbacks、SetRuntimeManager 与重命名通知
// ============================================================================
#include "ui/editors/VideoEditor.h"

// ----------------------------------------------------------------------------
// 构造与生命周期
// ----------------------------------------------------------------------------
// 创建内部 VideoGraphEditor 实例并将当前面板设为宿主所有者
VideoEditorPanel::VideoEditorPanel()
    : m_Editor(std::make_unique<VideoGraphEditor>())
{
    m_Editor->SetOwner(this);
}

VideoEditorPanel::~VideoEditorPanel() = default;

// ----------------------------------------------------------------------------
// IFilePanel 接口转发
// ----------------------------------------------------------------------------
bool VideoEditorPanel::SaveNow()                       { return m_Editor->SaveNow(); }
bool VideoEditorPanel::IsDirty() const                 { return m_Editor->IsDirty(); }
bool VideoEditorPanel::IsOpen() const                  { return m_Editor->IsOpen(); }
void VideoEditorPanel::Focus()                         { m_Editor->Focus(); }
void VideoEditorPanel::RequestDock()                   { m_Editor->RequestDock(); }
void VideoEditorPanel::Draw(bool* pOpen)               { m_Editor->Draw(pOpen); }
void VideoEditorPanel::SetOpen(bool open)              { m_Editor->SetOpen(open); }
void VideoEditorPanel::SetShowYaml(bool v)             { m_Editor->SetShowYaml(v); }
std::string VideoEditorPanel::PanelPath() const        { return m_Editor->PanelPath(); }
void VideoEditorPanel::Undo()                          { m_Editor->Undo(); }
void VideoEditorPanel::Redo()                          { m_Editor->Redo(); }
bool VideoEditorPanel::CanUndo() const                 { return m_Editor->CanUndo(); }
bool VideoEditorPanel::CanRedo() const                 { return m_Editor->CanRedo(); }
void VideoEditorPanel::Close()                         { m_Editor->Close(); }
void VideoEditorPanel::SaveAs()                        { m_Editor->SaveAs(); }

// ----------------------------------------------------------------------------
// 图编辑与运行时状态转发
// ----------------------------------------------------------------------------
void VideoEditorPanel::Open(const std::string& path)   { m_Editor->Open(path); }
const std::string& VideoEditorPanel::Path() const      { return m_Editor->Path(); }
const VideoGraph& VideoEditorPanel::Graph() const { return m_Editor->Graph(); }
void VideoEditorPanel::ToggleRun()                     { m_Editor->ToggleRun(); }
bool VideoEditorPanel::IsRunning() const               { return m_Editor->IsRunning(); }
bool VideoEditorPanel::IsPreviewRunning() const        { return m_Editor->IsPreviewRunning(); }
void VideoEditorPanel::SetRuntimeCallbacks(VideoGraphEditor::StartRuntimeFn start, std::function<void()> stop)
{
    m_Editor->SetRuntimeCallbacks(std::move(start), std::move(stop));
}
void VideoEditorPanel::SetRuntimeManager(RuntimeManager* runtime) { m_Editor->SetRuntimeManager(runtime); }
void VideoEditorPanel::OnFileRenamed(const std::string& newPath) { m_Editor->OnFileRenamed(newPath); }
void VideoEditorPanel::OnStreamRenamed(const std::string& oldName, const std::string& newName)
{
    m_Editor->OnStreamRenamed(oldName, newName);
}
