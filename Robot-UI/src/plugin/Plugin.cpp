// ==========================================================================
// Plugin.cpp — 单个原生插件的加载与初始化
// ==========================================================================
#include "Plugin.h"
#include "..\core\Core.h"
#include <windows.h>
#include <exception>
#include <system_error>
namespace {
    std::string LastWinError()
    {
        const DWORD code = ::GetLastError();
        return std::system_category().message(static_cast<int>(code));
    }
    std::vector<std::string> ParseCsv(const std::string& text)
    {
        std::vector<std::string> out;
        size_t start = 0;
        while (start <= text.size())
        {
            const size_t comma = text.find(',', start);
            std::string item = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
            const size_t b = item.find_first_not_of(" \t\r\n");
            const size_t e = item.find_last_not_of(" \t\r\n");
            if (b != std::string::npos)
                out.push_back(item.substr(b, e - b + 1));
            if (comma == std::string::npos)
                break;
            start = comma + 1;
        }
        return out;
    }
} // namespace
Plugin::Plugin(std::filesystem::path path)
    : m_Path(std::move(path))
{
}
Plugin::~Plugin()
{
    Shutdown();
}
Plugin::Plugin(Plugin&& other) noexcept
{
    *this = std::move(other);
}
Plugin& Plugin::operator=(Plugin&& other) noexcept
{
    if (this == &other)
        return *this;
    Shutdown();
    m_Path = std::move(other.m_Path);
    m_Handle = other.m_Handle;
    m_Initialize = other.m_Initialize;
    m_Shutdown = other.m_Shutdown;
    m_GetName = other.m_GetName;
    m_GetAuthor = other.m_GetAuthor;
    m_GetDescription = other.m_GetDescription;
    m_GetVersion = other.m_GetVersion;
    m_GetApiVersion = other.m_GetApiVersion;
    m_GetId = other.m_GetId;
    m_GetProvides = other.m_GetProvides;
    m_GetRequires = other.m_GetRequires;
    m_GetChannels = other.m_GetChannels;
    m_SetImGuiContext = other.m_SetImGuiContext;
    m_SetHostApi = other.m_SetHostApi;
    m_Name = std::move(other.m_Name);
    m_Id = std::move(other.m_Id);
    m_Author = std::move(other.m_Author);
    m_Description = std::move(other.m_Description);
    m_CompatibleVersion = std::move(other.m_CompatibleVersion);
    m_ApiVersion = other.m_ApiVersion;
    m_Provides = std::move(other.m_Provides);
    m_Requires = std::move(other.m_Requires);
    m_Channels = std::move(other.m_Channels);
    m_Error = std::move(other.m_Error);
    m_Loaded = other.m_Loaded;
    m_Initialized = other.m_Initialized;
    other.m_Handle = nullptr;
    other.m_Initialize = nullptr;
    other.m_Shutdown = nullptr;
    other.m_GetName = nullptr;
    other.m_GetAuthor = nullptr;
    other.m_GetDescription = nullptr;
    other.m_GetVersion = nullptr;
    other.m_GetApiVersion = nullptr;
    other.m_GetId = nullptr;
    other.m_GetProvides = nullptr;
    other.m_GetRequires = nullptr;
    other.m_GetChannels = nullptr;
    other.m_SetImGuiContext = nullptr;
    other.m_SetHostApi = nullptr;
    other.m_Loaded = false;
    other.m_Initialized = false;
    return *this;
}
void* Plugin::Resolve(const char* symbol) const
{
    if (!m_Handle || !symbol)
        return nullptr;
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(m_Handle), symbol));
}
std::string Plugin::QueryString(GetStringFn fn) const
{
    if (!fn)
        return {};
    try
    {
        const char* value = fn();
        return value ? std::string(value) : std::string();
    }
    catch (...)
    {
        return {};
    }
}
bool Plugin::Load()
{
    if (m_Loaded)
        return true;
    m_Error.clear();
    m_Handle = ::LoadLibraryW(m_Path.wstring().c_str());
    if (!m_Handle)
    {
        m_Error = "LoadLibraryW failed: " + LastWinError();
        return false;
    }
    m_Initialize = reinterpret_cast<InitializeFn>(Resolve(RUI_PLUGIN_SYM_INITIALIZE));
    if (!m_Initialize)
    {
        m_Error = std::string("Missing required export: ") + RUI_PLUGIN_SYM_INITIALIZE;
        ::FreeLibrary(static_cast<HMODULE>(m_Handle));
        m_Handle = nullptr;
        return false;
    }
    m_Shutdown = reinterpret_cast<ShutdownFn>(Resolve(RUI_PLUGIN_SYM_SHUTDOWN));
    m_GetName = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_NAME));
    m_GetAuthor = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_AUTHOR));
    m_GetDescription = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_DESCRIPTION));
    m_GetVersion = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_VERSION));
    m_GetApiVersion = reinterpret_cast<GetUIntFn>(Resolve("getPluginApiVersion"));
    m_GetId = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_ID));
    m_GetProvides = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_PROVIDES));
    m_GetRequires = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_REQUIRES));
    m_GetChannels = reinterpret_cast<GetStringFn>(Resolve(RUI_PLUGIN_SYM_CHANNELS));
    m_SetImGuiContext = reinterpret_cast<SetImGuiContextFn>(Resolve(RUI_PLUGIN_SYM_IMGUI_CTX));
    m_SetHostApi = reinterpret_cast<SetHostApiFn>(Resolve(RUI_PLUGIN_SYM_HOST_API));
    m_Name = QueryString(m_GetName);
    if (m_Name.empty())
        m_Name = m_Path.stem().string();
    m_Author = QueryString(m_GetAuthor);
    m_Description = QueryString(m_GetDescription);
    m_CompatibleVersion = QueryString(m_GetVersion);
    m_ApiVersion = m_GetApiVersion ? m_GetApiVersion() : 0;
    if (m_ApiVersion != 0 && (m_ApiVersion < RUI_PLUGIN_MIN_API_VERSION
        || m_ApiVersion > RUI_PLUGIN_API_VERSION))
    {
        m_Error = "Plugin ABI mismatch: plugin " + std::to_string(m_ApiVersion)
            + ", host " + std::to_string(RUI_PLUGIN_API_VERSION);
        m_Loaded = false;
        return false;
    }
    m_Id = QueryString(m_GetId);
    if (m_Id.empty())
        m_Id = "plugin." + m_Name;
    m_Provides = ParseCsv(QueryString(m_GetProvides));
    m_Requires = ParseCsv(QueryString(m_GetRequires));
    m_Channels = ParseCsv(QueryString(m_GetChannels));
    m_Loaded = true;
    // 可选导出：插件能力标志（缺省 0 = 不可安全卸载）
    if (auto fn = reinterpret_cast<GetFlagsFn>(Resolve("getPluginFlags")))
        m_Flags = fn();
    return true;
}
bool Plugin::Initialize(const char* hostVersion, const RuiHostApi* hostApi, void* imguiContext)
{
    if (!m_Loaded)
        return false;
    if (m_Initialized)
        return true;
    const std::string host = hostVersion ? hostVersion : "";
    const std::string required = m_CompatibleVersion;
    // 未声明版本视为兼容（与 ImHex 一致）；"*" 表示任意版本
    if (!required.empty() && required != "*" && required != host)
    {
        m_Error = "Version mismatch: plugin requires " + required + ", host is " + host;
        return false;
    }
    if (m_SetImGuiContext && imguiContext)
    {
        WL_INFO_TAG("PLUGIN", "init[{}]: setImGuiContext", m_Name);
        try { m_SetImGuiContext(imguiContext); }
        catch (...) { /* 插件自身问题，不阻断加载 */ }
    }
    if (m_SetHostApi && hostApi)
    {
        WL_INFO_TAG("PLUGIN", "init[{}]: setHostApi (abi={}, size={})",
            m_Name, hostApi->abi_version, hostApi->struct_size);
        try { m_SetHostApi(hostApi); }
        catch (...) {}
    }
    WL_INFO_TAG("PLUGIN", "init[{}]: calling initializePlugin", m_Name);
    try
    {
        m_Initialize();
    }
    catch (const std::exception& e)
    {
        m_Error = std::string("initializePlugin threw: ") + e.what();
        return false;
    }
    catch (...)
    {
        m_Error = "initializePlugin threw an unknown exception";
        return false;
    }
    m_Initialized = true;
    return true;
}
void Plugin::Shutdown()
{
    if (m_Initialized && m_Shutdown)
    {
        try { m_Shutdown(); }
        catch (...) { /* 卸载路径不允许抛 */ }
    }
    if (m_Handle)
    {
        ::FreeLibrary(static_cast<HMODULE>(m_Handle));
        m_Handle = nullptr;
    }
    m_Initialize = nullptr;
    m_Shutdown = nullptr;
    m_GetName = nullptr;
    m_GetAuthor = nullptr;
    m_GetDescription = nullptr;
    m_GetVersion = nullptr;
    m_SetImGuiContext = nullptr;
    m_SetHostApi = nullptr;
    m_Initialized = false;
    m_Loaded = false;
}