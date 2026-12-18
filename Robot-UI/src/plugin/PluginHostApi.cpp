// ==========================================================================
// PluginHostApi.cpp — RuiHostApi 适配层：插件通过这张 C 函数表调用宿主能力
// --------------------------------------------------------------------------
// 这里只做「ABI 参数校验 + 转发到 PluginManager / drive / channels」；
// 宿主生命周期（扫描、启停、卸载、每帧分发）在 PluginManager.cpp。
// 函数表本体与字段语义见 plugin_api.h。
// ==========================================================================
#include "PluginManager.h"
#include "Walnut/Image.h"
#include "..\..\..\plugins\sdk\rui_plugin.h"
#include "..\core\Core.h"
#include "..\graph\LogicGraphEditor.h"
#include "..\graph\LogicGraph.h"
#include "..\model\Input.h"
#include "..\runtime\ChannelHub.h"
#include "..\runtime\Driver.h"
#include "..\runtime\InputRuntime.h"
#include "..\ui\Style.h"
#include "Walnut/Application.h"
#include <GLFW/glfw3.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include "GLFW/glfw3native.h"
#include <implot.h>
#include <imgui_internal.h>
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
namespace fs = std::filesystem;

// ==========================================================================
// RuiHostApi thunk
// ==========================================================================
void PluginManager::ApiLog(int level, const char* message)
{
    if (!message)
        return;
    switch (level)
    {
    case RUI_LOG_TRACE: WL_TRACE_TAG("PLUGIN", "{}", message); break;
    case RUI_LOG_WARN:  WL_WARN_TAG("PLUGIN", "{}", message); break;
    case RUI_LOG_ERROR: WL_ERROR_TAG("PLUGIN", "{}", message); break;
    default:            WL_INFO_TAG("PLUGIN", "{}", message); break;
    }
}
void* PluginManager::ApiImGuiContext()
{
    return (void*)ImGui::GetCurrentContext();
}
int PluginManager::ApiMenuAdd(const char* path, void (*callback)(void*), void* user)
{
    if (!s_Instance || !path || !callback)
        return -1;
    MenuEntry entry;
    entry.path = path;
    entry.owner = s_Instance->m_CurrentOwner;
    entry.ownerPath = s_Instance->m_CurrentOwnerPath;
    entry.callback = callback;
    entry.user = user;
    entry.handle = s_Instance->m_NextHandle++;
    s_Instance->m_Menu.push_back(std::move(entry));
    return s_Instance->m_Menu.back().handle;
}
void PluginManager::ApiMenuRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& menu = s_Instance->m_Menu;
    menu.erase(std::remove_if(menu.begin(), menu.end(),
        [handle](const MenuEntry& e) { return e.handle == handle; }),
        menu.end());
}
int PluginManager::ApiWindowAdd(const char* title, void (*draw)(void*, int*), void* user)
{
    if (!s_Instance || !title || !draw)
        return -1;
    // 窗口标题按 owner 隔离：别的插件不能抢占/覆盖同名窗口
    for (const auto& w : s_Instance->m_Windows)
    {
        if (w.title != title)
            continue;
        if (w.owner != s_Instance->m_CurrentOwner)
        {
            WL_ERROR_TAG("PLUGIN", "窗口 '{}' 已被插件 '{}' 占用", title, w.owner);
            return -1;
        }
        return w.handle;   // 同一插件重复注册，返回已有句柄
    }
    WindowEntry entry;
    entry.title = title;
    entry.owner = s_Instance->m_CurrentOwner;
    entry.ownerPath = s_Instance->m_CurrentOwnerPath;
    entry.draw = draw;
    entry.user = user;
    entry.open = false;   // 统一从侧栏「扩展」打开，避免启动时冒窗
    entry.handle = s_Instance->m_NextHandle++;
    s_Instance->m_Windows.push_back(std::move(entry));
    return s_Instance->m_Windows.back().handle;
}
void PluginManager::ApiWindowRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& windows = s_Instance->m_Windows;
    windows.erase(std::remove_if(windows.begin(), windows.end(),
        [&](const WindowEntry& e) {
            return e.handle == handle && (e.owner == s_Instance->m_CurrentOwner || s_Instance->m_CurrentOwner.empty());
        }),
        windows.end());
}
void PluginManager::ApiWindowSetOpen(const char* title, int open)
{
    if (s_Instance)
        s_Instance->SetWindowOpen(title, open != 0);
}
int PluginManager::ApiWindowIsOpen(const char* title)
{
    return (s_Instance && s_Instance->IsWindowOpen(title)) ? 1 : 0;
}
int PluginManager::ApiTickAdd(void (*callback)(void*, float), void* user, float interval)
{
    if (!s_Instance || !callback)
        return -1;
    TickEntry entry;
    entry.owner = s_Instance->m_CurrentOwner;
    entry.ownerPath = s_Instance->m_CurrentOwnerPath;
    entry.callback = callback;
    entry.user = user;
    entry.interval = interval;
    entry.accum = 0.0f;
    s_Instance->m_Ticks.push_back(std::move(entry));
    return (int)s_Instance->m_Ticks.size() - 1;
}
int PluginManager::ApiStateSnapshot(RuiStateSnapshot* out)
{
    return s_Instance ? s_Instance->FillSnapshot(out) : 0;
}
double PluginManager::ApiStateGet(const char* path, int* ok)
{
    double value = 0.0;
    const bool found = (s_Instance && path) ? s_Instance->ReadPath(path, value) : false;
    if (ok)
        *ok = found ? 1 : 0;
    return found ? value : 0.0;
}
void PluginManager::ApiFrameToggle(int flatIndex)
{
    // 旧连接池的"单帧开关"已随 RobotStatus 移除：新链路由 drive:: 按链接频率整帧发送。
    (void)flatIndex;
}
void PluginManager::ApiFrameSendOnce(int flatIndex)
{
    (void)flatIndex;
}
// 侧栏的窗口名是 "##SidebarFixed"（隐藏名），对外用可读名
static const char* kSidebarRawName = "##SidebarFixed";
static const char* kSidebarFriendly = "Sidebar";
static bool IsSidebarWindow(const char* rawName)
{
    return rawName && std::strcmp(rawName, kSidebarRawName) == 0;
}
// 对外名（好友名）→ 真实窗口名
static const char* ToRawPanelName(const char* friendly)
{
    if (friendly && std::strcmp(friendly, kSidebarFriendly) == 0)
        return kSidebarRawName;
    return friendly;
}
// 遍历 ImGui 窗口，按标题找矩形（物理像素，相对窗口客户区）
static ImGuiWindow* FindImGuiWindow(const char* title)
{
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx || !title)
        return nullptr;
    ImGuiWindow* fallback = nullptr;
    for (ImGuiWindow* w : ctx->Windows)
    {
        if (!w || !w->Name)
            continue;
        if (std::strcmp(w->Name, title) != 0)
            continue;
        // 同名窗口可能同时存在（停靠实例 + 浮动实例），优先可见的那个
        if (w->Active || w->WasActive)
            return w;
        if (!fallback)
            fallback = w;
    }
    return fallback;
}
int PluginManager::ApiPanelRect(const char* title, int out[4])
{
    if (!out)
        return 0;
    ImGuiWindow* w = FindImGuiWindow(ToRawPanelName(title));
    if (!w)
        return 0;
    // 只给「本帧真的绘制过」的窗口：隐藏/未布局的窗口会保留上一次布局的
    // 陈旧尺寸（可能远超屏幕），拿它做选区就是错的
    // tick 可能在本帧 Begin 之前运行，此时 Active 已被重置；
    // WasActive 表示「上一帧绘制过」，两者取或即可
    if (!w->Active && !w->WasActive)
        return 0;
    ImGuiIO& io = ImGui::GetIO();
    // 用真实帧缓冲尺寸推算 DPI 缩放：fb / DisplaySize
    int fbW = 0, fbH = 0;
    GLFWwindow* win = Walnut::Application::Get().GetWindowHandle();
    if (win)
        glfwGetFramebufferSize(win, &fbW, &fbH);
    float scale = 1.0f;
    if (io.DisplaySize.x > 0.0f && fbW > 0)
        scale = (float)fbW / io.DisplaySize.x;
    // ImGui 坐标 → 物理像素；窗口位置相对主视口
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    // 夹到主视口内，避免把框画到屏幕外
    const float vpW = ImGui::GetMainViewport()->Size.x * scale;
    const float vpH = ImGui::GetMainViewport()->Size.y * scale;
    float x0 = std::max(0.0f, (w->Pos.x - origin.x) * scale);
    float y0 = std::max(0.0f, (w->Pos.y - origin.y) * scale);
    float x1 = std::min(vpW, (w->Pos.x - origin.x + w->Size.x) * scale);
    float y1 = std::min(vpH, (w->Pos.y - origin.y + w->Size.y) * scale);
    if (x1 - x0 < 32.0f || y1 - y0 < 32.0f)   // 太小的多半是占位/塌陷窗口
        return 0;
    out[0] = (int)x0;
    out[1] = (int)y0;
    out[2] = (int)(x1 - x0);
    out[3] = (int)(y1 - y0);
    return 1;
}
int PluginManager::ApiPanelList(const char** out, int maxCount)
{
    if (!out || maxCount <= 0)
        return 0;
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx)
        return 0;
    int n = 0;
    for (ImGuiWindow* w : ctx->Windows)
    {
        // 注意：不要排除 DockIsActive —— 停靠且处于当前标签页的面板正是它
        // 用 Active（本帧真的绘制过）判断可见性：
        // 停靠窗口的 Hidden 常态为 1，不能拿来当可见性
        if (!w || !w->Name || !w->Name[0])
            continue;
        if (w->Name[0] == '#' && !IsSidebarWindow(w->Name))
            continue;
        // 可见性判别：
        //  · 停靠窗口 → 必须是它所在 dock 节点「选中的那个标签页」
        //    （DockIsActive 只是「节点里多于一个窗口」，对同节点所有标签都成立）
        //  · 浮动窗口 → 看 Active
        if (ImGuiDockNode* node = w->DockNode)
        {
            if (node->SelectedTabId != w->TabId)
                continue;
        }
        else if (!w->Active && !w->WasActive)   // tick 早于本帧 Begin，要看上一帧
        {
            continue;
        }
        // 子窗口一般不算面板；但 Terminal 这类面板本身是带标题的子窗口，
        // 用「名字里没有 /」来区分（ImGui 给子窗口的名字是 父/子 形式）
        if ((w->Flags & ImGuiWindowFlags_ChildWindow) && std::strchr(w->Name, '/'))
            continue;
        // 跳过未真正布局的窗口：位置为负或尺寸是 ImGui 最小值时，
        // 面板其实没显示（例如没被选中的 dock 标签页），抓它只会拿到空气
        if (w->Size.x < 32.0f || w->Size.y < 32.0f)
            continue;
        if (w->Pos.x < -1.0f || w->Pos.y < -1.0f)
            continue;
        // 排除 ImGui 兜底窗口（Debug##Default）：它是在 Begin/End 之外调用
        // ImGui 函数时自动创建的隐形窗口，不是真实面板
        if (w->IsFallbackWindow)
            continue;
        if (std::strncmp(w->Name, "Debug##", 7) == 0)
            continue;
        if (std::strcmp(w->Name, "DockSpaceWindow") == 0)
            continue;
        if (n >= maxCount)
            break;
        out[n++] = IsSidebarWindow(w->Name) ? kSidebarFriendly : w->Name;
    }
    return n;
}
int PluginManager::ApiOverlayAdd(void (*draw)(void* user), void* user)
{
    if (!s_Instance || !draw)
        return -1;
    OverlayEntry e;
    e.owner = s_Instance->m_CurrentOwner;
    e.draw = draw;
    e.user = user;
    e.handle = ++s_Instance->m_NextHandle;
    s_Instance->m_Overlays.push_back(e);
    return e.handle;
}
void PluginManager::ApiOverlayRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& v = s_Instance->m_Overlays;
    v.erase(std::remove_if(v.begin(), v.end(),
        [&](const OverlayEntry& e) { return e.handle == handle; }),
        v.end());
}
int PluginManager::ApiPanelAt(int x, int y, char* out, int cap)
{
    if (!out || cap <= 0)
        return 0;
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx)
        return 0;
    const ImVec2 m((float)x, (float)y);
    // 逆序遍历：ImGui 里越靠后的窗口越在上层
    for (int i = ctx->Windows.Size - 1; i >= 0; --i)
    {
        ImGuiWindow* w = ctx->Windows[i];
        if (!w || !w->Name || !w->Name[0])
            continue;
        if (w->Name[0] == '#' && !IsSidebarWindow(w->Name))
            continue;
        // 可见性判别：
        //  · 停靠窗口 → 必须是它所在 dock 节点「选中的那个标签页」
        //    （DockIsActive 只是「节点里多于一个窗口」，对同节点所有标签都成立）
        //  · 浮动窗口 → 看 Active
        if (ImGuiDockNode* node = w->DockNode)
        {
            if (node->SelectedTabId != w->TabId)
                continue;
        }
        else if (!w->Active && !w->WasActive)   // tick 早于本帧 Begin，要看上一帧
        {
            continue;
        }
        if (w->IsFallbackWindow)                                  // Debug##Default 幽灵窗口
            continue;
        if (std::strncmp(w->Name, "Debug##", 7) == 0)
            continue;
        if (std::strcmp(w->Name, "DockSpaceWindow") == 0)          // dock 根窗口
            continue;
        if ((w->Flags & ImGuiWindowFlags_ChildWindow) && std::strchr(w->Name, '/'))
            continue;
        if (w->Size.x < 32.0f || w->Size.y < 32.0f)                // 塌陷/占位
            continue;
        if (m.x >= w->Pos.x && m.x <= w->Pos.x + w->Size.x &&
            m.y >= w->Pos.y && m.y <= w->Pos.y + w->Size.y)
        {
            std::snprintf(out, (size_t)cap, "%s",
                IsSidebarWindow(w->Name) ? kSidebarFriendly : w->Name);
            return 1;
        }
    }
    return 0;
}
void PluginManager::ApiWindowSetSize(const char* title, float w, float h)
{
    if (!s_Instance || !title || w <= 0.0f || h <= 0.0f)
        return;
    for (auto& win : s_Instance->m_Windows)
    {
        if (win.title == title)
        {
            win.wantW = w;
            win.wantH = h;
            return;
        }
    }
}
void* PluginManager::ApiNativeWindow(void)
{
    return (void*)glfwGetWin32Window(Walnut::Application::Get().GetWindowHandle());
}
int PluginManager::ApiFontReload(const char* path, float pixels)
{
    if (!path || !*path)
        return -1;
    // 交给宿主渲染层：下一帧开始前重建图集并重新上传
    Walnut::Application::Get().RequestFontReload(path, pixels);
    WL_INFO_TAG("PLUGIN", "font reload requested: {} @ {:.1f}px", path, pixels);
    return 0;
}
const char* PluginManager::ApiDataDir()
{
    // 插件自己的数据目录：plugins/<name>/data
    // 由 .ruiplug 的位置推导：plugins/<name>/<cfg>/x.ruiplug → plugins/<name>/data
    // 扁平布局 plugins/x.ruiplug → plugins/data（共享）
    if (!s_Instance)
        return "";
    if (!s_Instance->m_CurrentOwnerPath.empty())
    {
        std::filesystem::path dir = Utf8ToPath(s_Instance->m_CurrentOwnerPath).parent_path();
        const std::string cfg = dir.filename().string();
        if (cfg == "Debug" || cfg == "Release" || cfg == "Dist")
            dir = dir.parent_path();
        static std::string s_cache;
        s_cache = PathToUtf8(dir / "data");
        return s_cache.c_str();
    }
    return s_Instance->m_DataDir.c_str();
}
const char* PluginManager::ApiWorkspaceDir()
{
    return s_Instance ? s_Instance->m_WorkspaceDir.c_str() : "";
}
void PluginManager::ApiSetTranslator(const char* (*translate)(const char* source))
{
    if (!s_Instance)
    {
        SetTranslator(translate);
        return;
    }
    if (translate)
    {
        s_Instance->m_TranslatorFn = translate;
        s_Instance->m_TranslatorOwner = s_Instance->m_CurrentOwner;
    }
    else
    {
        s_Instance->m_TranslatorFn = nullptr;
        s_Instance->m_TranslatorOwner.clear();
    }
    s_Instance->ApplyTranslatorState();
    if (translate)
        WL_INFO_TAG("PLUGIN", "Language pack '{}' registered a translator",
            s_Instance->m_TranslatorOwner);
    else
        WL_INFO_TAG("PLUGIN", "Translator cleared (back to English)");
}

