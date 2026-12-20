// ============================================================================
// File   : Robot-UI/src/plugin/PluginHostApi.cpp
// Module : Plugin / Host
// Brief  : 实现 PluginManager 向插件暴露的宿主 API 回调及协议运行时桥接
// Details:
//   - 实现日志、ImGui 上下文、菜单、窗口、面板查询、覆盖层、字体及数据目录等 Api* 回调
//   - 提供状态快照、帧触发与 YAML 协议配置读写辅助（如 ApiProtocolSettingSetInt/Bool）
//   - 实现协议提供者注册及编辑器绘制、Schema 复制与运行时启停/字段命令转发方法
// ============================================================================
#include "plugin/PluginManager.h"
#include "platform/FileService.h"
#include "Walnut/Image.h"
#include "..\..\..\plugins\sdk\rui_plugin.h"
#include "core/Core.h"
#include "core/StringUtil.h"
#include "ui/editors/LogicGraphCanvas.h"
#include "model/LogicGraphModel.h"
#include "model/InputModel.h"
#include "runtime/bus/ChannelHub.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/input/InputRuntime.h"
#include "ui/common/Style.h"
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
#include <fstream>
namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 基础日志与插件扩展注册接口
// ----------------------------------------------------------------------------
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
// 注册插件菜单项并绑定当前插件归属信息与自增句柄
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
// 按句柄从插件菜单列表移除对应菜单项
void PluginManager::ApiMenuRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& menu = s_Instance->m_Menu;
    menu.erase(std::remove_if(menu.begin(), menu.end(),
        [handle](const MenuEntry& e) { return e.handle == handle; }),
        menu.end());
}
// 注册插件窗口，同插件重复标题复用原句柄，跨插件冲突返回失败
int PluginManager::ApiWindowAdd(const char* title, void (*draw)(void*, int*), void* user)
{
    if (!s_Instance || !title || !draw)
        return -1;
    for (const auto& w : s_Instance->m_Windows)
    {
        if (w.title != title)
            continue;
        if (w.owner != s_Instance->m_CurrentOwner)
        {
            WL_ERROR_TAG("PLUGIN", "窗口 '{}' 已被插件 '{}' 占用", title, w.owner);
            return -1;
        }
        return w.handle;
    }
    WindowEntry entry;
    entry.title = title;
    entry.owner = s_Instance->m_CurrentOwner;
    entry.ownerPath = s_Instance->m_CurrentOwnerPath;
    entry.draw = draw;
    entry.user = user;
    entry.open = false;
    entry.handle = s_Instance->m_NextHandle++;
    s_Instance->m_Windows.push_back(std::move(entry));
    return s_Instance->m_Windows.back().handle;
}
// 按句柄移除窗口，仅允许属主插件或全局上下文执行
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
// 注册周期性 Tick 回调并返回在列表中的索引句柄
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
// 按路径查询运行时状态数值并通过 ok 指针反馈是否命中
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
    (void)flatIndex;
}
void PluginManager::ApiFrameSendOnce(int flatIndex)
{
    (void)flatIndex;
}

