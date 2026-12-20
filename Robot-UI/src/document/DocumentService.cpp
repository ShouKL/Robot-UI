// ============================================================================
// File   : Robot-UI/src/document/DocumentService.cpp
// Module : Document / Service
// Brief  : 实现 DocumentManager 的文档分类、面板创建与导航调度
// Details:
//   - Classify 按扩展名识别逻辑图、视频、协议、资产等 Type
//   - Create 工厂方法按类型实例化并注册对应编辑器面板
//   - 实现 CloseMissing、CloseAll、CaptureSession 及 64 步导航历史
// ============================================================================
#include "document/DocumentService.h"

#include "document/EditorRegistry.h"
#include "ui/editors/AssetEditor.h"
#include "document/IFileEditor.h"
#include "ui/editors/LogicEditor.h"
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProjectEditor.h"
#include "ui/editors/VideoEditor.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

DocumentManager::DocumentManager() = default;
DocumentManager::~DocumentManager() = default;

// ----------------------------------------------------------------------------
// 文件分类与面板查找
// ----------------------------------------------------------------------------
// 根据路径后缀名将文件归类为对应的编辑器文档类型
DocumentManager::Type DocumentManager::Classify(const std::string& path)
{
    auto ends = [&path](const char* ext) {
        const size_t n = std::strlen(ext);
        return path.size() > n && path.compare(path.size() - n, n, ext) == 0;
    };
    if (ends(".logic") || ends(".graph")) return Type::Logic;
    if (ends(".video")) return Type::Video;
    if (ends(".protocol") || ends(".rproto")) return Type::Protocol;
    if (ends(".input") || ends(".gamepad")) return Type::Input;
    if (ends(".stream")) return Type::Stream;
    if (ends(".rbt")) return Type::Rbt;
    if (ends(".png") || ends(".jpg") || ends(".jpeg") || ends(".bmp") ||
        ends(".gif") || ends(".tif") || ends(".tiff") || ends(".webp") ||
        ends(".mp4") || ends(".mov") || ends(".mkv") || ends(".avi") || ends(".webm"))
        return Type::Media;
    return Type::Unknown;
}

// 向面板集合登记非空面板实例并自动去重
void DocumentManager::Register(IFilePanel* panel)
{
    if (!panel)
        return;
    auto it = std::find(m_Panels.begin(), m_Panels.end(), panel);
    if (it == m_Panels.end())
        m_Panels.push_back(panel);
}

// 按文件路径遍历查找已注册的对应面板指针
IFilePanel* DocumentManager::Find(const std::string& path) const
{
    for (IFilePanel* p : m_Panels)
        if (p && p->PanelPath() == path)
            return p;
    return nullptr;
}

// 查找并聚焦指定路径的面板，未找到则返回 false
bool DocumentManager::Focus(const std::string& path)
{
    if (IFilePanel* p = Find(path))
    {
        p->Focus();
        return true;
    }
    return false;
}

// ----------------------------------------------------------------------------
// 生命周期与布局管理
// ----------------------------------------------------------------------------
// 关闭磁盘上已不存在文件的打开面板并清理空指针项
void DocumentManager::CloseMissing()
{
    for (IFilePanel* p : m_Panels)
    {
        if (!p || !p->IsOpen())
            continue;
        const std::string path = p->PanelPath();
        if (path.empty())
            continue;
        std::error_code ec;
        // 使用 u8path 将 UTF-8 路径转为系统编码以防非 ASCII 路径判存失效
        if (!std::filesystem::exists(std::filesystem::u8path(path), ec))
            p->Close();
    }
    m_Panels.erase(std::remove_if(m_Panels.begin(), m_Panels.end(),
        [](IFilePanel* p) { return !p; }), m_Panels.end());
}

// 注销并关闭所有已打开面板，同时重置激活与导航历史
void DocumentManager::CloseAll()
{
    for (IFilePanel* p : m_Panels)
    {
        if (!p)
            continue;
        // 关闭面板前先从编辑器注册表遗忘，避免悬空或残留状态
        filepanel::Forget(p);
        if (p->IsOpen())
            p->Close();
    }
    m_Active.clear();
    m_History.clear();
    m_Index = -1;
    m_Navigating = false;
}

// 为所有当前打开的面板重新请求停靠布局
void DocumentManager::RedockAll()
{
    for (IFilePanel* p : m_Panels)
        if (p && p->IsOpen())
            p->RequestDock();
}