// ==========================================================================
// 协议类型插件（v22）
// ==========================================================================
namespace
{
    constexpr const char* kCommonLinkPrefix = "comm.link.";
    constexpr const char* kCommonSerialPrefix = "comm.serial.";

    bool IsCommonLinkKey(const std::string& key)
    {
        return key.rfind(kCommonLinkPrefix, 0) == 0 && key.size() > strlen(kCommonLinkPrefix);
    }

    bool IsCommonSerialKey(const std::string& key)
    {
        return key.rfind(kCommonSerialPrefix, 0) == 0 && key.size() > strlen(kCommonSerialPrefix);
    }

    // "comm.link.*" 是所有协议共用的连接配置；其余 key 属于当前协议 type。
    YAML::Node FindSetting(const YAML::Node* doc, const std::string& type, const std::string& key)
    {
        if (!doc || !*doc || !(*doc).IsMap())
            return {};
        const YAML::Node root = *doc;
        if (IsCommonLinkKey(key))
        {
            const YAML::Node comm = root["comm"];
            if (!comm || !comm.IsMap())
                return {};
            const YAML::Node link = comm["link"];
            if (!link || !link.IsMap())
                return {};
            return link[key.substr(strlen(kCommonLinkPrefix))];
        }
        if (IsCommonSerialKey(key))
        {
            const YAML::Node comm = root["comm"];
            if (!comm || !comm.IsMap())
                return {};
            const YAML::Node serial = comm["serial"];
            if (!serial || !serial.IsMap())
                return {};
            return serial[key.substr(strlen(kCommonSerialPrefix))];
        }
        if (!type.empty())
        {
            const YAML::Node section = root[type];
            if (!section || !section.IsMap())
                return {};
            return section[key];
        }
        return {};
    }