// ----------------------------------------------------------------------------
// ImGui 面板查询与覆盖层接口
// ----------------------------------------------------------------------------
static const char* kSidebarRawName = "##SidebarFixed";
static const char* kSidebarFriendly = "Sidebar";
static bool IsSidebarWindow(const char* rawName)
{
    return rawName && std::strcmp(rawName, kSidebarRawName) == 0;
}
static const char* ToRawPanelName(const char* friendly)
{
    if (friendly && std::strcmp(friendly, kSidebarFriendly) == 0)
        return kSidebarRawName;
    return friendly;
}
// 按原始窗口名查找 ImGui 窗口，优先返回活跃实例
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
        if (w->Active || w->WasActive)
            return w;
        if (!fallback)
            fallback = w;
    }
    return fallback;
}
// 获取指定面板在主视口帧缓冲坐标系下的像素矩形
int PluginManager::ApiPanelRect(const char* title, int out[4])
{
    if (!out)
        return 0;
    ImGuiWindow* w = FindImGuiWindow(ToRawPanelName(title));
    if (!w)
        return 0;
    if (!w->Active && !w->WasActive)
        return 0;
    ImGuiIO& io = ImGui::GetIO();
    int fbW = 0, fbH = 0;
    GLFWwindow* win = Walnut::Application::Get().GetWindowHandle();
    if (win)
        glfwGetFramebufferSize(win, &fbW, &fbH);
    // 按帧缓冲与逻辑显示尺寸比例换算 DPI 缩放并裁剪至主视口
    float scale = 1.0f;
    if (io.DisplaySize.x > 0.0f && fbW > 0)
        scale = (float)fbW / io.DisplaySize.x;
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    const float vpW = ImGui::GetMainViewport()->Size.x * scale;
    const float vpH = ImGui::GetMainViewport()->Size.y * scale;
    float x0 = std::max(0.0f, (w->Pos.x - origin.x) * scale);
    float y0 = std::max(0.0f, (w->Pos.y - origin.y) * scale);
    float x1 = std::min(vpW, (w->Pos.x - origin.x + w->Size.x) * scale);
    float y1 = std::min(vpH, (w->Pos.y - origin.y + w->Size.y) * scale);
    if (x1 - x0 < 32.0f || y1 - y0 < 32.0f)
        return 0;
    out[0] = (int)x0;
    out[1] = (int)y0;
    out[2] = (int)(x1 - x0);
    out[3] = (int)(y1 - y0);
    return 1;
}
// 枚举当前可见或停靠选中的有效面板名称并映射侧边栏别名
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
        if (!w || !w->Name || !w->Name[0])
            continue;
        if (w->Name[0] == '#' && !IsSidebarWindow(w->Name))
            continue;
        // 停靠窗口仅保留当前选中标签页，非停靠窗口要求处于活跃状态
        if (ImGuiDockNode* node = w->DockNode)
        {
            if (node->SelectedTabId != w->TabId)
                continue;
        }
        else if (!w->Active && !w->WasActive)
        {
            continue;
        }
        if ((w->Flags & ImGuiWindowFlags_ChildWindow) && std::strchr(w->Name, '/'))
            continue;
        if (w->Size.x < 32.0f || w->Size.y < 32.0f)
            continue;
        if (w->Pos.x < -1.0f || w->Pos.y < -1.0f)
            continue;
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
// 注册屏幕绘制覆盖层回调并返回自增句柄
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
// 按句柄移除已注册的屏幕覆盖层回调
void PluginManager::ApiOverlayRemove(int handle)
{
    if (!s_Instance)
        return;
    auto& v = s_Instance->m_Overlays;
    v.erase(std::remove_if(v.begin(), v.end(),
        [&](const OverlayEntry& e) { return e.handle == handle; }),
        v.end());
}
// 按坐标逆序命中检测最顶层可见面板并写入名称缓冲区
int PluginManager::ApiPanelAt(int x, int y, char* out, int cap)
{
    if (!out || cap <= 0)
        return 0;
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx)
        return 0;
    const ImVec2 m((float)x, (float)y);
    // 从窗口列表末尾逆序遍历以匹配 ImGui 渲染最顶层窗口
    for (int i = ctx->Windows.Size - 1; i >= 0; --i)
    {
        ImGuiWindow* w = ctx->Windows[i];
        if (!w || !w->Name || !w->Name[0])
            continue;
        if (w->Name[0] == '#' && !IsSidebarWindow(w->Name))
            continue;
        if (ImGuiDockNode* node = w->DockNode)
        {
            if (node->SelectedTabId != w->TabId)
                continue;
        }
        else if (!w->Active && !w->WasActive)
        {
            continue;
        }
        if (w->IsFallbackWindow)
            continue;
        if (std::strncmp(w->Name, "Debug##", 7) == 0)
            continue;
        if (std::strcmp(w->Name, "DockSpaceWindow") == 0)
            continue;
        if ((w->Flags & ImGuiWindowFlags_ChildWindow) && std::strchr(w->Name, '/'))
            continue;
        if (w->Size.x < 32.0f || w->Size.y < 32.0f)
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
// 设置已注册插件窗口的期望尺寸，供后续绘制应用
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

// ----------------------------------------------------------------------------
// 平台资源、路径与本地化接口
// ----------------------------------------------------------------------------
void* PluginManager::ApiNativeWindow(void)
{
    return (void*)glfwGetWin32Window(Walnut::Application::Get().GetWindowHandle());
}
// 向宿主应用请求按指定路径与像素大小异步重载字体
int PluginManager::ApiFontReload(const char* path, float pixels)
{
    if (!path || !*path)
        return -1;
    Walnut::Application::Get().RequestFontReload(path, pixels);
    WL_INFO_TAG("PLUGIN", "font reload requested: {} @ {:.1f}px", path, pixels);
    return 0;
}
// 返回当前插件或宿主的数据目录 UTF-8 路径
const char* PluginManager::ApiDataDir()
{
    if (!s_Instance)
        return "";
    if (!s_Instance->m_CurrentOwnerPath.empty())
    {
        std::filesystem::path dir = Utf8ToPath(s_Instance->m_CurrentOwnerPath).parent_path();
        const std::string cfg = FileService::PathToUtf8(dir.filename());
        // 若插件位于构建配置子目录下则上溯一级再拼接 data 目录
        if (cfg == "Debug" || cfg == "Release" || cfg == "Dist")
            dir = dir.parent_path();
        // 使用静态字符串缓存返回指针，后续调用会覆盖前一次结果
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
// 注册或清空全局文本翻译回调并同步刷新翻译器状态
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

// ----------------------------------------------------------------------------
// 插件配置 YAML 节点辅助函数
// ----------------------------------------------------------------------------
// 匿名命名空间，封装配置键的公共前缀路由与 YAML 节点构造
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

    // 按配置类型与键名查找 YAML 节点，自动路由公共通信前缀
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

    // 确保根节点下存在指定插件类型的 Map 配置节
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

    // 确保根节点下存在 comm 及其指定子节的 Map 结构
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

    // 解析配置键所属父节点与叶键名，必要时自动创建缺失节点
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

    // 解析 YAML 标量节点为布尔值并兼容常见开关文本写法
    bool ReadBoolScalar(const YAML::Node& node, bool& out)
    {
        if (!node || !node.IsScalar())
            return false;
        try
        {
            const std::string s = node.as<std::string>();
            const std::string lower = rui::ToLower(s);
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
            // 常见开关文本未命中时回退至 YAML::Node 默认布尔解析
            out = node.as<bool>();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }
}

// ----------------------------------------------------------------------------
// 协议提供者注册与查询
// ----------------------------------------------------------------------------
// 注册插件协议提供者并校验必填回调、ABI 版本与类型唯一性
int PluginManager::ApiProtocolProviderAdd(const RuiProtocolProvider* provider)
{
    if (!s_Instance || !provider || !provider->type || !provider->type[0] ||
        !provider->draw_editor)
        return -1;
    if (s_Instance->m_CurrentOwner.empty())
        return -1;
    // 按各版本新增字段偏移区分结构体大小，struct_size 为 0 按 v22 处理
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

// 汇总活跃插件提供的协议类型与显示名称并按类型字典序返回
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

// ----------------------------------------------------------------------------
// 协议编辑器与 Schema 接口
// ----------------------------------------------------------------------------
// 建立活动协议文档上下文并调用插件提供的协议编辑器绘制回调
bool PluginManager::DrawProtocolEditor(const std::string& type, const std::string& path,
    uint64_t revision, YAML::Node& doc)
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner) || !it->drawEditor)
        return false;

    // 回调期间绑定活动协议上下文以支持编辑器读写配置，结束后清空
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

// 获取并校验协议提供者的 RuiProtocolSchema 后拷贝至输出参数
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
    // 拦截计数非零但数组指针为空的无效 Schema，避免后续越界访问
    if ((schema->field_count > 0 && !schema->fields) ||
        (schema->action_count > 0 && !schema->actions))
        return false;
    out = *schema;
    return true;
}

// ----------------------------------------------------------------------------
// 协议运行时生命周期与字段读写
// ----------------------------------------------------------------------------
// 检查协议提供者是否处于活跃状态且具备完整的运行时核心回调
bool PluginManager::HasProtocolRuntime(const std::string& type) const
{
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !IsOwnerActive(it->owner))
        return false;
    return it->runtimeCreate && it->runtimeDestroy && it->runtimeStart &&
        it->runtimeStop && it->runtimeReadMessageField && it->runtimeSendMessage;
}

