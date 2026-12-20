// ============================================================================
// File   : Robot-UI/src/plugin/PluginManager.h
// Module : Plugin / Host
// Brief  : 声明宿主插件管理器接口，管理插件生命周期、UI 扩展、协议与宿主回调
// Details:
//   - 声明 PluginManager 单例，提供插件目录扫描、启停配置、窗口停靠与文件分发接口
//   - 提供协议提供者查询、编辑器绘制及 ProtocolRuntime* / ProtocolMessage* 转发接口
//   - 定义菜单、窗口、悬浮层、定时回调等内部条目并声明 Api* 静态宿主回调函数
// ============================================================================
#pragma once

#include "plugin/PluginInstance.h"
#include "core/Core.h"
#include <filesystem>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>
class RobotStateView;
class LogicGraphEditor;
class LiveStreamManager;
namespace YAML { class Node; }

// ----------------------------------------------------------------------------
// 插件管理器核心类声明
// ----------------------------------------------------------------------------
// 统一管理插件扫描加载、UI 宿主集成、通道权限与协议扩展生命周期
class PluginManager
{
public:
    PluginManager();
    ~PluginManager();
    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;
    static PluginManager* Instance() { return s_Instance; }

    // ----------------------------------------------------------------------------
    // 目录扫描与插件生命周期管理
    // ----------------------------------------------------------------------------
    void SetPluginDirectory(const std::string& dir);
    const std::string& GetPluginDirectory() const { return m_Dir; }
    const std::string& GetPluginDataDir() const { return m_DataDir; }
    // 扫描配置目录中的插件动态库并更新插件元数据列表
    void ScanPlugins();
    void SetPanelOpenCounter(std::function<int()> fn) { m_PanelOpenCounter = std::move(fn); }
    // 重新扫描并刷新插件列表与加载状态
    void RefreshPlugins();
    // 卸载全部已加载插件并清理其注册的宿主资源
    void UnloadAll();
    // 释放所有由插件创建的纹理资源，须在图形上下文销毁前调用
    void ReleaseTextures();
    // 从指定路径加载并初始化单个插件实例
    bool LoadPlugin(const std::string& path);
    // 卸载指定名称的插件并移除其关联菜单、窗口与回调
    void UnloadPlugin(const std::string& name);
    // 启用指定插件并在未加载时触发加载
    void EnablePlugin(const std::string& name);
    void NotifyPluginsChanged();
    // 持久化保存插件窗口的开关与停靠状态
    void SaveWindowState();
    // 恢复此前保存的插件窗口状态配置
    void LoadWindowState();
    // 禁用指定插件并记录到禁用列表
    void DisablePlugin(const std::string& name);
    void EnablePlugins(const std::vector<std::string>& names);
    void SetDisabledPlugins(const std::vector<std::string>& names);
    std::vector<std::string> GetDisabledPluginNames() const;
    bool IsPluginLoaded(const std::string& name) const;
    bool IsPluginEnabled(const std::string& name) const;
    PluginState GetPluginState(const std::string& name) const;
    const PluginInfo* GetPluginInfo(const std::string& name) const;
    size_t GetPluginCount() const { return m_Entries.size(); }
    bool AnyStyleOwnerEnabled() const;
    std::vector<std::string> GetPluginNames() const;
    std::vector<std::string> GetEnabledPluginNames() const;
    void SetLogicGraphEditor(LogicGraphEditor* m) { m_NGM = m; }
    void SetLiveStreamManager(LiveStreamManager* m) { m_LSM = m; }
    void SetRobotState(RobotStateView* rs) { m_RobotState = rs; }
    void SetWorkspaceDir(const std::string& dir) { m_WorkspaceDir = dir; }
    const std::string& GetWorkspaceDir() const { return m_WorkspaceDir; }

    // ----------------------------------------------------------------------------
    // 帧更新、UI 渲染与窗口管理
    // ----------------------------------------------------------------------------
    // 驱动各插件定时 Tick 回调并推进帧更新逻辑
    void OnUpdate(float dt);
    // 渲染插件菜单项、注册窗口、覆盖层与待处理停靠请求
    void OnUIRender();
    std::vector<std::string> GetWindowsOf(const std::string& owner) const;
    void SetPluginsChangedCallback(std::function<void()> cb) { m_OnPluginsChanged = std::move(cb); }
    // 按标题设置插件窗口的打开或关闭状态
    void SetWindowOpen(const char* title, bool open);
    bool HasWindow(const char* title) const;
    // 查询指定插件窗口是否位于目标根停靠节点下
    int WindowInDock(const char* title, unsigned int rootDockId);
    void SetWindowVisible(const char* title, bool visible);
    // 将指定插件窗口请求停靠到目标 ImGui Dock ID
    void DockWindowToDock(const std::string& title, ImGuiID dockId);
    bool IsWindowOpen(const char* title) const;
    std::vector<std::string> GetWindowTitles() const;
    // 按扩展名分发并调用插件注册的文件处理器打开文件
    bool OpenFileWithPlugin(const std::string& utf8Path);