    bool EnsureTypeSection(YAML::Node& root, const std::string& type)
    {
        if (type.empty())
            return false;
        if (!root || root.IsNull())
            root = YAML::Node(YAML::NodeType::Map);
        if (!root.IsMap())
            return false;
        YAML::Node section = root[type];
        if (!section || section.IsNull())
            root[type] = YAML::Node(YAML::NodeType::Map);
        return root[type].IsMap();
    }

    bool EnsureCommonCommSection(YAML::Node& root, const char* sectionName)
    {
        if (!root || root.IsNull())
            root = YAML::Node(YAML::NodeType::Map);
        if (!root.IsMap())
            return false;
        if (!root["comm"] || root["comm"].IsNull())
            root["comm"] = YAML::Node(YAML::NodeType::Map);
        if (!root["comm"].IsMap())
            return false;
        if (!root["comm"][sectionName] || root["comm"][sectionName].IsNull())
            root["comm"][sectionName] = YAML::Node(YAML::NodeType::Map);
        return root["comm"][sectionName].IsMap();
    }

    bool PrepareSettingParent(YAML::Node& root, const std::string& type, const std::string& key,
        YAML::Node& parent, std::string& leaf)
    {
        if (IsCommonLinkKey(key))
        {
            if (!EnsureCommonCommSection(root, "link"))
                return false;
            parent = root["comm"]["link"];
            leaf = key.substr(strlen(kCommonLinkPrefix));
            return true;
        }
        if (IsCommonSerialKey(key))
        {
            if (!EnsureCommonCommSection(root, "serial"))
                return false;
            parent = root["comm"]["serial"];
            leaf = key.substr(strlen(kCommonSerialPrefix));
            return true;
        }
        if (!EnsureTypeSection(root, type))
            return false;
        parent = root[type];
        leaf = key;
        return true;
    }