// 加载配置文件并设置协议上下文后创建协议运行时实例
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
        // 通过 Utf8ToPath 转换配置路径以兼容跨平台非 ASCII 文件名
        std::ifstream ifs(Utf8ToPath(path), std::ios::binary);
        if (!ifs.is_open())
        {
            WL_WARN_TAG("PLUGIN", "协议运行时无法打开配置文件 '{}'", path);
            return nullptr;
        }
        doc = YAML::Load(ifs);
    }
    catch (const std::exception& e)
    {
        WL_WARN_TAG("PLUGIN", "协议运行时读取配置失败 '{}': {}", path, e.what());
        return nullptr;
    }

    // 保存并恢复外层协议上下文与插件路径以支持运行时创建期间安全重入
    YAML::Node* savedDoc = m_ActiveProtocolDoc;
    const std::string savedType = m_ActiveProtocolType;
    const std::string savedPath = m_ActiveProtocolPath;
    const std::string savedOwnerPath = m_CurrentOwnerPath;
    m_ActiveProtocolDoc = &doc;
    m_ActiveProtocolType = type;
    m_ActiveProtocolPath = path;
    BeginPluginCallback(it->owner);
    m_CurrentOwnerPath = it->ownerPath;

    void* instance = nullptr;
    // 吞掉 runtimeCreate 异常以确保外层上下文和插件作用域正常还原
    try
    {
        instance = it->runtimeCreate(it->user, path.c_str());
    }
    catch (...)
    {
        instance = nullptr;
    }

    m_CurrentOwnerPath = savedOwnerPath;
    EndPluginCallback();
    m_ActiveProtocolDoc = savedDoc;
    m_ActiveProtocolType = savedType;
    m_ActiveProtocolPath = savedPath;
    return instance;
}

