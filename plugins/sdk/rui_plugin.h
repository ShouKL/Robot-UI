/* rui_plugin.h — Robot-UI 原生插件 SDK（单头文件）
 * SPDX-License-Identifier: MIT
 *
 *   RUI_PLUGIN_SETUP("Name", "author", "desc", ROBOTUI_PLUGIN_HOST_VERSION) { ... }
 *
 * 需要画界面时再 #include <imgui.h> 并加 RUI_PLUGIN_IMGUI_SUPPORT()。
 * 产物 .dll 改名 .ruiplug 放进 <exe>/../../../plugins/。
 */

#ifndef RUI_PLUGIN_SDK_H
#define RUI_PLUGIN_SDK_H

#include "plugin_api.h"

#include <cstdarg>
#include <cstdio>
#include <string>

/* ---- 导出宏 ------------------------------------------------------------- */
#if defined(_WIN32)
    #define RUI_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
    #define RUI_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

/* ---- 插件内部访问宿主表 -------------------------------------------------- */
namespace rui {

inline const RuiHostApi*& HostSlot()
{
    static const RuiHostApi* api = nullptr;
    return api;
}

inline const RuiHostApi* Host() { return HostSlot(); }

inline void Log(int level, const char* message)
{
    if (const RuiHostApi* api = Host(); api && api->log)
        api->log(level, message ? message : "");
}

inline void Logf(int level, const char* fmt, ...)
{
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    Log(level, buffer);
}

/* 读取状态：路径见 plugin_api.h 里的 RuiValueEntry::path */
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

inline int Snapshot(RuiStateSnapshot* out)
{
    if (const RuiHostApi* api = Host(); api && api->state_snapshot)
        return api->state_snapshot(out);
    return 0;
}

/* 数据面（v18）：目录推送 + 单通道值订阅 */
inline int CatalogSubscribe(void (*callback)(const RuiCatalogEvent*, void*), void* user)
{
    if (const RuiHostApi* api = Host(); api && api->catalog_subscribe)
        return api->catalog_subscribe(callback, user);
    return 0;
}

inline void CatalogUnsubscribe(int token)
{
    if (const RuiHostApi* api = Host(); api && api->catalog_unsubscribe)
        api->catalog_unsubscribe(token);
}

inline int SubscribeChannel(const char* id, uint32_t minIntervalMs,
    void (*callback)(const RuiSample*, void*), void* user)
{
    if (const RuiHostApi* api = Host(); api && api->channel_subscribe)
        return api->channel_subscribe(id, minIntervalMs, callback, user);
    return 0;
}

inline void UnsubscribeChannel(int token)
{
    if (const RuiHostApi* api = Host(); api && api->channel_unsubscribe)
        api->channel_unsubscribe(token);
}

inline int PublishChannel(const RuiSample* sample)
{
    if (const RuiHostApi* api = Host(); api && api->channel_publish)
        return api->channel_publish(sample);
    return -1;
}

inline int WriteChannel(const RuiSample* sample)
{
    if (const RuiHostApi* api = Host(); api && api->channel_write)
        return api->channel_write(sample);
    return -1;
}

/* 协议类型插件（v22）：注册协议页、读写当前 .protocol 的类型专属配置。 */
inline int RegisterProtocolProvider(const RuiProtocolProvider* provider)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_provider_add)
        return api->protocol_provider_add(provider);
    return -1;
}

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

inline bool ProtocolSettingGetInt(const char* key, int& out)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_get_int)
        return api->protocol_setting_get_int(key, &out) != 0;
    return false;
}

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

inline void ProtocolSettingSetString(const char* key, const std::string& value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_string)
        api->protocol_setting_set_string(key, value.c_str());
}

inline void ProtocolSettingSetInt(const char* key, int value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_int)
        api->protocol_setting_set_int(key, value);
}

inline void ProtocolSettingSetBool(const char* key, bool value)
{
    if (const RuiHostApi* api = Host(); api && api->protocol_setting_set_bool)
        api->protocol_setting_set_bool(key, value ? 1 : 0);
}

} // namespace rui

#define RUI_LOG_TRACE(...) ::rui::Logf((int)::RUI_LOG_TRACE, __VA_ARGS__)
#define RUI_LOG_INFO(...)  ::rui::Logf((int)::RUI_LOG_INFO,  __VA_ARGS__)
#define RUI_LOG_WARN(...)  ::rui::Logf((int)::RUI_LOG_WARN,  __VA_ARGS__)
#define RUI_LOG_ERROR(...) ::rui::Logf((int)::RUI_LOG_ERROR, __VA_ARGS__)

