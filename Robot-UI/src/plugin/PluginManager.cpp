// ============================================================================
// File   : Robot-UI/src/plugin/PluginManager.cpp
// Module : Plugin / Host
// Brief  : 实现插件扫描加载、依赖排序、生命周期管理及宿主 C API 通道写入分发
// Details:
//   - 实现 ScanPlugins()、LoadPlugin() 与 UnloadModule()，按依赖顺序初始化插件
//   - 在 OnUpdate() 与 OnUIRender() 中调度插件回调并驱动 ChannelHub::Dispatch()
//   - 实现 ApiChannelWrite() 等回调，校验读写权限并协同 protocol_runtime::Manager 停用协议
// ============================================================================
#include "plugin/PluginManager.h"
#include "platform/FileService.h"
#include "Walnut/Image.h"
#include "..\..\..\plugins\sdk\rui_plugin.h"
#include "core/Core.h"
#include "core/StringUtil.h"
#include "runtime/bus/RobotStateView.h"
#include "ui/editors/LogicGraphCanvas.h"
#include "model/LogicGraphModel.h"
#include "model/InputModel.h"
#include "runtime/input/InputRuntime.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "ui/common/Style.h"
#include <fstream>
#include "implot.h"
#include "imgui_internal.h"
#include "Walnut/Application.h"
#include "core/Version.h"
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include "GLFW/glfw3native.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 内部静态配置与工具函数
// ----------------------------------------------------------------------------
PluginManager* PluginManager::s_Instance = nullptr;
constexpr const char* kHostConfigName =
#if defined(WL_DEBUG)
"Debug";
#elif defined(WL_DIST)
"Dist";
#else
"Release";
#endif
fs::path PluginManager::Utf8ToPath(const std::string& s)
{
    return rui::Utf8Path(s);
}
std::string PluginManager::PathToUtf8(const fs::path& path)
{
    return rui::PathToUtf8(path);
}
// 截去扩展标识符中@之后的版本后缀以返回基础ID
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
// 按全通配、前缀通配或精确匹配规则校验通道ID
static bool MatchChannelPattern(const std::string& pattern, const std::string& id)
{
    if (pattern == "*")
        return true;
    if (pattern.size() >= 2 && pattern.compare(pattern.size() - 2, 2, "/*") == 0)
        return id.rfind(pattern.substr(0, pattern.size() - 1), 0) == 0;
    return pattern == id;
}
// 依据读写权限前缀与通道匹配规则判定插件是否拥有访问权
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
// 线程局部采样缓冲区，用于维持C接口RuiSample指针生命周期
struct SampleStorage
{
    std::string id;
    std::vector<uint8_t> data;
};
static thread_local SampleStorage s_SampleStorage;
// 将通道快照填充至RuiSample结构体并复用线程局部缓存
static void FillRuiSample(const channels::Snapshot& snap, RuiSample& out)
{
    // 复用thread_local缓存保存字符串与字节数组，指针仅在下次调用前有效
    s_SampleStorage.id = snap.id;
    s_SampleStorage.data = snap.data;
    out.channel = s_SampleStorage.id.c_str();
    out.type = (int32_t)snap.type;
    out.size = (uint32_t)s_SampleStorage.data.size();
    out.sequence = snap.sequence;
    out.timestamp_ns = snap.timestampNs;
    out.data = s_SampleStorage.data.empty() ? nullptr : s_SampleStorage.data.data();
}
// 通过Win32 API获取当前可执行文件所在目录的宽字符路径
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