    // ----------------------------------------------------------------------------
    // 协议编辑器与运行时代理
    // ----------------------------------------------------------------------------
    // 获取所有已注册协议提供方的类型标识与显示名称列表
    std::vector<std::pair<std::string, std::string>> GetProtocolProviders() const;
    bool HasProtocolProvider(const std::string& type) const;
    // 调用对应协议提供方绘制指定路径与修订号的协议编辑器界面
    bool DrawProtocolEditor(const std::string& type, const std::string& path,
        uint64_t revision, YAML::Node& doc);
    const std::string& ActiveProtocolType() const { return m_ActiveProtocolType; }
    // 拷贝指定协议类型的模式描述信息到输出结构
    bool CopyProtocolSchema(const std::string& type, RuiProtocolSchema& out) const;
    bool HasProtocolRuntime(const std::string& type) const;
    // 创建指定协议类型与配置文件路径对应的运行时实例
    void* ProtocolRuntimeCreate(const std::string& type, const std::string& path);
    // 销毁协议运行时实例并释放其关联状态
    void  ProtocolRuntimeDestroy(const std::string& type, void* instance);
    // 启动指定协议运行时实例并开始数据收发
    int   ProtocolRuntimeStart(const std::string& type, void* instance);
    // 停止指定协议运行时实例
    void  ProtocolRuntimeStop(const std::string& type, void* instance);
    // 从协议运行时实例读取指定数值字段
    int   ProtocolRuntimeReadField(const std::string& type, void* instance,
                                   const char* fieldId, double* out);
    // 向协议运行时实例触发指定动作并传入参数值
    int   ProtocolRuntimeInvokeAction(const std::string& type, void* instance,
                                      const char* actionId, double value);
    uint32_t ProtocolRuntimeFieldType(const std::string& type, const char* fieldId);
    int   ProtocolRuntimeReadText(const std::string& type, void* instance,
                                  const char* fieldId, char* out, int cap);
    uint32_t ProtocolMessageCount(const std::string& type) const;
    const RuiProtocolMessageDesc* ProtocolMessageAt(const std::string& type,
                                                    uint32_t index) const;
    uint32_t ProtocolCommandCount(const std::string& type) const;
    const RuiProtocolCommandDesc* ProtocolCommandAt(const std::string& type,
                                                    uint32_t index) const;
    // 读取协议运行时指定消息中的数值字段
    int   ProtocolRuntimeReadMessageField(const std::string& type, void* instance,
                                          const char* message, const char* field,
                                          double* out);
    int   ProtocolRuntimeReadMessageText(const std::string& type, void* instance,
                                         const char* message, const char* field,
                                         char* out, int cap);
    // 向协议运行时实例发送带字段值数组的协议消息
    int   ProtocolRuntimeSendMessage(const std::string& type, void* instance,
                                     const char* message,
                                     const RuiProtocolFieldValue* values,
                                     uint32_t count);
    // 向协议运行时实例下发带字段值数组的协议命令
    int   ProtocolRuntimeSendCommand(const std::string& type, void* instance,
                                     const char* command,
                                     const RuiProtocolFieldValue* values,
                                     uint32_t count);
    const RuiHostApi* HostApi() const { return &m_HostApi; }
private:

    // ----------------------------------------------------------------------------
    // 内部注册表项与宿主资源条目
    // ----------------------------------------------------------------------------
    // 卸载指定插件模块并清理其持有的全部注册表条目
    bool UnloadModule(const std::string& name);
    // 插件注册的菜单项条目及其回调上下文
    struct MenuEntry
    {
        std::string path;
        std::string owner;
        std::string ownerPath;
        void (*callback)(void* user) = nullptr;
        void* user = nullptr;
        int    handle = 0;
    };
    // 插件注册的 UI 窗口条目及开关、可见性与尺寸期望
    struct WindowEntry
    {
        std::string title;
        std::string owner;
        std::string ownerPath;
        void (*draw)(void* user, int* open) = nullptr;
        void* user = nullptr;
        bool   open = true;
        bool   visible = true;
        int    handle = 0;
        float  wantW = 0.0f;
        float  wantH = 0.0f;
    };
    // 插件注册的视口覆盖层绘制条目
    struct OverlayEntry
    {
        std::string owner;
        std::string ownerPath;
        void (*draw)(void* user) = nullptr;
        void* user = nullptr;
        int    handle = 0;
    };
    // 插件注册的文件扩展名处理器条目
    struct FileHandlerEntry
    {
        std::string owner;
        std::string ownerPath;
        std::vector<std::string> exts;
        void (*open)(void* user, const char* path_utf8) = nullptr;
        void* user = nullptr;
        int   handle = 0;
    };
    // 插件导出的扩展 API 注册条目及版本信息
    struct ExtensionEntry
    {
        std::string id;
        uint32_t    version = 0;
        std::string owner;
        void*       api = nullptr;
    };
    // 协议插件注册的编辑器与运行时函数指针表
    struct ProtocolProviderEntry
    {
        std::string type;
        std::string displayName;
        std::string owner;
        std::string ownerPath;
        uint32_t    structSize = 0;
        void (*drawEditor)(void* user, const char* path, uint64_t revision) = nullptr;
        void*       user = nullptr;
        const RuiProtocolSchema* (*schema)(void* user) = nullptr;
        void* (*runtimeCreate)(void* user, const char* path) = nullptr;
        void  (*runtimeDestroy)(void* user, void* instance) = nullptr;
        int   (*runtimeStart)(void* user, void* instance) = nullptr;
        void  (*runtimeStop)(void* user, void* instance) = nullptr;
        int   (*runtimeReadField)(void* user, void* instance,
                                  const char* fieldId, double* out) = nullptr;
        int   (*runtimeInvokeAction)(void* user, void* instance,
                                     const char* actionId, double value) = nullptr;
        uint32_t (*runtimeFieldType)(void* user, const char* fieldId) = nullptr;
        int   (*runtimeReadText)(void* user, void* instance,
                                 const char* fieldId, char* out, int cap) = nullptr;
        uint32_t (*messageCount)(void* user) = nullptr;
        const RuiProtocolMessageDesc* (*messageAt)(void* user, uint32_t index) = nullptr;
        int   (*runtimeReadMessageField)(void* user, void* instance,
                                         const char* message, const char* field,
                                         double* out) = nullptr;
        int   (*runtimeReadMessageText)(void* user, void* instance,
                                        const char* message, const char* field,
                                        char* out, int cap) = nullptr;
        int   (*runtimeSendMessage)(void* user, void* instance,
                                    const char* message,
                                    const RuiProtocolFieldValue* values,
                                    uint32_t count) = nullptr;
        uint32_t (*commandCount)(void* user) = nullptr;
        const RuiProtocolCommandDesc* (*commandAt)(void* user, uint32_t index) = nullptr;
        int   (*runtimeSendCommand)(void* user, void* instance,
                                    const char* command,
                                    const RuiProtocolFieldValue* values,
                                    uint32_t count) = nullptr;
    };
    // 插件注册的周期性更新回调条目及累积计时器
    struct TickEntry
    {
        std::string owner;
        std::string ownerPath;
        void (*callback)(void* user, float dt) = nullptr;
        void* user = nullptr;
        float  interval = 0.0f;
        float  accum = 0.0f;
    };

    // ----------------------------------------------------------------------------
    // 内部辅助与上下文校验
    // ----------------------------------------------------------------------------
    // 判断指定所有者插件当前是否处于已启用且活跃状态
    bool IsOwnerActive(const std::string& owner) const;
    // 切换当前回调上下文为指定插件，用于权限与资源归属校验
    void BeginPluginCallback(const std::string& owner);
    // 恢复此前保存的回调上下文并清除临时权限状态
    void EndPluginCallback();
    void ApplyTranslatorState();
    // 填充当前运行态数值快照供插件查询
    int  FillSnapshot(RuiStateSnapshot* out) const;
    bool ReadPath(const std::string& path, double& value) const;

