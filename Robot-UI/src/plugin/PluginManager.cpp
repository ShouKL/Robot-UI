// ==========================================================================
// PluginManager.cpp — 原生插件宿主实现
// --------------------------------------------------------------------------
// ABI 契约见同目录 plugin_api.h
// 单插件加载在 Plugin.cpp（LoadLibrary + 版本闸门 + 注入）
// ==========================================================================
#include "PluginManager.h"
#include "Walnut/Image.h"
// 插件能力标志（RUI_PLUGIN_FLAG_SAFE_UNLOAD 等）
#include "..\..\..\plugins\sdk\rui_plugin.h"
#include "..\core\Core.h"
#include "..\runtime\RobotStateView.h"
#include "../graph/LogicGraphEditor.h"
#include "../graph/LogicGraph.h"
#include "..\model\Input.h"
#include "../runtime/InputRuntime.h"
#include "../runtime/Driver.h"
#include "../runtime/ChannelHub.h"
#include "..\ui\Style.h"
#include "implot.h"
#include "imgui_internal.h"
#include "Walnut/Application.h"
#include "..\core\Version.h"
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include "GLFW/glfw3native.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
namespace fs = std::filesystem;
PluginManager* PluginManager::s_Instance = nullptr;
// 当前构建配置名：plugins/<name>/<cfg>/ 里挑对应配置的插件
constexpr const char* kHostConfigName =
#if defined(WL_DEBUG)
"Debug";
#elif defined(WL_DIST)
"Dist";
#else
"Release";
#endif
// ==========================================================================
// 工具
// ==========================================================================
fs::path PluginManager::Utf8ToPath(const std::string& s)
{
    return fs::path(std::u8string(s.begin(), s.end()));
}
std::string PluginManager::PathToUtf8(const fs::path& path)
{
    const std::wstring wide = path.wstring();
    if (wide.empty())
        return {};
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), (int)wide.size(),
        nullptr, 0, nullptr, nullptr);
    if (size <= 0)
        return {};
    std::string out((size_t)size, '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), (int)wide.size(),
        out.data(), size, nullptr, nullptr);
    return out;
}
// 扩展 ID 允许 "foo.bar@1" 形式；比较/注册时只取基础 ID，版本单独校验。
static std::string ExtensionBaseId(const std::string& id)
{
    const size_t at = id.find('@');
    return at == std::string::npos ? id : id.substr(0, at);
}
static bool HasExtensionId(const std::vector<std::string>& list, const std::string& id)
{
    const std::string base = ExtensionBaseId(id);
    return std::any_of(list.begin(), list.end(),
        [&](const std::string& item) { return ExtensionBaseId(item) == base; });
}
static bool MatchChannelPattern(const std::string& pattern, const std::string& id)
{
    if (pattern == "*")
        return true;
    if (pattern.size() >= 2 && pattern.compare(pattern.size() - 2, 2, "/*") == 0)
        return id.rfind(pattern.substr(0, pattern.size() - 1), 0) == 0;
    return pattern == id;
}
static bool ChannelPermitted(const std::vector<std::string>& perms, bool write,
    const std::string& id)
{
    const std::string prefix = write ? "write:" : "read:";
    for (const auto& p : perms)
    {
        if (p.rfind(prefix, 0) != 0)
            continue;
        if (MatchChannelPattern(p.substr(prefix.size()), id))
            return true;
    }
    return false;
}
struct SampleStorage
{
    std::string id;
    std::vector<uint8_t> data;
};
static thread_local SampleStorage s_SampleStorage;
static void FillRuiSample(const channels::Snapshot& snap, RuiSample& out)
{
    s_SampleStorage.id = snap.id;
    s_SampleStorage.data = snap.data;
    out.channel = s_SampleStorage.id.c_str();
    out.type = (int32_t)snap.type;
    out.size = (uint32_t)s_SampleStorage.data.size();
    out.sequence = snap.sequence;
    out.timestamp_ns = snap.timestampNs;
    out.data = s_SampleStorage.data.empty() ? nullptr : s_SampleStorage.data.data();
}
static fs::path GetExeDirPath()
{
    wchar_t buffer[MAX_PATH] = {};
    ::GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    return fs::path(buffer).parent_path();
}
static char ToLowerAscii(unsigned char c)
{
    return static_cast<char>(std::tolower(c));
}
static void LogPluginError(const std::string& name, const std::string& error)
{
    WL_ERROR_TAG("PLUGIN", "{}: {}", name, error);
}
// ==========================================================================
// 构造 / 析构
// ==========================================================================
PluginManager::PluginManager()
{
    s_Instance = this;
    const fs::path exeDir = GetExeDirPath();
    // 插件可能位于三处，全部扫描（按优先级）：
    //   1. bin/<cfg>/plugins          —— 插件工程的构建输出（exeDir/../plugins）
    //   2. <exe>/plugins              —— 与可执行文件同目录（便携部署）
    //   3. <repo>/plugins             —— 仓库根，便于手工放置
    std::error_code ec;
    m_ScanDirs = {
        fs::absolute(exeDir / ".." / "plugins"),
        fs::absolute(exeDir / "plugins"),
        fs::absolute(exeDir / ".." / ".." / ".." / "plugins"),
    };
    // 主目录：第一个已存在且含 .ruiplug 的；否则第一个已存在的；否则新建第一个。
    fs::path dir;
    for (const auto& candidate : m_ScanDirs)
    {
        if (!fs::is_directory(candidate, ec))
            continue;
        if (dir.empty())
            dir = candidate;
        for (const auto& entry : fs::directory_iterator(candidate, ec))
        {
            if (ec)
                break;
            if (entry.is_regular_file(ec) &&
                entry.path().extension().string() == RUI_PLUGIN_FILE_EXTENSION)
            {
                dir = candidate;
                break;
            }
        }
    }
    if (dir.empty())
        dir = m_ScanDirs.front();
    m_Dir = PathToUtf8(dir);
    m_DataDir = PathToUtf8(dir / "data");
    fs::create_directories(dir, ec);
    m_HostApi.abi_version = RUI_PLUGIN_API_VERSION;
    m_HostApi.struct_size = (uint32_t)sizeof(RuiHostApi);
    m_HostApi.host_version = ROBOTUI_VERSION;
    m_HostApi.log = &PluginManager::ApiLog;
    m_HostApi.imgui_context = &PluginManager::ApiImGuiContext;
    m_HostApi.menu_add = &PluginManager::ApiMenuAdd;
    m_HostApi.menu_remove = &PluginManager::ApiMenuRemove;
    m_HostApi.window_add = &PluginManager::ApiWindowAdd;
    m_HostApi.window_remove = &PluginManager::ApiWindowRemove;
    m_HostApi.window_set_open = &PluginManager::ApiWindowSetOpen;
    m_HostApi.window_is_open = &PluginManager::ApiWindowIsOpen;
    m_HostApi.tick_add = &PluginManager::ApiTickAdd;
    m_HostApi.state_snapshot = &PluginManager::ApiStateSnapshot;
    m_HostApi.state_get = &PluginManager::ApiStateGet;
    m_HostApi.frame_toggle = &PluginManager::ApiFrameToggle;
    m_HostApi.frame_send_once = &PluginManager::ApiFrameSendOnce;
    m_HostApi.data_dir = &PluginManager::ApiDataDir;
    m_HostApi.workspace_dir = &PluginManager::ApiWorkspaceDir;
    m_HostApi.set_translator = &PluginManager::ApiSetTranslator;
    m_HostApi.font_reload = &PluginManager::ApiFontReload;
    m_HostApi.panel_rect = &PluginManager::ApiPanelRect;
    m_HostApi.panel_list = &PluginManager::ApiPanelList;
    m_HostApi.native_window = &PluginManager::ApiNativeWindow;
    m_HostApi.overlay_add = &PluginManager::ApiOverlayAdd;
    m_HostApi.overlay_remove = &PluginManager::ApiOverlayRemove;
    m_HostApi.window_set_size = &PluginManager::ApiWindowSetSize;
    m_HostApi.panel_at = &PluginManager::ApiPanelAt;
    m_HostApi.window_in_dock = &PluginManager::ApiWindowInDock;
    m_HostApi.window_set_visible = &PluginManager::ApiWindowSetVisible;
    m_HostApi.window_list_open = &PluginManager::ApiWindowListOpen;
    m_HostApi.panel_open_count = &PluginManager::ApiPanelOpenCount;
    m_HostApi.file_handler_add = &PluginManager::ApiFileHandlerAdd;
    m_HostApi.file_handler_remove = &PluginManager::ApiFileHandlerRemove;
    m_HostApi.texture_create = &PluginManager::ApiTextureCreate;
    m_HostApi.texture_update = &PluginManager::ApiTextureUpdate;
    m_HostApi.texture_destroy = &PluginManager::ApiTextureDestroy;
    m_HostApi.extension_export = &PluginManager::ApiExtensionExport;
    m_HostApi.extension_import = &PluginManager::ApiExtensionImport;
    m_HostApi.catalog_subscribe = &PluginManager::ApiCatalogSubscribe;
    m_HostApi.catalog_unsubscribe = &PluginManager::ApiCatalogUnsubscribe;
    m_HostApi.channel_subscribe = &PluginManager::ApiChannelSubscribe;
    m_HostApi.channel_unsubscribe = &PluginManager::ApiChannelUnsubscribe;
    m_HostApi.channel_publish = &PluginManager::ApiChannelPublish;
    m_HostApi.channel_write = &PluginManager::ApiChannelWrite;
    m_HostApi.protocol_provider_add = &PluginManager::ApiProtocolProviderAdd;
    m_HostApi.protocol_setting_get_string = &PluginManager::ApiProtocolSettingGetString;
    m_HostApi.protocol_setting_get_int = &PluginManager::ApiProtocolSettingGetInt;
    m_HostApi.protocol_setting_get_bool = &PluginManager::ApiProtocolSettingGetBool;
    m_HostApi.protocol_setting_set_string = &PluginManager::ApiProtocolSettingSetString;
    m_HostApi.protocol_setting_set_int = &PluginManager::ApiProtocolSettingSetInt;
    m_HostApi.protocol_setting_set_bool = &PluginManager::ApiProtocolSettingSetBool;
}
PluginManager::~PluginManager()
{
    UnloadAll();
    s_Instance = nullptr;
}
// ==========================================================================
// 目录 / 生命周期
// ==========================================================================
void PluginManager::SetPluginDirectory(const std::string& dir)
{
    m_Dir = dir;
    m_DataDir = (fs::path(dir) / "data").string();
    std::error_code ec;
    fs::create_directories(fs::path(m_DataDir), ec);
}
void PluginManager::ScanPlugins()
{
    UnloadAll();
    // 插件初始化前刷新共享的 ImPlot 上下文
    m_HostApi.implot_context = (void*)ImPlot::GetCurrentContext();
    std::error_code ec;
    // 诊断：把 exe 目录与每个候选目录的可见性写进日志（含 APP.log）
    WL_INFO_TAG("PLUGIN", "Exe dir: {}", PathToUtf8(GetExeDirPath()));
    for (const auto& candidate : m_ScanDirs)
    {
        const bool exists = fs::is_directory(candidate, ec);
        int ruplugCount = 0;
        if (exists)
        {
            for (const auto& entry : fs::directory_iterator(candidate, ec))
            {
                if (ec)
                    break;
                if (entry.is_regular_file(ec) &&
                    entry.path().extension().string() == RUI_PLUGIN_FILE_EXTENSION)
                    ++ruplugCount;
            }
        }
        WL_INFO_TAG("PLUGIN", "  candidate {} [{}] .ruiplug={}",
            PathToUtf8(candidate), exists ? "dir" : "missing", ruplugCount);
    }
    // 依次扫描所有候选目录；同名插件只取优先级最高的那份
    std::vector<fs::path> files;
    std::set<std::string> seen;
    // 插件的两种布局都支持：
    //   plugins/<name>.ruiplug          平铺（旧）
    //   plugins/<name>/<name>.ruiplug   每个插件一个文件夹（数据、说明都在里面）
    auto collectPlugin = [&](const fs::path& file) {
        std::string ext = file.extension().string();
        std::transform(ext.begin(), ext.end(), ext.begin(), ToLowerAscii);
        if (ext != RUI_PLUGIN_FILE_EXTENSION)
            return;
        std::string stem = file.stem().string();
        if (!seen.insert(stem).second)
            return;   // 同名插件已从更高优先级目录取过
        files.push_back(file);
        };
    for (const auto& dir : m_ScanDirs)
    {
        if (!fs::is_directory(dir, ec))
            continue;
        for (const auto& entry : fs::directory_iterator(dir, ec))
        {
            if (ec)
                break;
            if (entry.is_regular_file(ec))
            {
                collectPlugin(entry.path());
                continue;
            }
            if (!entry.is_directory(ec))
                continue;
            // 优先 plugins/<name>/<cfg>/<name>.ruiplug（Debug 与 Release 并存）
            bool foundForConfig = false;
            const fs::path cfgDir = entry.path() / kHostConfigName;
            if (fs::is_directory(cfgDir, ec))
            {
                for (const auto& inner : fs::directory_iterator(cfgDir, ec))
                {
                    if (ec) break;
                    if (!inner.is_regular_file(ec))
                        continue;
                    std::string ext = inner.path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), ToLowerAscii);
                    if (ext != RUI_PLUGIN_FILE_EXTENSION)
                        continue;
                    collectPlugin(inner.path());
                    foundForConfig = true;
                }
            }
            // 没有配置子目录时退回 plugins/<name>/<name>.ruiplug
            if (!foundForConfig)
            {
                for (const auto& inner : fs::directory_iterator(entry.path(), ec))
                {
                    if (ec) break;
                    if (inner.is_regular_file(ec))
                        collectPlugin(inner.path());
                }
            }
        }
    }
    std::sort(files.begin(), files.end());
    size_t initialized = 0;
    struct Pending
    {
        std::unique_ptr<Plugin> plugin;
        PluginInfo info;
        bool done = false;
    };
    std::vector<Pending> pending;
    std::set<std::string> availableExtensions;

    // 阶段 1：只 LoadSymbols / 读元数据，不执行 initializePlugin。
    for (const auto& file : files)
    {
        auto plugin = std::make_unique<Plugin>(file);
        if (!plugin->Load())
        {
            PluginInfo info;
            info.name = file.stem().string();
            info.path = PathToUtf8(file);
            info.error = plugin->LastError();
            LogPluginError(info.name, info.error);
            m_Entries.push_back(std::move(info));
            continue;
        }
        Pending p;
        p.info.name = plugin->Name();
        p.info.id = plugin->Id();
        p.info.author = plugin->Author();
        p.info.description = plugin->Description();
        p.info.compatibleVersion = plugin->CompatibleVersion();
        p.info.apiVersion = plugin->ApiVersion();
        p.info.path = PathToUtf8(file);
        p.info.provides = plugin->Provides();
        p.info.requiresIds = plugin->Requires();
        p.info.channels = plugin->Channels();
        p.plugin = std::move(plugin);
        pending.push_back(std::move(p));
    }

    // 阶段 2：按 provides/requires 拓扑初始化。
    // 依赖未满足的插件不初始化，避免“先加载的消费者看不到后加载的提供者”。
    bool progress = true;
    while (progress)
    {
        progress = false;
        for (auto& p : pending)
        {
            if (p.done)
                continue;
            bool ready = true;
            std::string missing;
            for (const auto& req : p.info.requiresIds)
            {
                const std::string base = ExtensionBaseId(req);
                if (!availableExtensions.count(base))
                {
                    ready = false;
                    missing = base;
                    break;
                }
            }
            if (!ready)
                continue;

            m_CurrentOwner = p.plugin->Name();
            m_CurrentOwnerPath = p.info.path;
            m_CurrentOwnerId = p.info.id;
            m_CurrentProvides = p.info.provides;
            m_CurrentRequires = p.info.requiresIds;
            m_CurrentChannels = p.info.channels;
            const bool ok = p.plugin->Initialize(ROBOTUI_VERSION, &m_HostApi,
                ImGui::GetCurrentContext());
            m_CurrentOwner.clear();
            m_CurrentOwnerPath.clear();
            m_CurrentOwnerId.clear();
            m_CurrentProvides.clear();
            m_CurrentRequires.clear();
            m_CurrentChannels.clear();
            p.info.initialized = ok;
            if (ok)
            {
                ++initialized;
                for (const auto& ext : p.info.provides)
                    availableExtensions.insert(ExtensionBaseId(ext));
                WL_INFO_TAG("PLUGIN", "Loaded plugin '{}' id='{}' ({})",
                    p.info.name, p.info.id, p.info.compatibleVersion);
                m_Plugins.push_back(std::move(p.plugin));
            }
            else
            {
                p.info.error = p.plugin->LastError();
                LogPluginError(p.info.name, p.info.error);
            }
            p.done = true;
            progress = true;
        }
    }
    for (auto& p : pending)
    {
        if (!p.done)
        {
            p.info.error = "missing extension dependency";
            for (const auto& req : p.info.requiresIds)
                if (!availableExtensions.count(ExtensionBaseId(req)))
                {
                    p.info.error += ": " + req;
                    break;
                }
            LogPluginError(p.info.name, p.info.error);
        }
        m_Entries.push_back(std::move(p.info));
    }    // 已废弃的插件名从停用表里清掉，避免无限增长
    for (auto it = m_Disabled.begin(); it != m_Disabled.end();)
    {
        const bool exists = std::any_of(m_Entries.begin(), m_Entries.end(),
            [&](const PluginInfo& e) { return e.name == *it; });
        it = exists ? std::next(it) : m_Disabled.erase(it);
    }
    NotifyPluginsChanged();
    WL_INFO_TAG("PLUGIN", "Scan finished: {} file(s), {} initialized, {} menu item(s), {} window(s)",
        m_Entries.size(), initialized, m_Menu.size(), m_Windows.size());
    // 语言包若在 .kernel 里被记成"停用"，启动时也要保持英文
    ApplyTranslatorState();
    // 恢复上次打开的插件窗口
    LoadWindowState();
}
void PluginManager::RefreshPlugins()
{
    UnloadAll();
    ScanPlugins();
}
void PluginManager::ReleaseTextures()
{
    for (auto& kv : m_Textures)
        delete static_cast<Walnut::Image*>(kv.second);
    m_Textures.clear();
}
void PluginManager::UnloadAll()
{
    // 先移除所有指向插件代码的回调，再 FreeLibrary，避免下一帧调用已卸载地址
    m_Overlays.clear();
    m_FileHandlers.clear();
    m_DockRequests.clear();
    m_PendingFocus.clear();
    m_Extensions.clear();
    m_ProtocolProviders.clear();
    m_ActiveProtocolDoc = nullptr;
    m_ActiveProtocolType.clear();
    m_ActiveProtocolPath.clear();
    ReleaseTextures();
    m_Plugins.clear();   // unique_ptr 析构 → shutdownPlugin + FreeLibrary
    m_Menu.clear();
    m_Windows.clear();
    m_Ticks.clear();
    m_Entries.clear();
    m_TranslatorFn = nullptr;
    m_TranslatorOwner.clear();
    SetTranslator(nullptr);
}
bool PluginManager::LoadPlugin(const std::string& path)
{
    // 原生插件没有「按文件热加载」的安全语义（initializePlugin 不可重入），
    // 这里退化为整目录重扫描。
    (void)path;
    RefreshPlugins();
    return !m_Entries.empty();
}
// 从磁盘加载单个插件文件并初始化；成功则进入 m_Plugins 与 m_Entries
bool PluginManager::LoadPluginFile(const std::filesystem::path& file)
{
    auto plugin = std::make_unique<Plugin>(file);
    if (!plugin->Load())
    {
        PluginInfo info;
        info.name = file.stem().string();
        info.path = PathToUtf8(file);
        info.error = plugin->LastError();
        LogPluginError(info.name, info.error);
        m_Entries.push_back(std::move(info));
        return false;
    }
    m_CurrentOwner = plugin->Name();
    m_CurrentOwnerPath = PathToUtf8(file);
    const bool ok = plugin->Initialize(ROBOTUI_VERSION, &m_HostApi, ImGui::GetCurrentContext());
    m_CurrentOwner.clear();
    m_CurrentOwnerPath.clear();
    PluginInfo info;
    info.name = plugin->Name();
    info.author = plugin->Author();
    info.description = plugin->Description();
    info.compatibleVersion = plugin->CompatibleVersion();
    info.apiVersion = plugin->ApiVersion();
    info.channels = plugin->Channels();
    info.path = PathToUtf8(file);
    info.initialized = ok;
    info.error = ok ? std::string() : plugin->LastError();
    if (ok)
    {
        WL_INFO_TAG("PLUGIN", "Loaded plugin '{}' ({})", info.name, info.compatibleVersion);
        m_Entries.push_back(std::move(info));
        m_Plugins.push_back(std::move(plugin));
        return true;
    }
    LogPluginError(info.name, info.error);
    m_Entries.push_back(std::move(info));
    return false;
}
// 真正卸载：清注册项 → shutdownPlugin → FreeLibrary
bool PluginManager::UnloadModule(const std::string& name)
{
    auto it = std::find_if(m_Plugins.begin(), m_Plugins.end(),
        [&](const auto& p) { return p && p->Name() == name; });
    if (it == m_Plugins.end())
        return false;
    // 扩展提供者被依赖时不能先卸载：先停/卸载消费者
    for (const auto& ext : m_Extensions)
    {
        if (ext.owner != name)
            continue;
        for (const auto& other : m_Plugins)
        {
            if (!other || other->Name() == name)
                continue;
            if (HasExtensionId(other->Requires(), ext.id))
            {
                WL_ERROR_TAG("PLUGIN", "无法卸载 {}：{} 仍依赖扩展 {}",
                    name, other->Name(), ext.id);
                return false;
            }
        }
    }
    // 1) 先清掉宿主侧所有指向该插件的回调，避免卸载后悬空调用
    m_Windows.erase(std::remove_if(m_Windows.begin(), m_Windows.end(),
        [&](const WindowEntry& w) { return w.owner == name; }),
        m_Windows.end());
    m_Ticks.erase(std::remove_if(m_Ticks.begin(), m_Ticks.end(),
        [&](const TickEntry& e) { return e.owner == name; }),
        m_Ticks.end());
    m_Overlays.erase(std::remove_if(m_Overlays.begin(), m_Overlays.end(),
        [&](const OverlayEntry& e) { return e.owner == name; }),
        m_Overlays.end());
    m_Menu.erase(std::remove_if(m_Menu.begin(), m_Menu.end(),
        [&](const MenuEntry& e) { return e.owner == name; }),
        m_Menu.end());
    m_FileHandlers.erase(std::remove_if(m_FileHandlers.begin(), m_FileHandlers.end(),
        [&](const FileHandlerEntry& e) { return e.owner == name; }),
        m_FileHandlers.end());
    m_Extensions.erase(std::remove_if(m_Extensions.begin(), m_Extensions.end(),
        [&](const ExtensionEntry& e) { return e.owner == name; }),
        m_Extensions.end());
    m_ProtocolProviders.erase(std::remove_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& e) { return e.owner == name; }),
        m_ProtocolProviders.end());
    channels::ChannelHub::Get().RemoveListenersByOwner(name);
    // 2) 翻译器若来自这个插件，必须连同函数指针一起清掉：
    //    只清 owner 会让 ApplyTranslatorState() 把野指针重新设成有效翻译器。
    if (m_TranslatorOwner == name)
    {
        m_TranslatorFn = nullptr;
        m_TranslatorOwner.clear();
        SetTranslator(nullptr);
    }
    // 3) 插件自己释放资源；随后 unique_ptr 析构 → FreeLibrary
    if ((*it)->IsInitialized())
        (*it)->Shutdown();
    m_Plugins.erase(it);
    // 4) entry 标记为未加载，保留 path 以便重新启用
    for (auto& e : m_Entries)
        if (e.name == name)
            e.initialized = false;
    WL_INFO_TAG("PLUGIN", "Plugin '{}' unloaded (module freed)", name);
    return true;
}
void PluginManager::UnloadPlugin(const std::string& name)
{
    DisablePlugin(name);
}
bool PluginManager::AnyStyleOwnerEnabled() const
{
    for (const auto& p : m_Plugins)
    {
        if (!p || !p->IsInitialized())
            continue;
        if (!p->HasFlag(RUI_PLUGIN_FLAG_OWNS_STYLE))
            continue;
        if (IsPluginEnabled(p->Name()))
            return true;
    }
    return false;
}
// 插件窗口的开关状态存在 <plugins>/window_state.txt，启动时恢复
void PluginManager::SaveWindowState()
{
    const std::string path = m_Dir + "/window_state.txt";
    if (path.empty())
        return;
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0)
        return;
    if (!f)
        return;
    for (const auto& w : m_Windows)
        if (w.open)
            std::fprintf(f, "%s\n", w.title.c_str());
    fclose(f);
}
void PluginManager::LoadWindowState()
{
    FILE* f = nullptr;
    if (fopen_s(&f, (m_Dir + "/window_state.txt").c_str(), "rb") != 0)
        return;
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        std::string title = line;
        while (!title.empty() && (title.back() == '\n' || title.back() == '\r'))
            title.pop_back();
        if (title.empty())
            continue;
        for (auto& w : m_Windows)
            if (w.title == title)
                w.open = true;
    }
    fclose(f);
}
void PluginManager::NotifyPluginsChanged()
{
    if (m_OnPluginsChanged)
        m_OnPluginsChanged();
}
// 允许用「显示名」或「.ruiplug 文件名」指定插件（名字含中文时环境变量不好传）
static std::string ResolvePluginKey(const std::vector<PluginInfo>& entries, const std::string& name)
{
    for (const auto& e : entries)
    {
        if (e.name == name)
            return name;
        if (!e.path.empty() && std::filesystem::path(e.path).stem().string() == name)
            return e.name;
    }
    return name;
}
void PluginManager::EnablePlugin(const std::string& rawName)
{
    const std::string name = ResolvePluginKey(m_Entries, rawName);
    m_Disabled.erase(name);
    // 之前被真正卸载过：重新从磁盘加载
    const bool loaded = std::any_of(m_Plugins.begin(), m_Plugins.end(),
        [&](const auto& p) { return p && p->Name() == name; });
    if (!loaded)
    {
        // 单个插件不能脱离 provides/requires 依赖图单独初始化；
        // 启用时整目录重扫，让宿主重新计算加载顺序。
        RefreshPlugins();
        return;
    }
    ApplyTranslatorState();
    NotifyPluginsChanged();
}
void PluginManager::DisablePlugin(const std::string& rawName)
{
    const std::string name = ResolvePluginKey(m_Entries, rawName);
    for (const auto& ext : m_Extensions)
    {
        if (ext.owner != name)
            continue;
        for (const auto& other : m_Plugins)
            if (other && other->Name() != name && HasExtensionId(other->Requires(), ext.id))
            {
                WL_ERROR_TAG("PLUGIN", "无法停用 {}：{} 仍依赖扩展 {}",
                    name, other->Name(), ext.id);
                return;
            }
    }
    m_Disabled.insert(name);
    // 声明了 SAFE_UNLOAD 的插件：真正卸载，归还内存
    for (const auto& p : m_Plugins)
    {
        if (p && p->Name() == name && p->HasFlag(RUI_PLUGIN_FLAG_SAFE_UNLOAD))
        {
            UnloadModule(name);
            break;
        }
    }
    ApplyTranslatorState();
    NotifyPluginsChanged();   // 停用后由宿主退回默认风格
}
void PluginManager::EnablePlugins(const std::vector<std::string>& names)
{
    if (names.empty())
    {
        m_Disabled.clear();
        return;
    }
    m_Disabled.clear();
    for (const auto& entry : m_Entries)
    {
        if (std::find(names.begin(), names.end(), entry.name) == names.end())
            m_Disabled.insert(entry.name);
    }
}
// ==========================================================================
// 查询
// ==========================================================================
bool PluginManager::IsPluginLoaded(const std::string& name) const
{
    const PluginInfo* info = GetPluginInfo(name);
    return info && info->initialized;
}
bool PluginManager::IsPluginEnabled(const std::string& name) const
{
    const PluginInfo* info = GetPluginInfo(name);
    if (!info || !info->initialized)
        return false;
    return m_Disabled.find(name) == m_Disabled.end();
}
PluginState PluginManager::GetPluginState(const std::string& name) const
{
    const PluginInfo* info = GetPluginInfo(name);
    if (!info)
        return PluginState::NotLoaded;
    // 被用户停用且已卸载：仍显示「已加载（停用）」，不要误报为错误
    if (!IsPluginEnabled(name))
        return PluginState::Loaded;
    if (!info->initialized)
        return PluginState::Error;
    return PluginState::Active;
}
const PluginInfo* PluginManager::GetPluginInfo(const std::string& name) const
{
    for (const auto& entry : m_Entries)
        if (entry.name == name)
            return &entry;
    return nullptr;
}
std::vector<std::string> PluginManager::GetPluginNames() const
{
    std::vector<std::string> names;
    names.reserve(m_Entries.size());
    for (const auto& entry : m_Entries)
        names.push_back(entry.name);
    return names;
}
std::vector<std::string> PluginManager::GetEnabledPluginNames() const
{
    std::vector<std::string> names;
    for (const auto& entry : m_Entries)
        if (entry.initialized && m_Disabled.find(entry.name) == m_Disabled.end())
            names.push_back(entry.name);
    return names;
}
void PluginManager::SetDisabledPlugins(const std::vector<std::string>& names)
{
    m_Disabled.clear();
    for (const auto& name : names)
        m_Disabled.insert(name);
    ApplyTranslatorState();
    NotifyPluginsChanged();
    WL_INFO_TAG("PLUGIN", "Restored plugin state: {} disabled", m_Disabled.size());
}
std::vector<std::string> PluginManager::GetDisabledPluginNames() const
{
    std::vector<std::string> names;
    for (const auto& entry : m_Entries)
        if (m_Disabled.find(entry.name) != m_Disabled.end())
            names.push_back(entry.name);
    return names;
}
bool PluginManager::IsOwnerActive(const std::string& owner) const
{
    if (owner.empty())
        return true;
    return m_Disabled.find(owner) == m_Disabled.end();
}
void PluginManager::BeginPluginCallback(const std::string& owner)
{
    m_CurrentOwner = owner;
    m_CurrentOwnerId.clear();
    m_CurrentChannels.clear();
    m_CurrentProvides.clear();
    m_CurrentRequires.clear();
    for (const auto& e : m_Entries)
    {
        if (e.name == owner)
        {
            m_CurrentOwnerId = e.id;
            m_CurrentChannels = e.channels;
            m_CurrentProvides = e.provides;
            m_CurrentRequires = e.requiresIds;
            break;
        }
    }
}
void PluginManager::EndPluginCallback()
{
    m_CurrentOwner.clear();
    m_CurrentOwnerId.clear();
    m_CurrentChannels.clear();
    m_CurrentProvides.clear();
    m_CurrentRequires.clear();
}
void PluginManager::ApplyTranslatorState()
{
    if (!m_TranslatorFn)
    {
        SetTranslator(nullptr);
        return;
    }
    const bool active = m_TranslatorOwner.empty() || IsOwnerActive(m_TranslatorOwner);
    SetTranslator(active ? m_TranslatorFn : nullptr);
}
// ==========================================================================
// 每帧
// ==========================================================================
void PluginManager::OnUpdate(float dt)
{
    for (auto& tick : m_Ticks)
    {
        if (!tick.callback || !IsOwnerActive(tick.owner))
            continue;
        tick.accum += dt;
        if (tick.interval > 0.0f && tick.accum < tick.interval)
            continue;
        tick.accum = 0.0f;
        BeginPluginCallback(tick.owner);
        tick.callback(tick.user, dt);
        EndPluginCallback();
    }
    channels::ChannelHub::Get().Dispatch();
}
void PluginManager::OnUIRender()
{
    for (auto& window : m_Windows)
    {
        if (!window.open || !window.draw || !IsOwnerActive(window.owner))
            continue;
        // 第一次打开：给一个居中、可用的浮动尺寸。
        // 否则新窗口是 0×0，Begin 返回 false，用户只看到空白标签页。
        if (m_PendingFocus.count(window.title) > 0)
        {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            // 插件可以用 window_set_size 提自己的尺寸，否则用默认值
            const float w = (window.wantW > 0.0f) ? window.wantW : 920.0f;
            const float h = (window.wantH > 0.0f) ? window.wantH : 620.0f;
            // FirstUseEver：用户调过的位置/尺寸会被 imgui.ini 记住，不再每帧覆盖
            ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
        }
        // 一次性停靠请求
        auto dockIt = m_DockRequests.find(window.title);
        if (dockIt != m_DockRequests.end())
        {
            ImGui::SetNextWindowDockID(dockIt->second, ImGuiCond_Always);
            m_DockRequests.erase(dockIt);
        }
        const bool wasOpen = window.open;
        int openFlag = window.open ? 1 : 0;
        const int stackBefore = ImGui::GetCurrentContext()->CurrentWindowStack.Size;
        const std::string savedOwnerPath = m_CurrentOwnerPath;
        BeginPluginCallback(window.owner);
        m_CurrentOwnerPath = window.ownerPath;
        if (ImGui::Begin(window.title.c_str(), &window.open))
            window.draw(window.user, &openFlag);
        ImGui::End();
        m_CurrentOwnerPath = savedOwnerPath;
        EndPluginCallback();
        // 从菜单/侧栏打开时把窗口提到前台
        if (m_PendingFocus.erase(window.title) > 0)
            ImGui::SetWindowFocus(window.title.c_str());
        // 用户点了关闭按钮 → 记住状态
        if (wasOpen && !window.open)
            SaveWindowState();
    }
    // 覆盖层：在所有窗口之后绘制（选区框、录制角标等）
    for (const auto& ov : m_Overlays)
    {
        if (ov.draw && IsOwnerActive(ov.owner))
        {
            BeginPluginCallback(ov.owner);
            m_CurrentOwnerPath = ov.ownerPath;
            ov.draw(ov.user);
            m_CurrentOwnerPath.clear();
            EndPluginCallback();
        }
    }
}
// 插件窗口的开关列表（宿主菜单里勾选）
// 某个插件注册的窗口标题（侧栏/详情里用来列开关）
std::vector<std::string> PluginManager::GetWindowsOf(const std::string& owner) const
{
    std::vector<std::string> out;
    for (const auto& w : m_Windows)
        if (w.owner == owner)
            out.push_back(w.title);
    return out;
}
// ==========================================================================
// 窗口控制
// ==========================================================================
void PluginManager::DockWindowToDock(const std::string& title, ImGuiID dockId)
{
    m_DockRequests[title] = dockId;
}
int PluginManager::ApiPanelOpenCount()
{
    if (!s_Instance || !s_Instance->m_PanelOpenCounter)
        return 0;
    return s_Instance->m_PanelOpenCounter();
}
int PluginManager::ApiWindowListOpen(const char** out, int cap)
{
    if (!s_Instance || !out || cap <= 0)
        return 0;
    int n = 0;
    for (const auto& w : s_Instance->m_Windows)
    {
        if (n >= cap) break;
        if (!s_Instance->m_CurrentOwner.empty() && w.owner != s_Instance->m_CurrentOwner)
            continue;
        if (w.open) out[n++] = w.title.c_str();
    }
    return n;
}
void PluginManager::ApiWindowSetVisible(const char* title, int visible)
{
    if (s_Instance) s_Instance->SetWindowVisible(title, visible != 0);
}
void PluginManager::SetWindowVisible(const char* title, bool visible)
{
    if (!title) return;
    for (auto& w : m_Windows)
        if (w.title == title) { w.visible = visible; return; }
}
int PluginManager::WindowInDock(const char* title, unsigned int rootDockId)
{
    return ApiWindowInDock(title, rootDockId);
}
int PluginManager::ApiWindowInDock(const char* title, unsigned int rootDockId)
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx || !title)
        return -1;
    ImGuiWindow* w = ImGui::FindWindowByName(title);
    if (!w)
        return -1;
    if (!w->DockNode)
        return 0;
    ImGuiDockNode* node = w->DockNode;
    while (node->ParentNode)
        node = node->ParentNode;
    return (node->ID == (ImGuiID)rootDockId) ? 1 : 0;
}
bool PluginManager::HasWindow(const char* title) const
{
    if (!title) return false;
    for (const auto& w : m_Windows)
        if (w.title == title) return true;
    return false;
}
void PluginManager::SetWindowOpen(const char* title, bool open)
{
    if (!title)
        return;
    for (auto& window : m_Windows)
        if (window.title == title)
        {
            window.open = open;
            if (open)
                m_PendingFocus.insert(window.title);   // 打开时置前
            SaveWindowState();                          // 记住开关状态
            return;
        }
}
bool PluginManager::IsWindowOpen(const char* title) const
{
    if (!title)
        return false;
    for (const auto& window : m_Windows)
        if (window.title == title)
            return window.open;
    return false;
}
std::vector<std::string> PluginManager::GetWindowTitles() const
{
    std::vector<std::string> titles;
    titles.reserve(m_Windows.size());
    for (const auto& window : m_Windows)
        titles.push_back(window.title);
    return titles;
}
// ==========================================================================
// 状态快照
// ==========================================================================
namespace {
    void PushValue(RuiStateSnapshot* out, int& count,
        const std::string& path, const std::string& label,
        double value, int kind)
    {
        if (!out || count >= RUI_PLUGIN_MAX_VALUES)
            return;
        RuiValueEntry& entry = out->values[count++];
        std::snprintf(entry.path, sizeof(entry.path), "%s", path.c_str());
        std::snprintf(entry.label, sizeof(entry.label), "%s", label.c_str());
        entry.value = value;
        entry.kind = kind;
        entry._pad = 0;
    }
} // namespace
int PluginManager::FillSnapshot(RuiStateSnapshot* out) const
{
    if (!out || out->struct_size != (uint32_t)sizeof(RuiStateSnapshot))
        return 0;
    out->value_count = 0;
    out->is_linked = (m_RobotState && m_RobotState->IsLinked()) ? 1 : 0;
    int count = 0;
    // ---- 手柄：当前链路的字段值（与驱动/面板同一份数据）----
    {
        std::map<std::string, float> fields;
        if (input::InputRuntime::Get().ApplyFirst(fields))
            for (const auto& kv : fields)
                PushValue(out, count, "gamepad/" + kv.first, kv.first, kv.second, 2);
    }
    // ---- 运行时输出：直接读驱动线程的真实输出（旧求值器已删除）----
    {
        const auto pipes = drive::RunningNames();
        if (!pipes.empty())
            for (const auto& kv : drive::GetOutputValuesNamed(pipes.front()))
            PushValue(out, count, "out/" + kv.first, kv.first, kv.second, 4);
        // 全局变量：取编辑器图里 visible 的那几个（只读展示）
        if (m_NGM)
            if (const LogicGraph* g = m_NGM->GetSelectedGraph())
                for (const auto& global : g->GetGlobals())
                    PushValue(out, count, "var/" + global.name, global.name, global.value, 3);
    }
    out->value_count = count;
    return count;
}
bool PluginManager::ReadPath(const std::string& path, double& value) const
{
    static thread_local RuiStateSnapshot snapshot{};
    snapshot.struct_size = (uint32_t)sizeof(RuiStateSnapshot);
    const int count = FillSnapshot(&snapshot);
    for (int i = 0; i < count; ++i)
    {
        if (path == snapshot.values[i].path)
        {
            value = snapshot.values[i].value;
            return true;
        }
    }
    return false;
}
// ==========================================================================
// 文件打开路由（v13）
// ==========================================================================
bool PluginManager::OpenFileWithPlugin(const std::string& utf8Path)
{
    if (utf8Path.empty())
        return false;
    // 后缀（小写，不含点）
    std::string ext;
    const size_t dot = utf8Path.find_last_of('.');
    if (dot != std::string::npos)
        ext = utf8Path.substr(dot + 1);
    for (auto& ch : ext)
        ch = (char)std::tolower((unsigned char)ch);
    if (ext.empty())
        return false;
    for (const auto& h : m_FileHandlers)
    {
        if (!IsOwnerActive(h.owner) || !h.open)
            continue;
        for (const auto& e : h.exts)
        {
            if (e == ext)
            {
                h.open(h.user, utf8Path.c_str());
                return true;
            }
        }
    }
    return false;
}