// ----------------------------------------------------------------------------
// 生命周期管理与宿主API绑定
// ----------------------------------------------------------------------------
// 定位默认插件目录并初始化RuiHostApi宿主函数表
PluginManager::PluginManager()
{
    s_Instance = this;
    const fs::path exeDir = GetExeDirPath();
    std::error_code ec;
    m_ScanDirs = {
        fs::absolute(exeDir / ".." / "plugins"),
        fs::absolute(exeDir / "plugins"),
        fs::absolute(exeDir / ".." / ".." / ".." / "plugins"),
    };
    // 遍历候选目录并优先选用首个包含ruiplug文件的路径，否则回退首项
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
                FileService::PathToUtf8(entry.path().extension()) == RUI_PLUGIN_FILE_EXTENSION)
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
    // 填充C ABI版本与结构体尺寸后绑定所有宿主回调指针供插件初始化使用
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
// 析构时卸载全部已加载插件并清空全局单例指针
PluginManager::~PluginManager()
{
    UnloadAll();
    s_Instance = nullptr;
}
// 切换插件目录并确保对应data子目录存在
void PluginManager::SetPluginDirectory(const std::string& dir)
{
    m_Dir = dir;
    const fs::path dataPath = Utf8ToPath(dir) / L"data";
    std::error_code ec;
    fs::create_directories(dataPath, ec);
    m_DataDir = PathToUtf8(dataPath);
}

