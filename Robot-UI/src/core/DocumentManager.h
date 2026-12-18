#pragma once
// ==========================================================================
// DocumentManager.h — 打开文档的统一登记与生命周期入口
// --------------------------------------------------------------------------
// App 仍持有面板对象；这里只维护 path → IFilePanel 的登记，
// 统一 CloseMissing / Find / IsOpen，避免每个循环各写一套。
// 面板类型只做前向声明，析构与 Create 放在 .cpp —— 头文件不再牵连 6 个编辑器。
// ==========================================================================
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

class DocumentManager
{
public:
    enum class Type { Unknown, Logic, Video, Protocol, Input, Stream, Rbt, Media };
    static Type Classify(const std::string& path);

    DocumentManager();
    // 析构必须在 .cpp 里：成员是 vector<unique_ptr<不完整类型>>
    ~DocumentManager();

    void Register(IFilePanel* panel);
    IFilePanel* Find(const std::string& path) const;
    bool Focus(const std::string& path);
    void CloseMissing();

    const std::vector<IFilePanel*>& Panels() const { return m_Panels; }

    bool ShowYaml() const { return m_ShowYaml; }
    void SetShowYaml(bool v);

    // 导航/活动文档状态
    const std::string& Active() const { return m_Active; }
    void SetActive(const std::string& path) { if (!path.empty()) m_Active = path; }
    void Activate(const std::string& path);
    bool CanGoBack() const { return m_Index > 0; }
    bool CanGoForward() const { return m_Index >= 0 && m_Index + 1 < (int)m_History.size(); }
    std::string GoBack();
    std::string GoForward();
    void EndNavigation() { m_Navigating = false; }

    void SetGraphAction(std::function<void(int)> fn) { m_GraphAction = std::move(fn); }
    void SetVideoConfigurer(std::function<void(VideoEditorPanel*)> fn) { m_VideoConfigurer = std::move(fn); }
    void SetPluginManager(PluginManager* mgr) { m_PluginMgr = mgr; }

    // 返回新建的面板；Media/Unknown 返回 nullptr，由调用方处理插件预览
    IFilePanel* Create(const std::string& path);

    // 所有权：所有文档面板容器都由 DocumentManager 持有
    std::vector<std::unique_ptr<LogicEditorPanel>>& Graphs() { return m_Graphs; }
    std::vector<std::unique_ptr<VideoEditorPanel>>& Videos() { return m_Videos; }
    std::vector<std::unique_ptr<AssetEditorPanel>>& Assets() { return m_Assets; }
    std::vector<std::unique_ptr<ProtocolEditorPanel>>& Protocols() { return m_Protocols; }
    std::vector<std::unique_ptr<RbtEditorPanel>>& RbtPanels() { return m_RbtPanels; }

private:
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
