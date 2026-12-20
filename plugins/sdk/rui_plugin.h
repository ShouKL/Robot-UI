// ============================================================================
// File   : plugins/sdk/rui_plugin.h
// Module : Plugin / SDK
// Brief  : 提供插件 SDK 宿主接口封装与导出符号宏定义
// Details:
//   - 通过 HostSlot/Host 封装日志 Log/Logf 及状态查询 State/Snapshot
//   - 封装目录与通道订阅 PublishChannel/WriteChannel 及协议配置读写函数
//   - 定义 RUI_PLUGIN_SETUP、RUI_PLUGIN_IMGUI_SUPPORT 等插件导出宏
// ============================================================================
#ifndef RUI_PLUGIN_SDK_H
#define RUI_PLUGIN_SDK_H

#include "plugin_api.h"

#include <cstdarg>
#include <cstdio>
#include <string>

// ----------------------------------------------------------------------------
// 跨平台符号导出宏定义
// ----------------------------------------------------------------------------
#if defined(_WIN32)
    #define RUI_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
    #define RUI_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace rui {

// ----------------------------------------------------------------------------
// 宿主 API 槽位与核心接口封装
// ----------------------------------------------------------------------------
// 返回插件内部保存 RuiHostApi 指针的静态槽位引用
inline const RuiHostApi*& HostSlot()
{
    static const RuiHostApi* api = nullptr;
    return api;
}

inline const RuiHostApi* Host() { return HostSlot(); }

// 向宿主输出分级日志，宿主未就绪时忽略且空消息转为空串
inline void Log(int level, const char* message)
{
    if (const RuiHostApi* api = Host(); api && api->log)
        api->log(level, message ? message : "");
}

// 格式化可变参数日志后转发至宿主，单条上限 1023 字符
inline void Logf(int level, const char* fmt, ...)
{
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    Log(level, buffer);
}

// 查询宿主指定路径的数值状态，并通过可选 ok 输出成功标记
inline double State(const char* path, bool* ok = nullptr)
{
    int success = 0;
    double value = 0.0;
    if (const RuiHostApi* api = Host(); api && api->state_get)
        value = api->state_get(path, &success);
    if (ok)
        *ok = (success != 0);
    return value;
}

// 获取宿主当前状态快照至 out，接口不可用时返回 0
inline int Snapshot(RuiStateSnapshot* out)
{
    if (const RuiHostApi* api = Host(); api && api->state_snapshot)
        return api->state_snapshot(out);
    return 0;
}

// ----------------------------------------------------------------------------
// 目录与数据通道订阅发布接口
// ----------------------------------------------------------------------------
// 注册宿主目录变更回调并返回订阅令牌，失败返回 0
inline int CatalogSubscribe(void (*callback)(const RuiCatalogEvent*, void*), void* user)
{
    if (const RuiHostApi* api = Host(); api && api->catalog_subscribe)
        return api->catalog_subscribe(callback, user);
    return 0;
}

// 按订阅令牌注销宿主目录变更回调
inline void CatalogUnsubscribe(int token)
{
    if (const RuiHostApi* api = Host(); api && api->catalog_unsubscribe)
        api->catalog_unsubscribe(token);
}

// 按最小采样间隔订阅指定通道，返回订阅令牌，失败返回 0
inline int SubscribeChannel(const char* id, uint32_t minIntervalMs,
    void (*callback)(const RuiSample*, void*), void* user)
{
    if (const RuiHostApi* api = Host(); api && api->channel_subscribe)
        return api->channel_subscribe(id, minIntervalMs, callback, user);
    return 0;
}

// 按订阅令牌注销通道数据回调
inline void UnsubscribeChannel(int token)
{
    if (const RuiHostApi* api = Host(); api && api->channel_unsubscribe)
        api->channel_unsubscribe(token);
}

// 向宿主发布通道采样数据，接口不可用时返回 -1
inline int PublishChannel(const RuiSample* sample)
{
    if (const RuiHostApi* api = Host(); api && api->channel_publish)
        return api->channel_publish(sample);
    return -1;
}

// 向宿主写入通道采样数据，接口不可用时返回 -1
inline int WriteChannel(const RuiSample* sample)
{
    if (const RuiHostApi* api = Host(); api && api->channel_write)
        return api->channel_write(sample);
    return -1;
}

// ----------------------------------------------------------------------------
// 协议注册与配置读写接口
// ----------------------------------------------------------------------------
// 向宿主注册协议提供者，宿主接口不可用时返回 -1
inline int RegisterProtocolProvider(const RuiProtocolProvider* provider)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_provider_add)
        return api->protocol_provider_add(provider);
    return -1;
}

// 读取协议字符串配置至 out，缓冲区上限 512 字节且失败不改写
inline bool ProtocolSettingGetString(const char* key, std::string& out)
{
    char buffer[512];
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_get_string &&
        api->protocol_setting_get_string(key, buffer, (int)sizeof(buffer)))
    {
        out = buffer;
        return true;
    }
    return false;
}