// ----------------------------------------------------------------------------
// 插件扫描加载与卸载
// ----------------------------------------------------------------------------
// 扫描候选目录、按扩展依赖顺序初始化插件并恢复翻译与窗口状态
void PluginManager::ScanPlugins()
{
    // 重新扫描前先完全卸载旧插件并刷新ImPlot当前上下文指针
    UnloadAll();
    m_HostApi.implot_context = (void*)ImPlot::GetCurrentContext();
    std::error_code ec;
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
                    FileService::PathToUtf8(entry.path().extension()) == RUI_PLUGIN_FILE_EXTENSION)
                    ++ruplugCount;
            }
        }
        WL_INFO_TAG("PLUGIN", "  candidate {} [{}] .ruiplug={}",
            PathToUtf8(candidate), exists ? "dir" : "missing", ruplugCount);
    }
    std::vector<fs::path> files;
    std::set<std::string> seen;
    // 按文件名stem去重并统一小写扩展名，防止不同目录重复加载同名插件
    auto collectPlugin = [&](const fs::path& file) {
        std::string ext = FileService::PathToUtf8(file.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), ToLowerAscii);
        if (ext != RUI_PLUGIN_FILE_EXTENSION)
            return;
        std::string stem = FileService::PathToUtf8(file.stem());
        if (!seen.insert(stem).second)
            return;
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
            // 子目录优先匹配当前构建配置目录Debug/Dist/Release，未命中再扫描根目录
            bool foundForConfig = false;
            const fs::path cfgDir = entry.path() / kHostConfigName;
            if (fs::is_directory(cfgDir, ec))
            {
                for (const auto& inner : fs::directory_iterator(cfgDir, ec))
                {
                    if (ec) break;
                    if (!inner.is_regular_file(ec))
                        continue;
                    std::string ext = FileService::PathToUtf8(inner.path().extension());
                    std::transform(ext.begin(), ext.end(), ext.begin(), ToLowerAscii);
                    if (ext != RUI_PLUGIN_FILE_EXTENSION)
                        continue;
                    collectPlugin(inner.path());
                    foundForConfig = true;
                }
            }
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

    for (const auto& file : files)
    {
        auto plugin = std::make_unique<Plugin>(file);
        if (!plugin->Load())
        {
            PluginInfo info;
            info.name = FileService::PathToUtf8(file.stem());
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

    // 使用多轮迭代拓扑解析扩展依赖，仅当所需基础扩展全部就绪后才执行初始化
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

            // 在Initialize期间临时注入当前插件归属上下文，供宿主注册回调记录owner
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
                // 初始化失败时按owner回滚该插件已注册的窗口、菜单、通道监听与翻译器
                const std::string& failedName = p.info.name;
                m_Windows.erase(std::remove_if(m_Windows.begin(), m_Windows.end(),
                    [&](const WindowEntry& w) { return w.owner == failedName; }), m_Windows.end());
                m_Ticks.erase(std::remove_if(m_Ticks.begin(), m_Ticks.end(),
                    [&](const TickEntry& e) { return e.owner == failedName; }), m_Ticks.end());
                m_Overlays.erase(std::remove_if(m_Overlays.begin(), m_Overlays.end(),
                    [&](const OverlayEntry& e) { return e.owner == failedName; }), m_Overlays.end());
                m_Menu.erase(std::remove_if(m_Menu.begin(), m_Menu.end(),
                    [&](const MenuEntry& e) { return e.owner == failedName; }), m_Menu.end());
                m_FileHandlers.erase(std::remove_if(m_FileHandlers.begin(), m_FileHandlers.end(),
                    [&](const FileHandlerEntry& e) { return e.owner == failedName; }), m_FileHandlers.end());
                m_Extensions.erase(std::remove_if(m_Extensions.begin(), m_Extensions.end(),
                    [&](const ExtensionEntry& e) { return e.owner == failedName; }), m_Extensions.end());
                m_ProtocolProviders.erase(std::remove_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
                    [&](const ProtocolProviderEntry& e) { return e.owner == failedName; }), m_ProtocolProviders.end());
                channels::ChannelHub::Get().RemoveListenersByOwner(p.info.id);
                channels::ChannelHub::Get().RemoveListenersByOwner(failedName);
                if (m_TranslatorOwner == failedName)
                {
                    m_TranslatorFn = nullptr;
                    m_TranslatorOwner.clear();
                    SetTranslator(nullptr);
                }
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
    }
    // 清理禁用列表中已不存在于本次扫描结果的陈旧插件名
    for (auto it = m_Disabled.begin(); it != m_Disabled.end();)
    {
        const bool exists = std::any_of(m_Entries.begin(), m_Entries.end(),
            [&](const PluginInfo& e) { return e.name == *it; });
        it = exists ? std::next(it) : m_Disabled.erase(it);
    }
    NotifyPluginsChanged();
    WL_INFO_TAG("PLUGIN", "Scan finished: {} file(s), {} initialized, {} menu item(s), {} window(s)",
        m_Entries.size(), initialized, m_Menu.size(), m_Windows.size());
    ApplyTranslatorState();
    LoadWindowState();
}
// 卸载现有全部插件后重新执行目录扫描与加载
void PluginManager::RefreshPlugins()
{
    UnloadAll();
    ScanPlugins();
}
// 释放插件申请的所有Walnut::Image纹理对象并清空映射表
void PluginManager::ReleaseTextures()
{
    for (auto& kv : m_Textures)
        delete static_cast<Walnut::Image*>(kv.second);
    m_Textures.clear();
}
// 按依赖逆序停止协议运行时、注销回调与资源后销毁插件实例
void PluginManager::UnloadAll()
{
    // 先停止全部协议运行时并移除通道监听器，避免卸载插件后产生悬空回调
    protocol_runtime::Manager::Get().StopAll();
    for (const auto& p : m_Plugins)
    {
        if (!p)
            continue;
        channels::ChannelHub::Get().RemoveListenersByOwner(p->Id());
        channels::ChannelHub::Get().RemoveListenersByOwner(p->Name());
    }
    for (const auto& e : m_Entries)
    {
        if (!e.id.empty())
            channels::ChannelHub::Get().RemoveListenersByOwner(e.id);
        if (!e.name.empty())
            channels::ChannelHub::Get().RemoveListenersByOwner(e.name);
    }
    m_Overlays.clear();
    m_FileHandlers.clear();
    m_DockRequests.clear();
    m_PendingFocus.clear();
    m_Extensions.clear();
    m_ProtocolProviders.clear();
    m_ActiveProtocolDoc = nullptr;
    m_ActiveProtocolType.clear();
    m_ActiveProtocolPath.clear();
    m_Menu.clear();
    m_Windows.clear();
    m_Ticks.clear();
    // 先清空全局翻译器回调再释放m_Plugins，防止插件卸载后残留悬空函数指针
    m_TranslatorFn = nullptr;
    m_TranslatorOwner.clear();
    SetTranslator(nullptr);
    // 先销毁插件实例再调用ReleaseTextures，确保插件析构期间纹理句柄仍有效
    m_Plugins.clear();
    ReleaseTextures();
    m_Entries.clear();
}
// 忽略单文件路径参数并触发全量插件刷新，返回是否存在有效插件条目
bool PluginManager::LoadPlugin(const std::string& path)
{
    (void)path;
    RefreshPlugins();
    return !m_Entries.empty();
}