    bool ReadBoolScalar(const YAML::Node& node, bool& out)
    {
        if (!node || !node.IsScalar())
            return false;
        try
        {
            const std::string s = node.as<std::string>();
            std::string lower;
            lower.reserve(s.size());
            for (char c : s)
                lower.push_back((char)std::tolower((unsigned char)c));
            if (lower == "true" || lower == "1" || lower == "yes" || lower == "on")
            {
                out = true;
                return true;
            }
            if (lower == "false" || lower == "0" || lower == "no" || lower == "off")
            {
                out = false;
                return true;
            }
            out = node.as<bool>();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
}

int PluginManager::ApiProtocolProviderAdd(const RuiProtocolProvider* provider)
{
    if (!s_Instance || !provider || !provider->type || !provider->type[0] ||
        !provider->draw_editor)
        return -1;
    if (s_Instance->m_CurrentOwner.empty())
        return -1;
    constexpr uint32_t v22Size = static_cast<uint32_t>(offsetof(RuiProtocolProvider, schema));
    constexpr uint32_t v23Size = static_cast<uint32_t>(offsetof(RuiProtocolProvider, runtime_field_type));
    constexpr uint32_t v24Size = static_cast<uint32_t>(offsetof(RuiProtocolProvider, message_count));
    constexpr uint32_t v25Size = static_cast<uint32_t>(offsetof(RuiProtocolProvider, command_count));
    if (provider->struct_size != 0 && provider->struct_size < v22Size)
        return -1;

    const std::string type = provider->type;
    for (const auto& existing : s_Instance->m_ProtocolProviders)
        if (existing.type == type)
            return -1;

    ProtocolProviderEntry entry;
    entry.type = type;
    entry.displayName = (provider->display_name && provider->display_name[0])
        ? provider->display_name : type;
    entry.owner = s_Instance->m_CurrentOwner;
    entry.ownerPath = s_Instance->m_CurrentOwnerPath;
    entry.structSize = provider->struct_size;
    entry.drawEditor = provider->draw_editor;
    entry.user = provider->user;
    // v23/v24 字段只有在结构体确实包含它们时才读取；旧插件仍可继续加载。
    if (provider->struct_size >= v23Size)
    {
        entry.schema = provider->schema;
        entry.runtimeCreate = provider->runtime_create;
        entry.runtimeDestroy = provider->runtime_destroy;
        entry.runtimeStart = provider->runtime_start;
        entry.runtimeStop = provider->runtime_stop;
        entry.runtimeReadField = provider->runtime_read_field;
        entry.runtimeInvokeAction = provider->runtime_invoke_action;
    }
    if (provider->struct_size >= v24Size)
    {
        entry.runtimeFieldType = provider->runtime_field_type;
        entry.runtimeReadText = provider->runtime_read_text;
    }
    if (provider->struct_size >= v25Size)
    {
        entry.messageCount = provider->message_count;
        entry.messageAt = provider->message_at;
        entry.runtimeReadMessageField = provider->runtime_read_message_field;
        entry.runtimeReadMessageText = provider->runtime_read_message_text;
        entry.runtimeSendMessage = provider->runtime_send_message;
    }
    if (provider->struct_size >= sizeof(RuiProtocolProvider))
    {
        entry.commandCount = provider->command_count;
        entry.commandAt = provider->command_at;
        entry.runtimeSendCommand = provider->runtime_send_command;
    }
    s_Instance->m_ProtocolProviders.push_back(std::move(entry));
    const ProtocolProviderEntry& added = s_Instance->m_ProtocolProviders.back();
    const bool hasRuntime = added.runtimeCreate && added.runtimeStart &&
        added.runtimeReadMessageField && added.runtimeSendMessage;
    WL_INFO_TAG("PLUGIN", "Protocol provider '{}' ({}) registered by '{}'{}",
        type, added.displayName, s_Instance->m_CurrentOwner,
        hasRuntime ? " [runtime]" : "");
    return 0;
}

std::vector<std::pair<std::string, std::string>> PluginManager::GetProtocolProviders() const
{
    std::vector<std::pair<std::string, std::string>> result;
    for (const auto& p : m_ProtocolProviders)
        if (IsOwnerActive(p.owner))
            result.emplace_back(p.type, p.displayName);
    std::sort(result.begin(), result.end(),
        [](const auto& a, const auto& b) { return a.first < b.first; });
    return result;
}

bool PluginManager::HasProtocolProvider(const std::string& type) const
{
    for (const auto& p : m_ProtocolProviders)
        if (p.type == type && IsOwnerActive(p.owner))
            return true;
    return false;
}

bool PluginManager::DrawProtocolEditor(const std::string& type, const std::string& path,
    uint64_t revision, YAML::Node& doc)
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->drawEditor)
        return false;