// 读取协议整型配置至 out，成功时返回 true
inline bool ProtocolSettingGetInt(const char* key, int& out)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_get_int)
        return api->protocol_setting_get_int(key, &out) != 0;
    return false;
}

// 读取协议布尔配置至 out，将宿主整型结果转为 bool
inline bool ProtocolSettingGetBool(const char* key, bool& out)
{
    int v = 0;
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_get_bool &&
        api->protocol_setting_get_bool(key, &v))
    {
        out = v != 0;
        return true;
    }
    return false;
}

// 通过宿主接口写入协议字符串配置项
inline void ProtocolSettingSetString(const char* key, const std::string& value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_string)
        api->protocol_setting_set_string(key, value.c_str());
}

// 通过宿主接口写入协议整型配置项
inline void ProtocolSettingSetInt(const char* key, int value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_int)
        api->protocol_setting_set_int(key, value);
}

// 通过宿主接口将 bool 转为 1 或 0 写入协议配置
inline void ProtocolSettingSetBool(const char* key, bool value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_bool)
        api->protocol_setting_set_bool(key, value ? 1 : 0);
}

}

// ----------------------------------------------------------------------------
// 分级日志快捷宏
// ----------------------------------------------------------------------------
#define RUI_LOG_TRACE(...) ::rui::Logf((int)::RUI_LOG_TRACE, __VA_ARGS__)
#define RUI_LOG_INFO(...)  ::rui::Logf((int)::RUI_LOG_INFO,  __VA_ARGS__)
#define RUI_LOG_WARN(...)  ::rui::Logf((int)::RUI_LOG_WARN,  __VA_ARGS__)
#define RUI_LOG_ERROR(...) ::rui::Logf((int)::RUI_LOG_ERROR, __VA_ARGS__)

// ----------------------------------------------------------------------------
// 插件元信息与生命周期导出宏
// ----------------------------------------------------------------------------
#define RUI_PLUGIN_NAME_SYMBOL(name) \
    RUI_PLUGIN_EXPORT const char* getPluginName(void) { return name; }

#define RUI_PLUGIN_AUTHOR_SYMBOL(author) \
    RUI_PLUGIN_EXPORT const char* getPluginAuthor(void) { return author; }

#define RUI_PLUGIN_DESCRIPTION_SYMBOL(desc) \
    RUI_PLUGIN_EXPORT const char* getPluginDescription(void) { return desc; }

#define RUI_PLUGIN_VERSION_SYMBOL(version) \
    RUI_PLUGIN_EXPORT const char* getCompatibleVersion(void) { return version; }

#define RUI_PLUGIN_HOST_API_SYMBOL() \
    RUI_PLUGIN_EXPORT void setHostApi(const RuiHostApi* api) { ::rui::HostSlot() = api; }

#define RUI_PLUGIN_API_VERSION_SYMBOL() \
    RUI_PLUGIN_EXPORT unsigned int getPluginApiVersion(void) { return RUI_PLUGIN_API_VERSION; }

#define RUI_PLUGIN_ID_SYMBOL(id) \
    RUI_PLUGIN_EXPORT const char* getPluginId(void) { return id; }

#define RUI_PLUGIN_PROVIDES_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginProvides(void) { return list; }

#define RUI_PLUGIN_REQUIRES_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginRequires(void) { return list; }

#define RUI_PLUGIN_CHANNELS_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginChannels(void) { return list; }

// 批量导出基础元信息、API 版本、宿主注入及 initializePlugin 函数头
#define RUI_PLUGIN_SETUP(name, author, desc, hostVersion) \
    RUI_PLUGIN_NAME_SYMBOL(name) \
    RUI_PLUGIN_AUTHOR_SYMBOL(author) \
    RUI_PLUGIN_DESCRIPTION_SYMBOL(desc) \
    RUI_PLUGIN_VERSION_SYMBOL(hostVersion) \
    RUI_PLUGIN_API_VERSION_SYMBOL() \
    RUI_PLUGIN_HOST_API_SYMBOL() \
    RUI_PLUGIN_EXPORT void initializePlugin(void)

// 导出 setImGuiContext 入口以同步宿主与插件的 ImGui 上下文
#define RUI_PLUGIN_IMGUI_SUPPORT() \
    RUI_PLUGIN_EXPORT void setImGuiContext(void* ctx) \
    { ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx)); }

// 声明插件卸载前清理函数 shutdownPlugin 的导出头
#define RUI_PLUGIN_SHUTDOWN_BEGIN() \
    RUI_PLUGIN_EXPORT void shutdownPlugin(void)

// ----------------------------------------------------------------------------
// 插件能力标志位定义
// ----------------------------------------------------------------------------
// 表示插件支持安全卸载的能力标志位
#define RUI_PLUGIN_FLAG_SAFE_UNLOAD  (1u << 0)

// 表示插件独立管理样式的能力标志位
#define RUI_PLUGIN_FLAG_OWNS_STYLE   (1u << 1)

// 导出插件能力标志位查询函数 getPluginFlags
#define RUI_PLUGIN_DECLARE_FLAGS(flags) \
    RUI_PLUGIN_EXPORT unsigned int getPluginFlags(void) { return (flags); }

#endif