// ----------------------------------------------------------------------------
// 模块卸载与状态持久化
// ----------------------------------------------------------------------------
// 校验扩展依赖并停止关联协议后安全卸载指定插件模块
bool PluginManager::UnloadModule(const std::string& name)
{
    auto it = std::find_if(m_Plugins.begin(), m_Plugins.end(),
        [&](const auto& p) { return p && p->Name() == name; });
    if (it == m_Plugins.end())
        return false;
    // 若仍有其他插件依赖该模块提供的扩展则拒绝卸载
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
    // 先停止关联协议运行时实例再清理各注册表和监听器
    std::vector<std::string> ownedProtoTypes;
    for (const auto& pp : m_ProtocolProviders)
        if (pp.owner == name)
            ownedProtoTypes.push_back(pp.type);
    for (const auto& pt : ownedProtoTypes)
        protocol_runtime::Manager::Get().StopByType(pt);
    const std::string pluginId = (*it)->Id();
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
    channels::ChannelHub::Get().RemoveListenersByOwner(pluginId);
    channels::ChannelHub::Get().RemoveListenersByOwner(name);
    if (m_TranslatorOwner == name)
    {
        m_TranslatorFn = nullptr;
        m_TranslatorOwner.clear();
        SetTranslator(nullptr);
    }
    // 须先调用 Shutdown 再移除插件实例以防悬空引用
    if ((*it)->IsInitialized())
        (*it)->Shutdown();
    m_Plugins.erase(it);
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
// 检查是否存在已初始化且处于启用状态的样式宿主插件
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
// 将当前处于打开状态的插件窗口标题持久化到 window_state.txt
void PluginManager::SaveWindowState()
{
    if (m_Dir.empty())
        return;
    // 转换 UTF-8 路径并以二进制截断模式覆盖写入状态文件
    std::ofstream f(Utf8ToPath(m_Dir) / "window_state.txt", std::ios::binary | std::ios::trunc);
    if (!f.is_open())
        return;
    for (const auto& w : m_Windows)
        if (w.open)
            f << w.title << '\n';
}
// 从 window_state.txt 读取记录并恢复对应窗口打开状态
void PluginManager::LoadWindowState()
{
    if (m_Dir.empty())
        return;
    std::ifstream f(Utf8ToPath(m_Dir) / "window_state.txt", std::ios::binary);
    if (!f.is_open())
        return;
    std::string title;
    while (std::getline(f, title))
    {
        // 二进制读取时手动剥离 CRLF 换行符以兼容跨平台格式
        while (!title.empty() && (title.back() == '\n' || title.back() == '\r'))
            title.pop_back();
        if (title.empty())
            continue;
        for (auto& w : m_Windows)
            if (w.title == title)
                w.open = true;
    }
}
void PluginManager::NotifyPluginsChanged()
{
    if (m_OnPluginsChanged)
        m_OnPluginsChanged();
}

// ----------------------------------------------------------------------------
// 插件启停与状态管理
// ----------------------------------------------------------------------------
// 将插件名或动态库文件主干名解析为统一的插件注册键名
static std::string ResolvePluginKey(const std::vector<PluginInfo>& entries, const std::string& name)
{
    for (const auto& e : entries)
    {
        if (e.name == name)
            return name;
        // 兼容按动态库文件主干名传入的调用并统一转 UTF-8 匹配
        if (!e.path.empty() && FileService::PathToUtf8(std::filesystem::u8path(e.path).stem()) == name)
            return e.name;
    }
    return name;
}
// 启用指定插件并在其尚未加载时触发全量插件刷新
void PluginManager::EnablePlugin(const std::string& rawName)
{
    const std::string name = ResolvePluginKey(m_Entries, rawName);
    m_Disabled.erase(name);
    const bool loaded = std::any_of(m_Plugins.begin(), m_Plugins.end(),
        [&](const auto& p) { return p && p->Name() == name; });
    if (!loaded)
    {
        RefreshPlugins();
        return;
    }
    ApplyTranslatorState();
    NotifyPluginsChanged();
}
// 校验依赖并停止关联协议后停用插件，带安全标志时卸载模块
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
    std::vector<std::string> ownedProtoTypes;
    for (const auto& pp : m_ProtocolProviders)
        if (pp.owner == name)
            ownedProtoTypes.push_back(pp.type);
    for (const auto& pt : ownedProtoTypes)
        protocol_runtime::Manager::Get().StopByType(pt);
    m_Disabled.insert(name);
    for (const auto& p : m_Plugins)
    {
        // 仅带 RUI_PLUGIN_FLAG_SAFE_UNLOAD 标志的插件在停用时立即卸载
        if (p && p->Name() == name && p->HasFlag(RUI_PLUGIN_FLAG_SAFE_UNLOAD))
        {
            UnloadModule(name);
            break;
        }
    }
    ApplyTranslatorState();
    NotifyPluginsChanged();
}
// 按白名单批量启用插件，传入空列表时清空所有禁用记录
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
// 综合初始化结果、错误描述与禁用集合推导插件生命周期状态
PluginState PluginManager::GetPluginState(const std::string& name) const
{
    const PluginInfo* info = GetPluginInfo(name);
    if (!info)
        return PluginState::NotLoaded;
    const bool disabled = m_Disabled.find(name) != m_Disabled.end();
    if (!info->initialized)
        // 未初始化但无错误信息且在禁用集合内时判定为已加载未激活
        return (disabled && info->error.empty()) ? PluginState::Loaded : PluginState::Error;
    if (disabled)
        return PluginState::Loaded;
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
// 批量恢复禁用插件集合并停止其关联协议，随后刷新翻译器状态
void PluginManager::SetDisabledPlugins(const std::vector<std::string>& names)
{
    m_Disabled.clear();
    for (const auto& name : names)
    {
        std::vector<std::string> ownedProtoTypes;
        for (const auto& pp : m_ProtocolProviders)
            if (pp.owner == name)
                ownedProtoTypes.push_back(pp.type);
        for (const auto& pt : ownedProtoTypes)
            protocol_runtime::Manager::Get().StopByType(pt);
        m_Disabled.insert(name);
    }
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

// ----------------------------------------------------------------------------
// 回调上下文与帧调度渲染
// ----------------------------------------------------------------------------
// 切换当前回调上下文为指定插件并填充其 ID 与通道权限信息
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
// 清空当前活跃插件回调上下文信息以防权限越界复用
void PluginManager::EndPluginCallback()
{
    m_CurrentOwner.clear();
    m_CurrentOwnerId.clear();
    m_CurrentChannels.clear();
    m_CurrentProvides.clear();
    m_CurrentRequires.clear();
}
// 依据当前翻译插件的注册与启用状态更新全局翻译器回调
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
// 驱动活跃插件的定时 Tick 回调并派发 ChannelHub 异步消息
void PluginManager::OnUpdate(float dt)
{
    // 提前拷贝回调字段并保存外层路径，防止回调重入或容器变更失效
    for (size_t i = 0; i < m_Ticks.size(); ++i)
    {
        if (!m_Ticks[i].callback || !IsOwnerActive(m_Ticks[i].owner))
            continue;
        m_Ticks[i].accum += dt;
        if (m_Ticks[i].interval > 0.0f && m_Ticks[i].accum < m_Ticks[i].interval)
            continue;
        m_Ticks[i].accum = 0.0f;
        const std::string owner = m_Ticks[i].owner;
        const std::string ownerPath = m_Ticks[i].ownerPath;
        auto cb = m_Ticks[i].callback;
        void* user = m_Ticks[i].user;
        const std::string savedOwnerPath = m_CurrentOwnerPath;
        BeginPluginCallback(owner);
        m_CurrentOwnerPath = ownerPath;
        cb(user, dt);
        m_CurrentOwnerPath = savedOwnerPath;
        EndPluginCallback();
    }
    channels::ChannelHub::Get().Dispatch();
}
// 渲染插件注册的可见 ImGui 窗口与全局叠加层并同步开关状态
void PluginManager::OnUIRender()
{
    // 使用索引遍历并提前拷贝窗口元数据以兼容回调内修改窗口列表
    for (size_t i = 0; i < m_Windows.size(); ++i)
    {
        if (!m_Windows[i].open || !m_Windows[i].visible || !m_Windows[i].draw ||
            !IsOwnerActive(m_Windows[i].owner))
            continue;
        const int handle = m_Windows[i].handle;
        const std::string title = m_Windows[i].title;
        const std::string owner = m_Windows[i].owner;
        const std::string ownerPath = m_Windows[i].ownerPath;
        auto drawFn = m_Windows[i].draw;
        void* user = m_Windows[i].user;
        // 待聚焦窗口先定位至主视口中心并设定首次默认尺寸
        if (m_PendingFocus.count(title) > 0)
        {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f,
                vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                ImGuiCond_Always, ImVec2(0.5f, 0.5f));
            const float w = (m_Windows[i].wantW > 0.0f) ? m_Windows[i].wantW : 920.0f;
            const float h = (m_Windows[i].wantH > 0.0f) ? m_Windows[i].wantH : 620.0f;
            ImGui::SetNextWindowSize(ImVec2(w, h), ImGuiCond_FirstUseEver);
        }
        // 消费一次性停靠请求并通过 ImGuiCond_Always 绑定目标 DockID
        auto dockIt = m_DockRequests.find(title);
        if (dockIt != m_DockRequests.end())
        {
            ImGui::SetNextWindowDockID(dockIt->second, ImGuiCond_Always);
            m_DockRequests.erase(dockIt);
        }
        const bool wasOpen = m_Windows[i].open;
        bool openBool = m_Windows[i].open;
        int openFlag = openBool ? 1 : 0;
        const std::string savedOwnerPath = m_CurrentOwnerPath;
        BeginPluginCallback(owner);
        m_CurrentOwnerPath = ownerPath;
        // ImGui 要求 Begin 与 End 严格成对调用，即使折叠也须配对结束
        if (ImGui::Begin(title.c_str(), &openBool))
            drawFn(user, &openFlag);
        ImGui::End();
        m_CurrentOwnerPath = savedOwnerPath;
        EndPluginCallback();
        // 合并 ImGui 关闭按钮与插件内关闭标记并按句柄回写开关状态
        const bool finalOpen = openBool && (openFlag != 0);
        for (auto& w : m_Windows)
        {
            if (w.handle == handle)
            {
                w.open = finalOpen;
                break;
            }
        }
        if (m_PendingFocus.erase(title) > 0)
            ImGui::SetWindowFocus(title.c_str());
        if (wasOpen && !finalOpen)
            SaveWindowState();
    }
    // 拷贝叠加层列表后逐项渲染以支持回调期间安全修改原容器
    const auto overlays = m_Overlays;
    for (const auto& ov : overlays)
    {
        if (ov.draw && IsOwnerActive(ov.owner))
        {
            const std::string savedOwnerPath = m_CurrentOwnerPath;
            BeginPluginCallback(ov.owner);
            m_CurrentOwnerPath = ov.ownerPath;
            ov.draw(ov.user);
            m_CurrentOwnerPath = savedOwnerPath;
            EndPluginCallback();
        }
    }
}

// ----------------------------------------------------------------------------
// 窗口与停靠管理接口
// ----------------------------------------------------------------------------
std::vector<std::string> PluginManager::GetWindowsOf(const std::string& owner) const
{
    std::vector<std::string> out;
    for (const auto& w : m_Windows)
        if (w.owner == owner)
            out.push_back(w.title);
    return out;
}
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
// 向插件 C 接口导出当前打开窗口标题列表并按当前插件过滤
int PluginManager::ApiWindowListOpen(const char** out, int cap)
{
    if (!s_Instance || !out || cap <= 0)
        return 0;
    int n = 0;
    for (const auto& w : s_Instance->m_Windows)
    {
        if (n >= cap) break;
        // 处于插件回调上下文中时仅返回归属于当前插件的窗口标题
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
// 查询指定 ImGui 窗口是否挂载在给定根停靠节点下
int PluginManager::ApiWindowInDock(const char* title, unsigned int rootDockId)
{
    // 沿 DockNode 父链上溯至根节点比对 ID，无上下文或窗口返回 -1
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
// 设置指定窗口的开关状态，打开时请求聚焦并持久化窗口状态
void PluginManager::SetWindowOpen(const char* title, bool open)
{
    if (!title)
        return;
    for (auto& window : m_Windows)
        if (window.title == title)
        {
            window.open = open;
            if (open)
                m_PendingFocus.insert(window.title);
            SaveWindowState();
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

// ----------------------------------------------------------------------------
// 状态快照采集与路径读取
// ----------------------------------------------------------------------------
namespace {
    // 向状态快照追加一条数值条目并在越界时安全忽略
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
}
// 采集手柄输入、驱动输出与逻辑图全局变量填充状态快照
int PluginManager::FillSnapshot(RuiStateSnapshot* out) const
{
    // 通过 struct_size 校验插件与宿主间的 ABI 结构体版本
    if (!out || out->struct_size != (uint32_t)sizeof(RuiStateSnapshot))
        return 0;
    out->value_count = 0;
    out->is_linked = (m_RobotState && m_RobotState->IsLinked()) ? 1 : 0;
    int count = 0;
    {
        std::map<std::string, float> fields;
        // 仅读取首个活跃输入设备的字段并以 gamepad/ 前缀导出
        if (input::InputRuntime::Get().ApplyFirst(fields))
            for (const auto& kv : fields)
                PushValue(out, count, "gamepad/" + kv.first, kv.first, kv.second, 2);
    }
    {
        // 驱动输出仅取首个运行中管线，逻辑图仅取当前选中图全局变量
        const auto pipes = drive::RunningNames();
        if (!pipes.empty())
            for (const auto& kv : drive::GetOutputValuesNamed(pipes.front()))
            PushValue(out, count, "out/" + kv.first, kv.first, kv.second, 4);
        if (m_NGM)
            if (const LogicGraph* g = m_NGM->GetSelectedGraph())
                for (const auto& global : g->GetGlobals())
                    PushValue(out, count, "var/" + global.name, global.name, global.value, 3);
    }
    out->value_count = count;
    return count;
}
// 按路径查询当前状态快照中的对应数值
bool PluginManager::ReadPath(const std::string& path, double& value) const
{
    // 使用 thread_local 快照缓冲避免高频查询时重复栈分配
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

// ----------------------------------------------------------------------------
// 文件处理器注册与分发
// ----------------------------------------------------------------------------
// 根据 UTF-8 文件路径扩展名匹配活跃插件处理器并打开文件
bool PluginManager::OpenFileWithPlugin(const std::string& utf8Path)
{
    if (utf8Path.empty())
        return false;
    std::string ext;
    const size_t dot = utf8Path.find_last_of('.');
    if (dot != std::string::npos)
        ext = rui::ToLower(utf8Path.substr(dot + 1));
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

// 为当前加载插件注册逗号分隔的扩展名列表并返回句柄
int PluginManager::ApiFileHandlerAdd(const char* exts, void (*open)(void*, const char*), void* user)
{
    if (!s_Instance || !exts || !open || !*exts)
        return -1;
    FileHandlerEntry e;
    e.owner = s_Instance->m_CurrentOwner;
    e.ownerPath = s_Instance->m_CurrentOwnerPath;
    e.open = open;
    e.user = user;
    std::string cur;
    for (const char* p = exts; ; ++p)
    {
        const bool end = (*p == '\0' || *p == ',');
        if (end)
        {
            // 规范化扩展名：去除空白、前导点号并统一转为小写
            cur = rui::ToLower(rui::Trim(cur));
            while (!cur.empty() && cur.front() == '.')
                cur.erase(cur.begin());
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

// 按句柄注销已注册的插件文件处理器
void PluginManager::ApiFileHandlerRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& v = s_Instance->m_FileHandlers;
    v.erase(std::remove_if(v.begin(), v.end(),
        [&](const FileHandlerEntry& e) { return e.handle == handle; }), v.end());
}

// ----------------------------------------------------------------------------
// 插件纹理资源管理
// ----------------------------------------------------------------------------
// 创建 RGBA 格式 Walnut::Image 纹理并返回描述符句柄
void* PluginManager::ApiTextureCreate(int w, int h, const void* rgba)
{
    if (!s_Instance || w <= 0 || h <= 0)
        return nullptr;
    auto* img = new Walnut::Image((uint32_t)w, (uint32_t)h, Walnut::ImageFormat::RGBA, rgba);
    // 以 ImGui 描述符指针作为句柄并在 m_Textures 中托管生命周期
    void* handle = (void*)img->GetDescriptorSet();
    if (!handle)
    {
        delete img;
        return nullptr;
    }
    s_Instance->m_Textures[handle] = img;
    return handle;
}

// 原地更新已有插件纹理的像素数据，尺寸不匹配时拒绝更新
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
        WL_WARN_TAG("PLUGIN", "纹理尺寸变化 {}x{} -> {}x{}，插件应重新创建",
            img->GetWidth(), img->GetHeight(), w, h);
        return;
    }
    img->SetData(rgba);
}

// 销毁指定句柄对应的 Walnut::Image 并从纹理表移除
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

// ----------------------------------------------------------------------------
// 插件扩展接口导出与导入
// ----------------------------------------------------------------------------
// 在初始化阶段校验声明后向宿主注册或更新插件导出接口
int PluginManager::ApiExtensionExport(const char* id, uint32_t version, void* api)
{
    if (!s_Instance || !id || !*id || !api)
        return -1;
    // 仅允许在 initializePlugin 上下文中导出且须匹配所有者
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
        // 同一基础扩展 ID 不允许被其他插件跨属主覆盖注册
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
// 校验依赖声明与最低版本要求后导入活跃插件的扩展接口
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
        // 即使扩展已注册，若提供方当前非活跃状态仍拒绝导入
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

// ----------------------------------------------------------------------------
// 通道目录与数据订阅发布
// ----------------------------------------------------------------------------
// 向 ChannelHub 订阅通道目录变更并转为 C ABI 事件回调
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
        // 将枚举项与属性字典拼接为分号分隔的 key=value 字符串以兼容 C ABI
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
// 按订阅令牌取消通道目录变更监听
void PluginManager::ApiCatalogUnsubscribe(int token)
{
    channels::ChannelHub::Get().RemoveCatalogListener(token);
}
// 校验读权限后向 ChannelHub 订阅指定通道数值样本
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
// 按订阅令牌取消通道数值样本监听
void PluginManager::ApiChannelUnsubscribe(int token)
{
    channels::ChannelHub::Get().RemoveValueListener(token);
}
// 校验命名空间与写权限后以当前插件名义发布通道数据
int PluginManager::ApiChannelPublish(const RuiSample* sample)
{
    if (!sample || !sample->channel || !s_Instance)
        return -1;
    const std::string id = sample->channel;
    const std::string prefix = "plugin/" + s_Instance->m_CurrentOwnerId + "/";
    // 强制要求发布通道必须位于 plugin/<ownerId>/ 命名空间下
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

// 校验写权限与样本合法性后向指定通道写入控制或状态数据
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