    m_ActiveProtocolDoc = &doc;
    m_ActiveProtocolType = type;
    m_ActiveProtocolPath = path;
    BeginPluginCallback(it->owner);
    it->drawEditor(it->user, path.c_str(), revision);
    EndPluginCallback();
    m_ActiveProtocolDoc = nullptr;
    m_ActiveProtocolType.clear();
    m_ActiveProtocolPath.clear();
    return true;
}

bool PluginManager::CopyProtocolSchema(const std::string& type, RuiProtocolSchema& out) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->schema)
        return false;
    const RuiProtocolSchema* schema = it->schema(it->user);
    if (!schema)
        return false;
    if (schema->struct_size != 0 && schema->struct_size < sizeof(RuiProtocolSchema))
        return false;
    if ((schema->field_count > 0 && !schema->fields) ||
        (schema->action_count > 0 && !schema->actions))
        return false;
    out = *schema;
    return true;
}

bool PluginManager::HasProtocolRuntime(const std::string& type) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner))
        return false;
    return it->runtimeCreate && it->runtimeDestroy && it->runtimeStart &&
        it->runtimeStop && it->runtimeReadMessageField && it->runtimeSendMessage;
}

void* PluginManager::ProtocolRuntimeCreate(const std::string& type, const std::string& path)
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeCreate)
        return nullptr;

    YAML::Node doc;
    try
    {
        doc = YAML::LoadFile(path);
    }
    catch (const std::exception& e)
    {
        WL_WARN_TAG("PLUGIN", "协议运行时读取配置失败 '{}': {}", path, e.what());
        return nullptr;
    }

    YAML::Node* savedDoc = m_ActiveProtocolDoc;
    const std::string savedType = m_ActiveProtocolType;
    const std::string savedPath = m_ActiveProtocolPath;
    m_ActiveProtocolDoc = &doc;
    m_ActiveProtocolType = type;
    m_ActiveProtocolPath = path;

    void* instance = nullptr;
    try
    {
        instance = it->runtimeCreate(it->user, path.c_str());
    }
    catch (...)
    {
        instance = nullptr;
    }

    m_ActiveProtocolDoc = savedDoc;
    m_ActiveProtocolType = savedType;
    m_ActiveProtocolPath = savedPath;
    return instance;
}