    // ----------------------------------------------------------------------------
    // C ABI 静态宿主回调接口
    // ----------------------------------------------------------------------------
    static void        ApiLog(int level, const char* message);
    static void* ApiImGuiContext();
    static int         ApiMenuAdd(const char* path, void (*callback)(void*), void* user);
    static void        ApiMenuRemove(int handle);
    static int         ApiWindowAdd(const char* title, void (*draw)(void*, int*), void* user);
    static void        ApiWindowRemove(int handle);
    static void        ApiWindowSetOpen(const char* title, int open);
    static int         ApiWindowIsOpen(const char* title);
    static int         ApiTickAdd(void (*callback)(void*, float), void* user, float interval);
    static int         ApiStateSnapshot(RuiStateSnapshot* out);
    static double      ApiStateGet(const char* path, int* ok);
    static void        ApiFrameToggle(int flatIndex);
    static void        ApiFrameSendOnce(int flatIndex);
    static const char* ApiDataDir();
    static int ApiFontReload(const char* path, float pixels);
    static int ApiPanelRect(const char* title, int out[4]);
    static int ApiPanelList(const char** out, int maxCount);
    static void* ApiNativeWindow(void);
    static int   ApiOverlayAdd(void (*draw)(void* user), void* user);
    static void  ApiOverlayRemove(int handle);
    static void  ApiWindowSetSize(const char* title, float w, float h);
    static int   ApiPanelAt(int x, int y, char* out, int cap);
    static int   ApiWindowInDock(const char* title, unsigned int rootDockId);
    static void  ApiWindowSetVisible(const char* title, int visible);
    static int   ApiWindowListOpen(const char** out, int cap);
    static int   ApiPanelOpenCount();
    static int   ApiFileHandlerAdd(const char* exts, void (*open)(void*, const char*), void* user);
    static void  ApiFileHandlerRemove(int handle);
    static void* ApiTextureCreate(int w, int h, const void* rgba);
    static void  ApiTextureUpdate(void* tex, int w, int h, const void* rgba);
    static void  ApiTextureDestroy(void* tex);
    static int   ApiExtensionExport(const char* id, uint32_t version, void* api);
    static void* ApiExtensionImport(const char* id, uint32_t minVersion, uint32_t* outVersion);
    static int   ApiCatalogSubscribe(void (*callback)(const RuiCatalogEvent*, void*), void* user);
    static void  ApiCatalogUnsubscribe(int token);
    static int   ApiChannelSubscribe(const char* id, uint32_t minIntervalMs,
        void (*callback)(const RuiSample*, void*), void* user);
    static void  ApiChannelUnsubscribe(int token);
    static int   ApiChannelPublish(const RuiSample* sample);
    static int   ApiChannelWrite(const RuiSample* sample);
    static int   ApiProtocolProviderAdd(const RuiProtocolProvider* provider);
    static int   ApiProtocolSettingGetString(const char* key, char* out, int cap);
    static int   ApiProtocolSettingGetInt(const char* key, int* out);
    static int   ApiProtocolSettingGetBool(const char* key, int* out);
    static int   ApiProtocolSettingSetString(const char* key, const char* value);
    static int   ApiProtocolSettingSetInt(const char* key, int value);
    static int   ApiProtocolSettingSetBool(const char* key, int value);
    static const char* ApiWorkspaceDir();
    static void        ApiSetTranslator(const char* (*translate)(const char* source));
    static PluginManager* s_Instance;
    // 将 UTF-8 字符串安全转换为 std::filesystem::path
    static std::filesystem::path Utf8ToPath(const std::string& s);
    // 将 std::filesystem::path 转换为 UTF-8 编码字符串
    static std::string PathToUtf8(const std::filesystem::path& path);

    // ----------------------------------------------------------------------------
    // 管理器内部状态与资源注册表
    // ----------------------------------------------------------------------------
    RuiHostApi m_HostApi{};
    std::string m_Dir;
    std::string m_DataDir;
    std::vector<std::filesystem::path> m_ScanDirs;

    // ----------------------------------------------------------------------------
    // 当前回调上下文与权限快照
    // ----------------------------------------------------------------------------
    std::string m_CurrentOwner;
    std::string m_CurrentOwnerPath;
    std::string m_CurrentOwnerId;
    std::vector<std::string> m_CurrentProvides;
    std::vector<std::string> m_CurrentRequires;
    std::vector<std::string> m_CurrentChannels;
    std::vector<PluginInfo>   m_Entries;
    std::vector<std::unique_ptr<Plugin>> m_Plugins;
    std::vector<MenuEntry>    m_Menu;
    std::vector<WindowEntry>  m_Windows;
    std::map<std::string, ImGuiID> m_DockRequests;
    std::function<int()> m_PanelOpenCounter;
    std::set<std::string>     m_PendingFocus;
    std::function<void()>     m_OnPluginsChanged;
    std::vector<TickEntry>    m_Ticks;
    std::vector<FileHandlerEntry> m_FileHandlers;
    std::vector<ExtensionEntry> m_Extensions;
    std::vector<ProtocolProviderEntry> m_ProtocolProviders;
    YAML::Node* m_ActiveProtocolDoc = nullptr;
    std::string m_ActiveProtocolType;
    std::string m_ActiveProtocolPath;
    std::map<void*, void*>      m_Textures;
    std::vector<OverlayEntry> m_Overlays;
    std::set<std::string>     m_Disabled;
    const char* (*m_TranslatorFn)(const char*) = nullptr;
    std::string               m_TranslatorOwner;
    int                       m_NextHandle = 1;
    LogicGraphEditor* m_NGM = nullptr;
    LiveStreamManager* m_LSM = nullptr;
    RobotStateView* m_RobotState = nullptr;
    std::string            m_WorkspaceDir;
};
