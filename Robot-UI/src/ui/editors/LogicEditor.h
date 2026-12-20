// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicEditor.h
// Module : UI / Editors
// Brief  : 声明控制逻辑图编辑器面板 LogicEditorPanel 的接口与会话状态
// Details:
//   - 继承 FileEditorBase，声明逻辑图打开、绘制、保存、脏检查与 Undo/Redo 接口
//   - 提供仿真切换、节点/连线计数、驱动预览、实时字段馈入及输入重载方法
//   - 持有 project::GraphBundle、LogicGraphEditor 指针及输入/协议变更时间戳
// ============================================================================
#pragma once

#include "document/EditorRegistry.h"
#include "document/DocumentSession.h"
#include "model/ProjectModel.h"
#include "model/LogicGraphModel.h"
#include "ui/canvas/NodeCanvasModel.h"
#include "core/ShortcutService.h"
#include <memory>
#include <string>
class LogicGraphEditor;
class InputMapper;

// ----------------------------------------------------------------------------
// 逻辑图编辑器面板
// ----------------------------------------------------------------------------
// 逻辑图文档编辑器面板，负责画布交互、文档持久化、仿真控制与输入协议同步
class LogicEditorPanel : public FileEditorBase
{
public:
    LogicEditorPanel();
    ~LogicEditorPanel() override;

    // ----------------------------------------------------------------------------
    // 生命周期、持久化与编辑操作
    // ----------------------------------------------------------------------------
    // 打开指定路径的逻辑图文件并加载工程绑定与编辑器视图
    void Open(const std::string& path);
    // 每帧绘制逻辑图编辑器窗口并驱动热重载检测、交互状态与自动保存
    void Draw(bool* pOpen) override;
    bool        SaveNow() override;
    bool        IsDirty() const override;
    // 弹出路径选择框将当前逻辑图另存为新文件并切换会话路径
    void        SaveAs() override;
    void SetUiActionCb(std::function<void(int)> cb);
    // 回退上一步逻辑图编辑操作并同步会话脏状态
    void Undo() override;
    // 重做已撤销的逻辑图编辑操作并同步会话脏状态
    void Redo() override;

    // ----------------------------------------------------------------------------
    // 仿真与外部数据联动
    // ----------------------------------------------------------------------------
    // 切换当前选中逻辑图的运行仿真状态
    void ToggleSimulate();
    bool IsSimulating() const;
    int  NodeCount() const;
    int  LinkCount() const;
    // 按当前工程束配置开启或停止驱动预览运行实例
    void SetDrivePreview(bool on);
    // 合并外部字段与运行期协议实时数值并注入当前逻辑图
    void FeedFields(const std::map<std::string, float>& fields);
    // 从工作区 RBT 工程配置全量重新加载输入映射定义
    void ReloadInputs();
    // 按名称增量刷新单个输入定义，未找到时回退全量重载
    void ReloadInput(const std::string& inputName);
private:

    // ----------------------------------------------------------------------------
    // 内部读写与视图构建
    // ----------------------------------------------------------------------------
    // 重新加载当前路径的逻辑图文档与协议绑定状态
    bool Load();
    // 将当前逻辑图序列化为 YAML 并提交至文档会话保存
    bool Save();
    // 取消待执行的自动保存并在后台会话中提交逻辑图保存
    void SaveAsync();
    // 根据当前工程束组装输入、协议通信与快捷键视图供画布展示
    void BuildViews();
    // 生成输入相关配置的状态签名，用于检测外部变更
    std::string InputsStamp() const;
    // 生成协议相关配置的状态签名，用于检测外部变更
    std::string ProtocolsStamp() const;
    // 响应画布状态恢复回调并将文档会话标记为已修改
    void OnGraphStateRestored(const std::string& state);

    // ----------------------------------------------------------------------------
    // 工程绑定与面板运行时状态
    // ----------------------------------------------------------------------------
    project::GraphBundle m_Bundle;
    float       m_InputsCheckAt = 0.0f;
    std::string m_InputsStamp;
    std::string m_ProtocolsStamp;
    bool        m_AutoSaveScheduled = false;
    bool        m_MoveCapture = false;
    std::unique_ptr<LogicGraphEditor>     m_Mgr;
};