void PluginManager::ProtocolRuntimeDestroy(const std::string& type, void* instance)
{
    if (!instance)
        return;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeDestroy)
        return;
    it->runtimeDestroy(it->user, instance);
}

int PluginManager::ProtocolRuntimeStart(const std::string& type, void* instance)
{
    if (!instance)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeStart)
        return 0;
    return it->runtimeStart(it->user, instance);
}

void PluginManager::ProtocolRuntimeStop(const std::string& type, void* instance)
{
    if (!instance)
        return;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeStop)
        return;
    it->runtimeStop(it->user, instance);
}

int PluginManager::ProtocolRuntimeReadField(const std::string& type, void* instance,
    const char* fieldId, double* out)
{
    if (!instance || !fieldId || !out)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeReadField)
        return 0;
    return it->runtimeReadField(it->user, instance, fieldId, out);
}

int PluginManager::ProtocolRuntimeInvokeAction(const std::string& type, void* instance,
    const char* actionId, double value)
{
    if (!instance || !actionId)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeInvokeAction)
        return 0;
    return it->runtimeInvokeAction(it->user, instance, actionId, value);
}

uint32_t PluginManager::ProtocolRuntimeFieldType(const std::string& type,
    const char* fieldId)
{
    if (!fieldId)
        return RUI_VALUE_F64;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeFieldType)
        return RUI_VALUE_F64;
    return it->runtimeFieldType(it->user, fieldId);
}