// ----------------------------------------------------------------------------
// 会话与显示选项同步
// ----------------------------------------------------------------------------
// 采集当前打开文件列表及有效激活文件作为会话快照
DocumentManager::WorkspaceSession DocumentManager::CaptureSession() const
{
    WorkspaceSession s;
    for (IFilePanel* p : m_Panels)
        if (p && p->IsOpen() && !p->PanelPath().empty())
            s.openFiles.push_back(p->PanelPath());
    if (!m_Active.empty() &&
        std::find(s.openFiles.begin(), s.openFiles.end(), m_Active) != s.openFiles.end())
    {
        s.activeFile = m_Active;
    }
    return s;
}

// 更新全局 YAML 视图开关并同步至所有已注册面板
void DocumentManager::SetShowYaml(bool v)
{
    m_ShowYaml = v;
    for (IFilePanel* p : m_Panels)
        if (p) p->SetShowYaml(v);
}

// ----------------------------------------------------------------------------
// 激活与导航历史
// ----------------------------------------------------------------------------
// 设置当前激活文档并在非导航状态下追加访问历史
void DocumentManager::Activate(const std::string& path)
{
    m_Active = path;
    // 前进或后退触发的激活跳过历史记录写入，防止破坏游标
    if (m_Navigating)
        return;
    if (m_History.empty() || m_Index < 0 || m_History[(size_t)m_Index] != path)
    {
        // 位于历史中间位置产生新跳转时截断后方分支，并限制最多保留 64 条
        if (m_Index + 1 < (int)m_History.size())
            m_History.erase(m_History.begin() + m_Index + 1, m_History.end());
        m_History.push_back(path);
        m_Index = (int)m_History.size() - 1;
        if (m_History.size() > 64)
        {
            m_History.erase(m_History.begin());
            --m_Index;
        }
    }
}

// 历史游标后退一步并标记导航中状态，返回目标路径
std::string DocumentManager::GoBack()
{
    if (!CanGoBack()) return {};
    --m_Index;
    m_Navigating = true;
    return m_History[(size_t)m_Index];
}

// 历史游标前进一步并标记导航中状态，返回目标路径
std::string DocumentManager::GoForward()
{
    if (!CanGoForward()) return {};
    ++m_Index;
    m_Navigating = true;
    return m_History[(size_t)m_Index];
}

// ----------------------------------------------------------------------------
// 文档面板工厂
// ----------------------------------------------------------------------------
// 按文件类型创建并初始化对应面板，注入依赖后登记管理
IFilePanel* DocumentManager::Create(const std::string& path)
{
    switch (Classify(path))
    {
    case Type::Logic:
    {
        auto p = std::make_unique<LogicEditorPanel>();
        p->Open(path);
        p->SetShowYaml(m_ShowYaml);
        if (m_GraphAction) p->SetUiActionCb(m_GraphAction);
        IFilePanel* raw = p.get();
        Register(raw);
        m_Graphs.push_back(std::move(p));
        return raw;
    }
    case Type::Video:
    {
        auto p = std::make_unique<VideoEditorPanel>();
        // 需在 Open 加载前注入视频配置依赖，确保打开时可用
        if (m_VideoConfigurer) m_VideoConfigurer(p.get());
        p->Open(path);
        p->SetShowYaml(m_ShowYaml);
        IFilePanel* raw = p.get();
        Register(raw);
        m_Videos.push_back(std::move(p));
        return raw;
    }
    case Type::Protocol:
    {
        auto p = std::make_unique<ProtocolEditorPanel>();
        // 需在 Open 加载前注入 PluginManager 以支持协议解析
        if (m_PluginMgr) p->SetPluginManager(m_PluginMgr);
        p->Open(path);
        p->SetShowYaml(m_ShowYaml);
        IFilePanel* raw = p.get();
        Register(raw);
        m_Protocols.push_back(std::move(p));
        return raw;
    }
    case Type::Rbt:
    {
        auto p = std::make_unique<RbtEditorPanel>();
        p->Open(path);
        IFilePanel* raw = p.get();
        Register(raw);
        m_RbtPanels.push_back(std::move(p));
        return raw;
    }
    case Type::Input:
    case Type::Stream:
    {
        auto p = std::make_unique<AssetEditorPanel>();
        if (Classify(path) == Type::Input) p->OpenInput(path);
        else                               p->OpenStream(path);
        p->SetShowYaml(m_ShowYaml);
        IFilePanel* raw = p.get();
        Register(raw);
        m_Assets.push_back(std::move(p));
        return raw;
    }
    default:
        return nullptr;
    }
}