int PluginManager::ApiFileHandlerAdd(const char* exts, void (*open)(void*, const char*), void* user)
{
    if (!s_Instance || !exts || !open || !*exts)
        return -1;
    FileHandlerEntry e;
    e.owner = s_Instance->m_CurrentOwner;
    e.ownerPath = s_Instance->m_CurrentOwnerPath;
    e.open = open;
    e.user = user;
    // "mp4,mov , mkv" → {"mp4","mov","mkv"}
    std::string cur;
    for (const char* p = exts; ; ++p)
    {
        const bool end = (*p == '\0' || *p == ',');
        if (end)
        {
            while (!cur.empty() && (cur.front() == ' ' || cur.front() == '.'))
                cur.erase(cur.begin());
            while (!cur.empty() && cur.back() == ' ')
                cur.pop_back();
            for (auto& ch : cur)
                ch = (char)std::tolower((unsigned char)ch);
            if (!cur.empty())
                e.exts.push_back(cur);
            cur.clear();
            if (*p == '\0') break;
            continue;
        }
        cur.push_back(*p);
    }
    if (e.exts.empty())
        return -1;
    e.handle = s_Instance->m_NextHandle++;
    s_Instance->m_FileHandlers.push_back(std::move(e));
    return s_Instance->m_FileHandlers.back().handle;
}

