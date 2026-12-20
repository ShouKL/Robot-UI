// ============================================================================
// File   : Robot-UI/src/plugin/PluginInstance.h
// Module : Plugin / Host
// Brief  : 定义插件元数据结构、状态枚举及单个动态插件实例的加载与生命周期接口
// Details:
//   - 定义 PluginInfo 元数据结构与 PluginState 状态枚举，描述标识、依赖与通道
//   - 声明不可拷贝可移动的 Plugin 类，提供 Load()、Initialize() 与 Shutdown() 入口
//   - 封装导出函数指针解析及元数据、标志位、API 版本和错误信息的访问接口
// ============================================================================
#pragma once

#include "plugin/plugin_api.h"
#include <filesystem>
#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 插件元数据与状态定义
// ----------------------------------------------------------------------------
// 汇总插件元信息、依赖声明及加载错误描述的数据结构体
struct PluginInfo
{
    std::string name;
    std::string id;
    std::string author;
    std::string description;
    std::string compatibleVersion;
    std::string path;
    unsigned int apiVersion = 0;
    std::vector<std::string> provides;
    std::vector<std::string> requiresIds;
    std::vector<std::string> channels;
    bool        initialized = false;
    std::string error;
};
// 标识插件从加载到运行或出错阶段的生命周期状态
enum class PluginState
{
    NotLoaded,
    Loaded,
    Active,
    Error
};

// ----------------------------------------------------------------------------
// 插件动态库实例管理类
// ----------------------------------------------------------------------------
// 管理单个DLL插件的符号解析、ABI校验、上下文注入及释放
class Plugin
{
public:

    // ----------------------------------------------------------------------------
    // 构造析构与移动语义
    // ----------------------------------------------------------------------------
    explicit Plugin(std::filesystem::path path);
    ~Plugin();
    Plugin(const Plugin&) = delete;
    Plugin& operator=(const Plugin&) = delete;
    Plugin(Plugin&& other) noexcept;
    Plugin& operator=(Plugin&& other) noexcept;

    // ----------------------------------------------------------------------------
    // 生命周期控制接口
    // ----------------------------------------------------------------------------
    // 加载DLL并校验必需导出符号及ABI版本后提取元信息
    bool Load();
    // 校验宿主版本兼容性并依次注入ImGui上下文与HostApi后启动插件
    bool Initialize(const char* hostVersion, const RuiHostApi* hostApi, void* imguiContext);
    // 调用插件关闭回调并卸载动态库句柄以重置内部状态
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

    // ----------------------------------------------------------------------------
    // 导出函数签名与内部辅助
    // ----------------------------------------------------------------------------
    using InitializeFn = void (*)();
    using ShutdownFn = void (*)();
    using GetStringFn = const char* (*)();
    using GetUIntFn = unsigned int (*)();
    using GetFlagsFn = unsigned int (*)();
    using SetImGuiContextFn = void (*)(void*);
    using SetHostApiFn = void (*)(const RuiHostApi*);
    // 在已加载模块中按符号名查找导出函数或数据地址
    void* Resolve(const char* symbol) const;
    // 安全执行插件字符串查询回调并屏蔽空指针或C++异常
    std::string QueryString(GetStringFn fn) const;

    // ----------------------------------------------------------------------------
    // 成员变量与导出符号缓存
    // ----------------------------------------------------------------------------
    std::filesystem::path m_Path;
    void* m_Handle = nullptr;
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
