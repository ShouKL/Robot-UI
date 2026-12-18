#pragma once
// ==========================================================================
// Plugin.h — 单个原生插件（一个 .ruiplug 动态库）
// --------------------------------------------------------------------------
// 生命周期：Load（LoadLibrary + 解析符号）→ Initialize（版本闸门 + 注入宿主
// 能力 + initializePlugin）→ Shutdown（shutdownPlugin + FreeLibrary）。
// ABI 契约见同目录 plugin_api.h。
// ==========================================================================
#include "plugin_api.h"
#include <filesystem>
#include <string>
#include <vector>
// ---- 插件描述（扫描时读取，缓存一份给 UI） -------------------------------
struct PluginInfo
{
    std::string name;
    std::string id;
    std::string author;
    std::string description;
    std::string compatibleVersion;  // 插件编译时的宿主版本
    std::string path;               // .ruiplug 绝对路径
    unsigned int apiVersion = 0;    // 0 = 老插件未声明
    std::vector<std::string> provides;
    std::vector<std::string> requiresIds;
    std::vector<std::string> channels;
    bool        initialized = false;
    std::string error;              // 加载/初始化失败原因（成功时为空）
};
// ---- 面板状态 -------------------------------------------------------------
enum class PluginState
{
    NotLoaded,  // 文件存在但动态库未加载（符号缺失、版本不匹配等）
    Loaded,     // 已加载且初始化成功，但被用户停用
    Active,     // 已加载且在运行
    Error       // 加载或初始化失败
};
// ---- 一个已加载的插件实例 ------------------------------------------------
class Plugin
{
public:
    explicit Plugin(std::filesystem::path path);
    ~Plugin();
    Plugin(const Plugin&) = delete;
    Plugin& operator=(const Plugin&) = delete;
    Plugin(Plugin&& other) noexcept;
    Plugin& operator=(Plugin&& other) noexcept;
    // 解析动态库并读取元信息；成功仅代表「符号齐全」，尚未执行插件代码。
    bool Load();
    // 版本闸门 + setImGuiContext + setHostApi + initializePlugin。
    // hostVersion 与插件 getCompatibleVersion() 必须相等
    // （插件返回空串或 "*" 时放行）。
    bool Initialize(const char* hostVersion, const RuiHostApi* hostApi, void* imguiContext);
    // shutdownPlugin（若导出）+ FreeLibrary。可重复调用。
    void Shutdown();
    bool IsLoaded() const { return m_Loaded; }
    unsigned int Flags() const { return m_Flags; }
    bool HasFlag(unsigned int f) const { return (m_Flags & f) != 0; }
    bool IsInitialized() const { return m_Initialized; }
    const std::filesystem::path& Path() const { return m_Path; }
    const std::string& Name() const { return m_Name; }
    const std::string& Author() const { return m_Author; }
    const std::string& Description() const { return m_Description; }
    const std::string& CompatibleVersion() const { return m_CompatibleVersion; }
    unsigned int ApiVersion() const { return m_ApiVersion; }
    const std::string& Id() const { return m_Id; }
    const std::vector<std::string>& Provides() const { return m_Provides; }
    const std::vector<std::string>& Requires() const { return m_Requires; }
    const std::vector<std::string>& Channels() const { return m_Channels; }
    const std::string& LastError() const { return m_Error; }
private:
    using InitializeFn = void (*)();
    using ShutdownFn = void (*)();
    using GetStringFn = const char* (*)();
    using GetUIntFn = unsigned int (*)();
    using GetFlagsFn = unsigned int (*)();
    using SetImGuiContextFn = void (*)(void*);
    using SetHostApiFn = void (*)(const RuiHostApi*);
    void* Resolve(const char* symbol) const;
    std::string QueryString(GetStringFn fn) const;
    std::filesystem::path m_Path;
    void* m_Handle = nullptr;   // HMODULE
    InitializeFn      m_Initialize = nullptr;
    ShutdownFn        m_Shutdown = nullptr;
    GetStringFn       m_GetName = nullptr;
    GetStringFn       m_GetAuthor = nullptr;
    GetStringFn       m_GetDescription = nullptr;
    GetStringFn       m_GetVersion = nullptr;
    GetUIntFn         m_GetApiVersion = nullptr;
    GetStringFn       m_GetId = nullptr;
    GetStringFn       m_GetProvides = nullptr;
    GetStringFn       m_GetRequires = nullptr;
    GetStringFn       m_GetChannels = nullptr;
    SetImGuiContextFn m_SetImGuiContext = nullptr;
    SetHostApiFn      m_SetHostApi = nullptr;
    std::string m_Name;
    std::string m_Id;
    std::string m_Author;
    std::string m_Description;
    std::string m_CompatibleVersion;
    unsigned int m_ApiVersion = 0;
    std::vector<std::string> m_Provides;
    std::vector<std::string> m_Requires;
    std::vector<std::string> m_Channels;
    std::string m_Error;
    bool m_Loaded = false;
    unsigned int m_Flags = 0;
    bool m_Initialized = false;
};