void PluginManager::ApiFileHandlerRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& v = s_Instance->m_FileHandlers;
    v.erase(std::remove_if(v.begin(), v.end(),
        [&](const FileHandlerEntry& e) { return e.handle == handle; }), v.end());
}

// ==========================================================================
// 纹理（v13）：插件上交 RGBA8 像素，宿主负责上传
// ==========================================================================
// 句柄的语义：返回值直接当 ImTextureID 用，也就是 Vulkan descriptor set，
// 不是 Walnut::Image 对象指针（把它当纹理 ID 会画出噪声）。
void* PluginManager::ApiTextureCreate(int w, int h, const void* rgba)
{
    if (!s_Instance || w <= 0 || h <= 0)
        return nullptr;
    auto* img = new Walnut::Image((uint32_t)w, (uint32_t)h, Walnut::ImageFormat::RGBA, rgba);
    void* handle = (void*)img->GetDescriptorSet();
    if (!handle)
    {
        delete img;
        return nullptr;
    }
    s_Instance->m_Textures[handle] = img;
    return handle;
}

void PluginManager::ApiTextureUpdate(void* tex, int w, int h, const void* rgba)
{
    if (!s_Instance || !tex || w <= 0 || h <= 0 || !rgba)
        return;
    auto it = s_Instance->m_Textures.find(tex);
    if (it == s_Instance->m_Textures.end() || !it->second)
        return;
    auto* img = static_cast<Walnut::Image*>(it->second);
    if ((int)img->GetWidth() != w || (int)img->GetHeight() != h)
    {
        // 尺寸变了要重建纹理（descriptor set 会变，句柄随之失效）
        WL_WARN_TAG("PLUGIN", "纹理尺寸变化 {}x{} -> {}x{}，插件应重新创建", 
            img->GetWidth(), img->GetHeight(), w, h);
        return;
    }
    img->SetData(rgba);
}