/* ---- 元信息与生命周期 ---------------------------------------------------- */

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

/* 宿主会读取这个值；不匹配的插件直接拒绝加载。
 * 老插件没有这个符号时按兼容处理，但新插件必须导出。 */
#define RUI_PLUGIN_API_VERSION_SYMBOL() \
    RUI_PLUGIN_EXPORT unsigned int getPluginApiVersion(void) { return RUI_PLUGIN_API_VERSION; }

/* 可选：稳定插件 ID 与扩展依赖（v14）
 * 例如：
 *   RUI_PLUGIN_ID_SYMBOL("com.vendor.camera")
 *   RUI_PLUGIN_PROVIDES_SYMBOL("com.vendor.camera.renderer@1")
 *   RUI_PLUGIN_REQUIRES_SYMBOL("com.vendor.core.api@1")
 */
#define RUI_PLUGIN_ID_SYMBOL(id) \
    RUI_PLUGIN_EXPORT const char* getPluginId(void) { return id; }

#define RUI_PLUGIN_PROVIDES_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginProvides(void) { return list; }

#define RUI_PLUGIN_REQUIRES_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginRequires(void) { return list; }

#define RUI_PLUGIN_CHANNELS_SYMBOL(list) \
    RUI_PLUGIN_EXPORT const char* getPluginChannels(void) { return list; }

/* 完整套件：元信息 + setHostApi + initializePlugin 的函数头。
 * 之后写一对花括号即为插件主体。
 * shutdownPlugin 是可选符号：需要时用 RUI_PLUGIN_SHUTDOWN_BEGIN() 单独定义。 */
#define RUI_PLUGIN_SETUP(name, author, desc, hostVersion) \
    RUI_PLUGIN_NAME_SYMBOL(name) \
    RUI_PLUGIN_AUTHOR_SYMBOL(author) \
    RUI_PLUGIN_DESCRIPTION_SYMBOL(desc) \
    RUI_PLUGIN_VERSION_SYMBOL(hostVersion) \
    RUI_PLUGIN_API_VERSION_SYMBOL() \
    RUI_PLUGIN_HOST_API_SYMBOL() \
    RUI_PLUGIN_EXPORT void initializePlugin(void)

/* 可选：导出 setImGuiContext。使用前必须 #include <imgui.h>，且插件要链接
 * 与宿主同版本的 ImGui（见 plugins/Build-Plugins.lua 的 imgui 静态库）。 */
#define RUI_PLUGIN_IMGUI_SUPPORT() \
    RUI_PLUGIN_EXPORT void setImGuiContext(void* ctx) \
    { ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx)); }

/* 插件在自己实现里需要主动关闭时使用 */
#define RUI_PLUGIN_SHUTDOWN_BEGIN() \
    RUI_PLUGIN_EXPORT void shutdownPlugin(void)

/* ---- 可选：插件能力标志 ------------------------------------------------
 * 导出 getPluginFlags() 声明自己可以被真正卸载。
 * RUI_PLUGIN_FLAG_SAFE_UNLOAD：宿主会在停用时调用 shutdownPlugin()，
 * 然后清掉该插件的所有注册项并 FreeLibrary。插件必须保证 shutdown 之后：
 *   · 没有正在运行的后台线程（要 join）
 *   · 没有未释放的 ImGui/ImPlot 资源
 *   · 没有回调还留在宿主里（host 会自己清，不需要插件处理）
 * 不声明此标志的插件在停用时只标记禁用，模块常驻内存。 */
#define RUI_PLUGIN_FLAG_SAFE_UNLOAD  (1u << 0)

/* RUI_PLUGIN_FLAG_OWNS_STYLE：该插件接管 ImGui 样式（主题类插件）。
 * 只要有一个启用中的插件声明此标志，宿主就不会在「插件变更」时把风格
 * 重置回默认——避免启动/启停瞬间闪一下默认风格。 */
#define RUI_PLUGIN_FLAG_OWNS_STYLE   (1u << 1)

#define RUI_PLUGIN_DECLARE_FLAGS(flags) \
    RUI_PLUGIN_EXPORT unsigned int getPluginFlags(void) { return (flags); }

#endif /* RUI_PLUGIN_SDK_H */