int PluginManager::ProtocolRuntimeReadText(const std::string& type, void* instance,
    const char* fieldId, char* out, int cap)
{
    if (!instance || !fieldId || !out || cap <= 0)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeReadText)
        return 0;
    return it->runtimeReadText(it->user, instance, fieldId, out, cap);
}

uint32_t PluginManager::ProtocolMessageCount(const std::string& type) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->messageCount)
        return 0;
    return it->messageCount(it->user);
}

const RuiProtocolMessageDesc* PluginManager::ProtocolMessageAt(
    const std::string& type, uint32_t index) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->messageAt)
        return nullptr;
    return it->messageAt(it->user, index);
}

uint32_t PluginManager::ProtocolCommandCount(const std::string& type) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->commandCount)
        return 0;
    return it->commandCount(it->user);
}

const RuiProtocolCommandDesc* PluginManager::ProtocolCommandAt(
    const std::string& type, uint32_t index) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->commandAt)
        return nullptr;
    return it->commandAt(it->user, index);
}

int PluginManager::ProtocolRuntimeReadMessageField(const std::string& type,
    void* instance, const char* message, const char* field, double* out)
{
    if (!instance || !message || !field || !out)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeReadMessageField)
        return 0;
    return it->runtimeReadMessageField(it->user, instance, message, field, out);
}

