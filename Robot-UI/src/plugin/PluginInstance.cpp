// ============================================================================
// File   : Robot-UI/src/plugin/PluginInstance.cpp
// Module : Plugin / Host
// Brief  : 实现单个动态插件实例的加载、符号解析、移动语义与生命周期管理
// Details:
//   - 实现 Plugin 构造、析构及移动构造/赋值，安全转移句柄、导出函数指针与元数据
//   - 通过 Resolve(GetProcAddress) 与 QueryString 查询插件导出符号并捕获异常
//   - 提供 Load、Initialize 与 Shutdown，调用插件销毁回调并执行 FreeLibrary 释放
// ============================================================================
#include "plugin/PluginInstance.h"
#include "platform/FileService.h"
#include "core/Core.h"
#include <windows.h>
#include <exception>
#include <system_error>

// ----------------------------------------------------------------------------
// 内部工具辅助函数
// ----------------------------------------------------------------------------
namespace {
    // 获取当前线程Win32错误码并转换为系统错误描述字符串
    std::string LastWinError()
    {
        const DWORD code = ::GetLastError();
        return std::system_category().message(static_cast<int>(code));
    }
    // 将逗号分隔字符串拆分为去除首尾空白的非空项列表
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
}

// ----------------------------------------------------------------------------
// 构造析构与移动语义实现
// ----------------------------------------------------------------------------
Plugin::Plugin(std::filesystem::path path)
    : m_Path(std::move(path))
{
}
// 析构时确保已初始化或已加载的插件被安全关闭卸载
Plugin::~Plugin()
{
    Shutdown();
}
Plugin::Plugin(Plugin&& other) noexcept
{
    *this = std::move(other);
}
// 先释放当前插件资源再接管源对象句柄与状态并置空源对象
Plugin& Plugin::operator=(Plugin&& other) noexcept
{
    if (this == &other)
        return *this;
    // 移动赋值前先卸载自身已持有插件防止句柄泄漏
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
    m_Flags = other.m_Flags;
    // 清空源对象句柄与状态标志避免析构时重复释放DLL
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
    other.m_Flags = 0;
    return *this;
}

// ----------------------------------------------------------------------------
// 符号解析与安全查询辅助
// ----------------------------------------------------------------------------
// 通过Win32 GetProcAddress查询已加载DLL中的导出符号
void* Plugin::Resolve(const char* symbol) const
{
    if (!m_Handle || !symbol)
        return nullptr;
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(m_Handle), symbol));
}
// 保护性调用插件字符串导出函数并在空指针或异常时返回空串
std::string Plugin::QueryString(GetStringFn fn) const
{
    if (!fn)
        return {};
    // 捕获跨越DLL边界的未预期异常防止宿主崩溃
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

// ----------------------------------------------------------------------------
// 插件加载与生命周期管理
// ----------------------------------------------------------------------------
// 使用LoadLibraryW加载DLL、校验必需符号与ABI并读取元数据
bool Plugin::Load()
{
    if (m_Loaded)
        return true;
    m_Error.clear();
    // 使用宽字符LoadLibraryW以支持含Unicode字符的插件路径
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
        // 缺少必需初始化入口时立即释放DLL句柄避免资源泄漏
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
        // 插件未提供名称时回退使用UTF-8编码的文件名主干
        m_Name = FileService::PathToUtf8(m_Path.stem());
    m_Author = QueryString(m_GetAuthor);
    m_Description = QueryString(m_GetDescription);
    m_CompatibleVersion = QueryString(m_GetVersion);
    m_ApiVersion = m_GetApiVersion ? m_GetApiVersion() : 0;
    // 非零API版本必须在宿主兼容范围内否则立即卸载并返回错误
    if (m_ApiVersion != 0 && (m_ApiVersion < RUI_PLUGIN_MIN_API_VERSION
        || m_ApiVersion > RUI_PLUGIN_API_VERSION))
    {
        m_Error = "Plugin ABI mismatch: plugin " + std::to_string(m_ApiVersion)
            + ", host " + std::to_string(RUI_PLUGIN_API_VERSION);
        ::FreeLibrary(static_cast<HMODULE>(m_Handle));
        m_Handle = nullptr;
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
    if (auto fn = reinterpret_cast<GetFlagsFn>(Resolve("getPluginFlags")))
        m_Flags = fn();
    return true;
}
// 验证宿主版本兼容后注入ImGui与HostApi并调用插件初始化入口
bool Plugin::Initialize(const char* hostVersion, const RuiHostApi* hostApi, void* imguiContext)
{
    if (!m_Loaded)
        return false;
    if (m_Initialized)
        return true;
    const std::string host = hostVersion ? hostVersion : "";
    const std::string required = m_CompatibleVersion;
    // 版本要求非空且非通配符时必须与宿主版本完全一致
    if (!required.empty() && required != "*" && required != host)
    {
        m_Error = "Version mismatch: plugin requires " + required + ", host is " + host;
        return false;
    }
    // 先于initializePlugin注入ImGui上下文并容错隔离回调异常
    if (m_SetImGuiContext && imguiContext)
    {
        WL_INFO_TAG("PLUGIN", "init[{}]: setImGuiContext", m_Name);
        try { m_SetImGuiContext(imguiContext); }
        catch (const std::exception& e) { WL_WARN_TAG("PLUGIN", "init[{}]: setImGuiContext threw: {}", m_Name, e.what()); }
        catch (...) { WL_WARN_TAG("PLUGIN", "init[{}]: setImGuiContext threw unknown exception", m_Name); }
    }
    // 先于initializePlugin注入宿主API表以保证初始化阶段可用
    if (m_SetHostApi && hostApi)
    {
        WL_INFO_TAG("PLUGIN", "init[{}]: setHostApi (abi={}, size={})",
            m_Name, hostApi->abi_version, hostApi->struct_size);
        try { m_SetHostApi(hostApi); }
        catch (const std::exception& e) { WL_WARN_TAG("PLUGIN", "init[{}]: setHostApi threw: {}", m_Name, e.what()); }
        catch (...) { WL_WARN_TAG("PLUGIN", "init[{}]: setHostApi threw unknown exception", m_Name); }
    }
    WL_INFO_TAG("PLUGIN", "init[{}]: calling initializePlugin", m_Name);
    // 隔离initializePlugin异常避免插件初始化失败导致宿主退出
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
// 按先回调后卸载顺序终止插件并清空所有导出指针与状态
void Plugin::Shutdown()
{
    // 仅在已初始化且存在关闭回调时调用m_Shutdown并吞掉异常
    if (m_Initialized && m_Shutdown)
    {
        try { m_Shutdown(); }
        catch (...) {   }
    }
    // 先完成插件Shutdown回调再调用FreeLibrary卸载模块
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
