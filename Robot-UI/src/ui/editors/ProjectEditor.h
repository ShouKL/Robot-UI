// ============================================================================
// File   : Robot-UI/src/ui/editors/ProjectEditor.h
// Module : UI / Editors
// Brief  : 声明继承 FileEditorBase 的 .rbt 工程文件编辑器面板
// Details:
//   - RbtEditorPanel 声明打开、绘制、保存、另存为及 Undo/Redo 重写接口
//   - 封装工程目录、名称、逻辑图、视频流及协议/输入/流引用路径列表
// ============================================================================
#pragma once

#include "document/EditorRegistry.h"
#include "document/DocumentSession.h"
#include <string>
#include <vector>

// 工程文件 .rbt 编辑器面板，负责逻辑图与引用资源的加载、保存和界面绘制
class RbtEditorPanel : public FileEditorBase
{
public:

    // ----------------------------------------------------------------------------
    // 生命周期与编辑器命令接口
    // ----------------------------------------------------------------------------
    // 打开指定路径的 .rbt 工程文件并初始化文档会话与窗口焦点
    void Open(const std::string& path);
    // 绘制工程文档窗口，处理外部变更重载、剪贴板操作与异步保存状态轮询
    void Draw(bool* pOpen) override;

    // 校验逻辑图及全部引用文件存在性后提交异步保存请求
    bool        SaveNow() override;
    // 撤销上一次工程配置修改并调度自动保存
    void        Undo() override;
    // 重做已撤销的工程配置修改并调度自动保存
    void        Redo() override;
    void        SetShowYaml(bool) override {}
    // 弹出保存路径对话框并将工程配置另存为新的 .rbt 文件
    void        SaveAs() override;

private:

    // ----------------------------------------------------------------------------
    // 内部序列化与辅助绘制
    // ----------------------------------------------------------------------------
    // 从当前文件路径读取工程配置并重置已提交基线
    bool Load();
    // 从 YAML 文本反序列化工程属性与各类引用列表
    bool Deserialize(const std::string& text);
    // 将当前工程属性与引用列表序列化为 YAML 文本
    std::string Serialize() const;
    // 记录本次编辑的撤销快照并标记文档脏状态与自动保存
    void Touch();
    // 绘制单个分类下的引用文件列表并处理条目选中状态
    void DrawList(const char* label, std::vector<std::string>& list, const char* ext);

    // ----------------------------------------------------------------------------
    // 工程状态与引用列表成员
    // ----------------------------------------------------------------------------
    std::string m_Dir;

    std::string m_Name;
    std::string m_Graph;
    std::string m_Video;
    std::vector<std::string> m_Protocols;
    std::vector<std::string> m_Inputs;
    std::vector<std::string> m_Streams;
    std::vector<std::string>* m_SelectedList = nullptr;
    std::string m_SelectedRef;
    std::string m_Committed;
};
