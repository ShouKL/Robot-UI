// ============================================================================
// File   : Robot-UI/src/ui/editors/AssetEditor.h
// Module : UI / Editors
// Brief  : 声明输入与流资产编辑器面板 AssetEditorPanel 及输入文件加载函数
// Details:
//   - 声明全局函数 LoadInputFile 及继承自 FileEditorBase 的 AssetEditorPanel
//   - 通过 Kind 区分 Input 与 Stream 模式，分别托管 m_PadMgr 和 m_StreamMgr
//   - 声明打开、重命名、保存及 Undo/Redo 接口，并缓存提交前后的快照状态
// ============================================================================
#pragma once

#include "document/EditorRegistry.h"
#include "document/DocumentSession.h"
#include "model/InputModel.h"
#include "model/StreamModel.h"
#include <memory>
#include <vector>
#include <string>
class InputEditor;
class LiveStreamManager;
class LiveStream;
class InputMapper;
// 从指定路径读取输入映射配置并填充到 out
bool LoadInputFile(const std::string& path, InputMapper& out);
// 统一管理输入映射与视频流资产编辑、保存及快照撤销的面板
class AssetEditorPanel : public FileEditorBase
{
public:
    // 标识当前面板正在编辑的资产类别
    enum class Kind { None, Input, Stream };
    AssetEditorPanel();
    ~AssetEditorPanel() override;

    // ----------------------------------------------------------------------------
    // 资产打开、保存与绘制接口
    // ----------------------------------------------------------------------------
    bool        SaveNow() override;
    void        SaveAs() override;
    // 打开指定路径的输入映射资产
    void OpenInput(const std::string& path);
    // 打开指定路径的视频流资产
    void OpenStream(const std::string& path);
    // 在流资产重命名后更新当前路径与名称
    void OnStreamRenamed(const std::string& newPath, const std::string& newName);
    // 绘制资产编辑器面板界面内容
    void Draw(bool* pOpen) override;
    Kind GetKind() const { return m_Kind; }
    bool IsKeyboardInput() const { return m_Kind == Kind::Input && m_PadMgr && m_PadMgr->Mapper().gamepad_type == InputType::Keyboard; }
    int  StreamPropCount() const { const auto* s = (m_Kind == Kind::Stream && m_StreamMgr) ? m_StreamMgr->GetSelectedDevice() : nullptr; return s ? (int)s->props.size() : 0; }
    // 按快照历史回退一次资产编辑状态
    void Undo() override;
    // 按快照历史重做一次资产编辑状态
    void Redo() override;
private:

    // ----------------------------------------------------------------------------
    // 内部加载、快照与保存实现
    // ----------------------------------------------------------------------------
    // 加载当前资产文件到对应编辑器
    bool Load();
    // 将快照字符串恢复至当前编辑状态
    bool ApplySnapshot(const std::string& snapshot);
    // 将当前编辑资产状态序列化为快照字符串
    std::string SerializeCurrent();
    // 保存当前编辑中的资产数据
    bool Save();

    // ----------------------------------------------------------------------------
    // 面板状态、快照基线与子管理器成员
    // ----------------------------------------------------------------------------
    Kind        m_Kind = Kind::None;
    bool        m_AutoSaveScheduled = false;
    bool        m_EditSnapshotPushed = false;
    InputMapper m_BeforePad;
    std::vector<LiveStream> m_BeforeStreams;
    InputMapper m_CommittedPad;
    std::vector<LiveStream> m_CommittedStreams;
    bool        m_EditStateValid = false;
    std::unique_ptr<InputEditor> m_PadMgr;
    std::unique_ptr<LiveStreamManager>    m_StreamMgr;
};
