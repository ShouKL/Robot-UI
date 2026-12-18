// ==========================================================================
// DocumentManager.cpp — 文档登记、新建分发与前进/后退实现
// ==========================================================================
#include "DocumentManager.h"

#include "..\editor\AssetEditor.h"
#include "IFilePanel.h"
#include "..\editor\LogicEditor.h"
#include "..\editor\ProtocolEditor.h"
#include "..\editor\RbtEditor.h"
#include "..\editor\VideoEditor.h"

#include <algorithm>
#include <cstring>
#include <filesystem>

DocumentManager::DocumentManager() = default;
DocumentManager::~DocumentManager() = default;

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

void DocumentManager::Register(IFilePanel* panel)
{
    if (!panel)
        return;
    auto it = std::find(m_Panels.begin(), m_Panels.end(), panel);
    if (it == m_Panels.end())
        m_Panels.push_back(panel);
}

IFilePanel* DocumentManager::Find(const std::string& path) const
{
    for (IFilePanel* p : m_Panels)
        if (p && p->PanelPath() == path)
            return p;
    return nullptr;
}

bool DocumentManager::Focus(const std::string& path)
{
    if (IFilePanel* p = Find(path))
    {
        p->Focus();
        return true;
    }
    return false;
}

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
        if (!std::filesystem::exists(std::filesystem::u8path(path), ec))
            p->Close();
    }
    m_Panels.erase(std::remove_if(m_Panels.begin(), m_Panels.end(),
        [](IFilePanel* p) { return !p; }), m_Panels.end());
}

void DocumentManager::SetShowYaml(bool v)
{
    m_ShowYaml = v;
    for (IFilePanel* p : m_Panels)
        if (p) p->SetShowYaml(v);
}

void DocumentManager::Activate(const std::string& path)
{
    m_Active = path;
    if (m_Navigating)
        return;
    if (m_History.empty() || m_Index < 0 || m_History[(size_t)m_Index] != path)
    {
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

std::string DocumentManager::GoBack()
{
    if (!CanGoBack()) return {};
    --m_Index;
    m_Navigating = true;
    return m_History[(size_t)m_Index];
}

std::string DocumentManager::GoForward()
{
    if (!CanGoForward()) return {};
    ++m_Index;
    m_Navigating = true;
    return m_History[(size_t)m_Index];
}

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