void PluginManager::ApiTextureDestroy(void* tex)
{
    if (!s_Instance || !tex)
        return;
    auto it = s_Instance->m_Textures.find(tex);
    if (it == s_Instance->m_Textures.end())
        return;
    delete static_cast<Walnut::Image*>(it->second);
    s_Instance->m_Textures.erase(it);
}
int PluginManager::ApiExtensionExport(const char* id, uint32_t version, void* api)
{
    if (!s_Instance || !id || !*id || !api)
        return -1;
    if (s_Instance->m_CurrentOwner.empty() || s_Instance->m_CurrentOwnerId.empty())
    {
        WL_ERROR_TAG("PLUGIN", "extension_export 只能在 initializePlugin 内调用");
        return -1;
    }
    const std::string base = ExtensionBaseId(id);
    if (!HasExtensionId(s_Instance->m_CurrentProvides, base))
    {
        WL_ERROR_TAG("PLUGIN", "{} 未在 getPluginProvides 声明扩展 {}", s_Instance->m_CurrentOwnerId, base);
        return -1;
    }
    for (auto& e : s_Instance->m_Extensions)
    {
        if (ExtensionBaseId(e.id) != base)
            continue;
        if (e.owner != s_Instance->m_CurrentOwner)
        {
            WL_ERROR_TAG("PLUGIN", "扩展 {} 已被 {} 占用", base, e.owner);
            return -1;
        }
        e.id = base;
        e.version = version;
        e.api = api;
        return 0;
    }
    ExtensionEntry e;
    e.id = base;
    e.version = version;
    e.owner = s_Instance->m_CurrentOwner;
    e.api = api;
    s_Instance->m_Extensions.push_back(std::move(e));
    WL_INFO_TAG("PLUGIN", "{} 导出扩展 {} v{}", s_Instance->m_CurrentOwnerId, base, version);
    return 0;
}
void* PluginManager::ApiExtensionImport(const char* id, uint32_t minVersion, uint32_t* outVersion)
{
    if (outVersion) *outVersion = 0;
    if (!s_Instance || !id || !*id)
        return nullptr;
    if (s_Instance->m_CurrentOwnerId.empty())
        return nullptr;
    const std::string base = ExtensionBaseId(id);
    if (!HasExtensionId(s_Instance->m_CurrentRequires, base))
    {
        WL_ERROR_TAG("PLUGIN", "{} 未在 getPluginRequires 声明扩展 {}", s_Instance->m_CurrentOwnerId, base);
        return nullptr;
    }
    for (const auto& e : s_Instance->m_Extensions)
    {
        if (ExtensionBaseId(e.id) != base)
            continue;
        if (!s_Instance->IsOwnerActive(e.owner))
            return nullptr;
        if (e.version < minVersion)
        {
            WL_ERROR_TAG("PLUGIN", "扩展 {} 版本 {} < 要求的 {}", base, e.version, minVersion);
            return nullptr;
        }
        if (outVersion) *outVersion = e.version;
        return e.api;
    }
    WL_WARN_TAG("PLUGIN", "{} 引用未加载的扩展 {}", s_Instance->m_CurrentOwnerId, base);
    return nullptr;
}
int PluginManager::ApiCatalogSubscribe(void (*callback)(const RuiCatalogEvent*, void*), void* user)
{
    if (!s_Instance || !callback || s_Instance->m_CurrentOwnerId.empty())
        return 0;
    const std::string owner = s_Instance->m_CurrentOwnerId;
    auto listener = [callback, user](const channels::CatalogEvent& event)
    {
        RuiCatalogEvent out{};
        out.action = (int32_t)event.action;
        out.revision = event.revision;
        std::snprintf(out.meta.id, sizeof(out.meta.id), "%s", event.meta.id.c_str());
        std::snprintf(out.meta.unit, sizeof(out.meta.unit), "%s", event.meta.unit.c_str());
        std::snprintf(out.meta.description, sizeof(out.meta.description), "%s",
            event.meta.description.c_str());
        out.meta.type = (int32_t)event.meta.type;
        out.meta.kind = (int32_t)event.meta.kind;
        out.meta.nominal_hz = event.meta.nominalHz;
        out.meta.analog = event.meta.analog ? 1 : 0;
        out.meta.read_only = event.meta.readOnly ? 1 : 0;
        out.meta.has_range = event.meta.hasRange ? 1 : 0;
        out.meta.range_min = event.meta.rangeMin;
        out.meta.range_max = event.meta.rangeMax;
        out.meta.step = event.meta.step;
        out.meta.decimals = event.meta.decimals;
        std::string labels;
        for (const auto& e : event.meta.enums)
        {
            if (!labels.empty()) labels += ";";
            labels += std::to_string(e.value) + "=" + e.label;
        }
        std::snprintf(out.meta.enum_labels, sizeof(out.meta.enum_labels), "%s", labels.c_str());
        std::snprintf(out.meta.true_label, sizeof(out.meta.true_label), "%s", event.meta.trueLabel.c_str());
        std::snprintf(out.meta.false_label, sizeof(out.meta.false_label), "%s", event.meta.falseLabel.c_str());
        std::string attrs;
        for (const auto& kv : event.meta.attributes)
        {
            if (!attrs.empty()) attrs += ";";
            attrs += kv.first + "=" + kv.second;
        }
        std::snprintf(out.meta.attributes, sizeof(out.meta.attributes), "%s", attrs.c_str());
        callback(&out, user);
    };
    return channels::ChannelHub::Get().AddCatalogListener(std::move(listener), owner);
}
void PluginManager::ApiCatalogUnsubscribe(int token)
{
    channels::ChannelHub::Get().RemoveCatalogListener(token);
}
int PluginManager::ApiChannelSubscribe(const char* id, uint32_t minIntervalMs,
    void (*callback)(const RuiSample*, void*), void* user)
{
    if (!s_Instance || !id || !callback)
        return 0;
    if (s_Instance->m_CurrentOwnerId.empty())
        return 0;
    if (!ChannelPermitted(s_Instance->m_CurrentChannels, false, id))
    {
        WL_ERROR_TAG("PLUGIN", "{} 未声明读权限 {}", s_Instance->m_CurrentOwnerId, id);
        return 0;
    }
    const std::string owner = s_Instance->m_CurrentOwnerId;
    const std::string channel = id;
    auto listener = [callback, user](const channels::Snapshot& snap)
    {
        RuiSample sample = {};
        FillRuiSample(snap, sample);
        callback(&sample, user);
    };
    return channels::ChannelHub::Get().AddValueListener(channel, minIntervalMs,
        std::move(listener), owner);
}
void PluginManager::ApiChannelUnsubscribe(int token)
{
    channels::ChannelHub::Get().RemoveValueListener(token);
}
int PluginManager::ApiChannelPublish(const RuiSample* sample)
{
    if (!sample || !sample->channel || !s_Instance)
        return -1;
    const std::string id = sample->channel;
    const std::string prefix = "plugin/" + s_Instance->m_CurrentOwnerId + "/";
    if (s_Instance->m_CurrentOwnerId.empty() || id.rfind(prefix, 0) != 0)
    {
        WL_ERROR_TAG("PLUGIN", "channel_publish 只能写 {}*", prefix);
        return -1;
    }
    if (!ChannelPermitted(s_Instance->m_CurrentChannels, true, id))
    {
        WL_ERROR_TAG("PLUGIN", "{} 未声明写权限 {}", s_Instance->m_CurrentOwnerId, id);
        return -1;
    }
    if (sample->type < (int)RUI_VALUE_F64 || sample->type > (int)RUI_VALUE_EVENT)
        return -1;
    if (sample->size > 0 && !sample->data)
        return -1;
    const channels::Type type = (channels::Type)sample->type;
    if (!channels::ChannelHub::Get().PublishPlugin(id, type, {}, sample->data,
        sample->size, s_Instance->m_CurrentOwnerId))
        return -1;
    return 0;
}

int PluginManager::ApiChannelWrite(const RuiSample* sample)
{
    if (!sample || !sample->channel || !s_Instance)
        return -1;
    const std::string id = sample->channel;
    if (!ChannelPermitted(s_Instance->m_CurrentChannels, true, id))
    {
        WL_ERROR_TAG("PLUGIN", "{} 未声明写权限 {}", s_Instance->m_CurrentOwnerId, id);
        return -1;
    }
    if (sample->type < (int)RUI_VALUE_F64 || sample->type > (int)RUI_VALUE_EVENT)
        return -1;
    if (sample->size > 0 && !sample->data)
        return -1;
    const channels::Type type = (channels::Type)sample->type;
    std::string err;
    if (!channels::ChannelHub::Get().Write(id, type, sample->data, sample->size, &err))
    {
        WL_ERROR_TAG("PLUGIN", "channel_write {} 失败: {}", id, err);
        return -1;
    }
    return 0;
}