int PluginManager::ProtocolRuntimeReadMessageText(const std::string& type,
    void* instance, const char* message, const char* field, char* out, int cap)
{
    if (!instance || !message || !field || !out || cap <= 0)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeReadMessageText)
        return 0;
    return it->runtimeReadMessageText(it->user, instance, message, field, out, cap);
}

int PluginManager::ProtocolRuntimeSendMessage(const std::string& type,
    void* instance, const char* message, const RuiProtocolFieldValue* values,
    uint32_t count)
{
    if (!instance || !message)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeSendMessage)
        return 0;
    return it->runtimeSendMessage(it->user, instance, message, values, count);
}

int PluginManager::ProtocolRuntimeSendCommand(const std::string& type,
    void* instance, const char* command, const RuiProtocolFieldValue* values,
    uint32_t count)
{
    if (!instance || !command)
        return 0;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) ||
        !it->runtimeSendCommand)
        return 0;
    return it->runtimeSendCommand(it->user, instance, command, values, count);
}

int PluginManager::ApiProtocolSettingGetString(const char* key, char* out, int cap)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key || !out || cap <= 0)
        return 0;
    YAML::Node valueNode = FindSetting(s_Instance->m_ActiveProtocolDoc,
        s_Instance->m_ActiveProtocolType, key);
    if (!valueNode || !valueNode.IsScalar())
        return 0;
    try
    {
        const std::string value = valueNode.as<std::string>();
        std::snprintf(out, (size_t)cap, "%s", value.c_str());
        return 1;
    }
    catch (...)
    {
        return 0;
    }
}

int PluginManager::ApiProtocolSettingGetInt(const char* key, int* out)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key || !out)
        return 0;
    YAML::Node valueNode = FindSetting(s_Instance->m_ActiveProtocolDoc,
        s_Instance->m_ActiveProtocolType, key);
    if (!valueNode || !valueNode.IsScalar())
        return 0;
    try
    {
        *out = valueNode.as<int>();
        return 1;
    }
    catch (...)
    {
        return 0;
    }
}

int PluginManager::ApiProtocolSettingGetBool(const char* key, int* out)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key || !out)
        return 0;
    YAML::Node valueNode = FindSetting(s_Instance->m_ActiveProtocolDoc,
        s_Instance->m_ActiveProtocolType, key);
    if (!valueNode)
        return 0;
    bool value = false;
    if (!ReadBoolScalar(valueNode, value))
        return 0;
    *out = value ? 1 : 0;
    return 1;
}

int PluginManager::ApiProtocolSettingSetString(const char* key, const char* value)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key || !value)
        return 0;
    YAML::Node& root = *s_Instance->m_ActiveProtocolDoc;
    YAML::Node parent;
    std::string leaf;
    if (!PrepareSettingParent(root, s_Instance->m_ActiveProtocolType, key, parent, leaf))
        return 0;
    parent[leaf] = std::string(value);
    return 1;
}

int PluginManager::ApiProtocolSettingSetInt(const char* key, int value)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key)
        return 0;
    YAML::Node& root = *s_Instance->m_ActiveProtocolDoc;
    YAML::Node parent;
    std::string leaf;
    if (!PrepareSettingParent(root, s_Instance->m_ActiveProtocolType, key, parent, leaf))
        return 0;
    parent[leaf] = value;
    return 1;
}

int PluginManager::ApiProtocolSettingSetBool(const char* key, int value)
{
    if (!s_Instance || !s_Instance->m_ActiveProtocolDoc || !key)
        return 0;
    YAML::Node& root = *s_Instance->m_ActiveProtocolDoc;
    YAML::Node parent;
    std::string leaf;
    if (!PrepareSettingParent(root, s_Instance->m_ActiveProtocolType, key, parent, leaf))
        return 0;
    parent[leaf] = value != 0;
    return 1;
}
