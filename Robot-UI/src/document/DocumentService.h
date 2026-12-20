// ============================================================================
// File   : Robot-UI/src/document/DocumentService.h
// Module : Document / Service
// Brief  : 声明文档管理器 DocumentManager 及其工作区会话与导航接口
// Details:
//   - 定义 Type 分类枚举与 WorkspaceSession 会话快照结构体
//   - 声明面板注册查找、批量关闭、RedockAll 与前后导航接口
//   - 持有各类编辑器独占指针容器及 PluginManager 等配置回调
// ============================================================================
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class IFilePanel;
class VideoEditorPanel;
class LogicEditorPanel;
class AssetEditorPanel;
class ProtocolEditorPanel;
class RbtEditorPanel;
class PluginManager;

// 统一管理各类文档编辑器面板的创建、生命周期、会话与导航历史
class DocumentManager
{
public:

    // ----------------------------------------------------------------------------
    // 类型分类与构造
    // ----------------------------------------------------------------------------
    // 定义可识别的文档与媒体文件类型枚举
    enum class Type { Unknown, Logic, Video, Protocol, Input, Stream, Rbt, Media };
    // 根据文件路径后缀名推断对应的文档类型
    static Type Classify(const std::string& path);

    DocumentManager();
    ~DocumentManager();

    // ----------------------------------------------------------------------------
    // 面板注册与生命周期
    // ----------------------------------------------------------------------------
    // 注册面板非拥有指针供统一查找、聚焦与批处理
    void Register(IFilePanel* panel);
    IFilePanel* Find(const std::string& path) const;
    bool Focus(const std::string& path);
    // 关闭源文件已从磁盘移除的打开面板
    void CloseMissing();
    // 关闭所有已打开面板并重置激活与导航状态
    void CloseAll();
    void RedockAll();

    // ----------------------------------------------------------------------------
    // 会话快照与视图状态
    // ----------------------------------------------------------------------------
    // 封装工作区当前打开文件集合与激活文件路径的快照结构
    struct WorkspaceSession
    {
        std::vector<std::string> openFiles;
        std::string              activeFile;
    };
    WorkspaceSession CaptureSession() const;

    const std::vector<IFilePanel*>& Panels() const { return m_Panels; }

    bool ShowYaml() const { return m_ShowYaml; }
    void SetShowYaml(bool v);

    const std::string& Active() const { return m_Active; }
    void SetActive(const std::string& path) { if (!path.empty()) m_Active = path; }

    // ----------------------------------------------------------------------------
    // 激活与导航控制
    // ----------------------------------------------------------------------------
    // 切换当前激活文档并在非导航跳转时记录历史
    void Activate(const std::string& path);
    bool CanGoBack() const { return m_Index > 0; }
    bool CanGoForward() const { return m_Index >= 0 && m_Index + 1 < (int)m_History.size(); }
    std::string GoBack();
    std::string GoForward();
    // 结束一次前进或后退导航周期以恢复历史记录追加
    void EndNavigation() { m_Navigating = false; }

    // ----------------------------------------------------------------------------
    // 依赖注入与面板创建
    // ----------------------------------------------------------------------------
    void SetGraphAction(std::function<void(int)> fn) { m_GraphAction = std::move(fn); }
    void SetVideoConfigurer(std::function<void(VideoEditorPanel*)> fn) { m_VideoConfigurer = std::move(fn); }
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }

    // 按路径类型实例化对应编辑器面板并交由内部容器持有所有权
    IFilePanel* Create(const std::string& path);

    // ----------------------------------------------------------------------------
    // 分类面板容器访问
    // ----------------------------------------------------------------------------
    std::vector<std::unique_ptr<LogicEditorPanel>>& Graphs() { return m_Graphs; }
    std::vector<std::unique_ptr<VideoEditorPanel>>& Videos() { return m_Videos; }
    std::vector<std::unique_ptr<AssetEditorPanel>>& Assets() { return m_Assets; }
    std::vector<std::unique_ptr<ProtocolEditorPanel>>& Protocols() { return m_Protocols; }
    std::vector<std::unique_ptr<RbtEditorPanel>>& RbtPanels() { return m_RbtPanels; }

private:

    // ----------------------------------------------------------------------------
    // 非拥有视图与专属容器成员
    // ----------------------------------------------------------------------------
    std::vector<IFilePanel*> m_Panels;
    std::vector<std::unique_ptr<LogicEditorPanel>> m_Graphs;
    std::vector<std::unique_ptr<VideoEditorPanel>> m_Videos;
    std::vector<std::unique_ptr<AssetEditorPanel>> m_Assets;
    std::vector<std::unique_ptr<ProtocolEditorPanel>> m_Protocols;
    std::vector<std::unique_ptr<RbtEditorPanel>> m_RbtPanels;
    bool m_ShowYaml = false;
    std::function<void(int)> m_GraphAction;
    std::function<void(VideoEditorPanel*)> m_VideoConfigurer;
    PluginManager* m_PluginMgr = nullptr;
    std::string m_Active;
    std::vector<std::string> m_History;
    int  m_Index = -1;
    bool m_Navigating = false;
};