// 销毁协议运行时实例，插件停用后仍执行释放
void PluginManager::ProtocolRuntimeDestroy(const std::string& type, void* instance)
{
    if (!instance)
        return;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    // 刻意不检查 IsOwnerActive，确保停用或卸载插件后仍能释放实例
    if (it == m_ProtocolProviders.end() || !it->runtimeDestroy)
        return;
    it->runtimeDestroy(it->user, instance);
}

// 仅在所属插件活跃时启动指定的协议运行时实例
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

// 停止协议运行时实例，不校验插件活跃状态以保证停用清理
void PluginManager::ProtocolRuntimeStop(const std::string& type, void* instance)
{
    if (!instance)
        return;
    const auto it = std::find_if(m_ProtocolProviders.begin(), m_ProtocolProviders.end(),
        [&](const ProtocolProviderEntry& p) { return p.type == type; });
    if (it == m_ProtocolProviders.end() || !it->runtimeStop)
        return;
    it->runtimeStop(it->user, instance);
}

// 从协议运行时读取指定字段的 double 数值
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

// 在协议运行时上触发指定动作并传入目标数值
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

// 查询协议字段值类型，未实现回调时默认回退为 RUI_VALUE_F64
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

// 从协议运行时读取指定字段的文本内容到调用方缓冲区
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

// ----------------------------------------------------------------------------
// 协议消息与命令元数据查询
// ----------------------------------------------------------------------------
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

// ----------------------------------------------------------------------------
// 协议消息与命令运行时收发
// ----------------------------------------------------------------------------
// 按消息名与字段名读取协议运行时中的数值字段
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

// 按消息名与字段名读取协议运行时中的文本字段到缓冲区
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

// 通过协议运行时发送携带字段值数组的指定消息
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

// 通过协议运行时下发携带参数数组的指定控制命令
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

// ----------------------------------------------------------------------------
// 活动协议配置读写 Host API
// ----------------------------------------------------------------------------
// 从当前活动协议 YAML 文档读取字符串配置并写入定长缓冲区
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

// 从当前活动协议 YAML 文档读取整型配置，缺失或转换失败返回 0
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

// 从当前活动协议 YAML 文档读取布尔配置并转换为 0 或 1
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

// 向当前活动协议 YAML 文档写入字符串配置，必要时创建父节点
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

// 向当前活动协议 YAML 文档写入整型配置，必要时创建父节点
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

// 向当前活动协议 YAML 文档写入布尔配置，非零值映射为 true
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
