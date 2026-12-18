#pragma once
// ==========================================================================
// PluginManager.h — 插件加载与管理
// --------------------------------------------------------------------------
// PluginManager — 原生插件（.ruiplug）宿主
// 插件是进程内动态库，加载方式与 ImHex 一致：
// LoadLibraryW → 解析 5 个导出符号 → 版本闸门 → setImGuiContext
// → setHostApi → initializePlugin
// 宿主对外提供一张 C 函数表（RuiHostApi），插件通过它画窗口、加菜单、
// 读状态、下发指令。表由本类填充，生命周期 == PluginManager 生命周期。
// 与旧子进程实现相比：
// - 没有 JSON-RPC、没有管道、没有线程 join（因此也不再有死锁）；
// - 插件注册的窗口/菜单按「正在初始化的插件」归属，可随停用一起隐藏；
// - 崩溃即宿主崩溃 —— 这是选型的已知代价，见 docs/13。
// ==========================================================================
#include "Plugin.h"
#include "..\core\Core.h"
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
class PluginManager
{
public:
    PluginManager();
    ~PluginManager();
    PluginManager(const PluginManager&) = delete;
    PluginManager& operator=(const PluginManager&) = delete;
    static PluginManager* Instance() { return s_Instance; }
    // ---- 目录 ----
    void SetPluginDirectory(const std::string& dir);
    const std::string& GetPluginDirectory() const { return m_Dir; }
    const std::string& GetPluginDataDir() const { return m_DataDir; }
    // ---- 生命周期 ----
    void ScanPlugins();
    // 宿主把「统计内置面板打开数」的实现注入进来
    void SetPanelOpenCounter(std::function<int()> fn) { m_PanelOpenCounter = std::move(fn); }      // 扫描目录 + 加载 + 初始化
    void RefreshPlugins();   // 卸载后重新扫描
    void UnloadAll();
    // 设备销毁前释放插件创建的 Vulkan 纹理（不卸载插件代码）
    void ReleaseTextures();
    // 兼容旧接口：LoadPlugin 等价于「重新扫描」（原生插件按文件加载）
    bool LoadPlugin(const std::string& path);
    void UnloadPlugin(const std::string& name);
    // 停用/启用只影响渲染与回调，不卸载动态库（卸载会让插件注册的 ImGui
    // 资源失效，且 initializePlugin 无法安全重入）。
    void EnablePlugin(const std::string& name);
    void NotifyPluginsChanged();
    // 插件窗口开关状态（<plugins>/window_state.txt）
    void SaveWindowState();
    void LoadWindowState();
    void DisablePlugin(const std::string& name);
    void EnablePlugins(const std::vector<std::string>& names);
    // 整组设置停用列表（.kernel 恢复用；空列表 = 全部启用）
    void SetDisabledPlugins(const std::vector<std::string>& names);
    std::vector<std::string> GetDisabledPluginNames() const;
    // ---- 查询 ----
    bool IsPluginLoaded(const std::string& name) const;
    bool IsPluginEnabled(const std::string& name) const;
    PluginState GetPluginState(const std::string& name) const;
    const PluginInfo* GetPluginInfo(const std::string& name) const;
    size_t GetPluginCount() const { return m_Entries.size(); }
    // 是否有启用中的插件接管界面风格（有则宿主不回退默认风格）
    bool AnyStyleOwnerEnabled() const;
    std::vector<std::string> GetPluginNames() const;
    std::vector<std::string> GetEnabledPluginNames() const;
    // ---- 依赖注入（保持既有调用点不变） ----
    void SetLogicGraphEditor(LogicGraphEditor* m) { m_NGM = m; }
    void SetLiveStreamManager(LiveStreamManager* m) { m_LSM = m; }
    void SetRobotState(RobotStateView* rs) { m_RobotState = rs; }
    // 当前工作区文件夹（供插件自己保存自己的数据）；空串表示未打开工作区
    void SetWorkspaceDir(const std::string& dir) { m_WorkspaceDir = dir; }
    const std::string& GetWorkspaceDir() const { return m_WorkspaceDir; }
    // ---- 每帧驱动 ----
    void OnUpdate(float dt);   // tick 回调
    void OnUIRender();         // 插件窗口
    std::vector<std::string> GetWindowsOf(const std::string& owner) const;
    // 插件启停/重扫描后回调，宿主据此退回默认风格
    void SetPluginsChangedCallback(std::function<void()> cb) { m_OnPluginsChanged = std::move(cb); }
    // ---- 窗口控制（供插件表 / 宿主快捷键使用） ----
    void SetWindowOpen(const char* title, bool open);
    // 该窗口是否还存在（插件卸载后窗口会消失）
    bool HasWindow(const char* title) const;
    // host 内部用：窗口是否停靠在 rootDockId 这块 DockSpace 里
    int WindowInDock(const char* title, unsigned int rootDockId);
    void SetWindowVisible(const char* title, bool visible);
    // 把某个插件窗口停靠到指定 DockSpace（下一帧生效一次）
    void DockWindowToDock(const std::string& title, ImGuiID dockId);
    bool IsWindowOpen(const char* title) const;
    std::vector<std::string> GetWindowTitles() const;
    // ---- 文件打开路由（v13）：交给声明了该后缀的插件 ----
    bool OpenFileWithPlugin(const std::string& utf8Path);
    // ---- 协议类型插件（v22）----
    std::vector<std::pair<std::string, std::string>> GetProtocolProviders() const;
    bool HasProtocolProvider(const std::string& type) const;
    // 在 Protocol 编辑器内绘制插件的类型页；doc 指向当前 .protocol 根 YAML。
    bool DrawProtocolEditor(const std::string& type, const std::string& path,
        uint64_t revision, YAML::Node& doc);
    // 当前 .protocol 文档是否已切到另一个类型/文件（调试/自动化用）
    const std::string& ActiveProtocolType() const { return m_ActiveProtocolType; }
    // ---- 协议运行时（v23/v24 / 通用消息 v25）----
    // 旧 v23/v24 schema 接口兼容；v25 以后宿主不再用插件 schema 定义字段。
    bool CopyProtocolSchema(const std::string& type, RuiProtocolSchema& out) const;
    bool HasProtocolRuntime(const std::string& type) const;
    // 以下接口只允许在 UI 线程（插件 tick/界面回调之外）调用。
    // create 会在插件回调期间临时把 path 下的 .protocol 设为活动文档，
    // 让插件继续通过 protocol_setting_* 读取 comm/类型专属配置。
    void* ProtocolRuntimeCreate(const std::string& type, const std::string& path);
    void  ProtocolRuntimeDestroy(const std::string& type, void* instance);
    int   ProtocolRuntimeStart(const std::string& type, void* instance);
    void  ProtocolRuntimeStop(const std::string& type, void* instance);
    int   ProtocolRuntimeReadField(const std::string& type, void* instance,
                                   const char* fieldId, double* out);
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
    int   ProtocolRuntimeReadMessageField(const std::string& type, void* instance,
                                          const char* message, const char* field,
                                          double* out);
    int   ProtocolRuntimeReadMessageText(const std::string& type, void* instance,
                                         const char* message, const char* field,
                                         char* out, int cap);
    int   ProtocolRuntimeSendMessage(const std::string& type, void* instance,
                                     const char* message,
                                     const RuiProtocolFieldValue* values,
                                     uint32_t count);
    int   ProtocolRuntimeSendCommand(const std::string& type, void* instance,
                                     const char* command,
                                     const RuiProtocolFieldValue* values,
                                     uint32_t count);
    // ---- 供插件使用的 ABI 表 ----
    const RuiHostApi* HostApi() const { return &m_HostApi; }
private:
    bool LoadPluginFile(const std::filesystem::path& file);
    bool UnloadModule(const std::string& name);
    struct MenuEntry
    {
        std::string path;
        std::string owner;
        std::string ownerPath;   // 该窗口所属插件的 .ruiplug 路径（用于 data_dir）
        void (*callback)(void* user) = nullptr;
        void* user = nullptr;
        int    handle = 0;
    };
    struct WindowEntry
    {
        std::string title;
        std::string owner;
        std::string ownerPath;   // 该窗口所属插件的 .ruiplug 路径（用于 data_dir）
        void (*draw)(void* user, int* open) = nullptr;
        void* user = nullptr;
        bool   open = true;
        bool   visible = true;   // 隐藏但不关闭（保持停靠关系）
        int    handle = 0;
        float  wantW = 0.0f;    // 插件请求的尺寸（只应用一次）
        float  wantH = 0.0f;
    };
    struct OverlayEntry
    {
        std::string owner;
        std::string ownerPath;   // 该窗口所属插件的 .ruiplug 路径（用于 data_dir）
        void (*draw)(void* user) = nullptr;
        void* user = nullptr;
        int    handle = 0;
    };
    struct FileHandlerEntry
    {
        std::string owner;
        std::string ownerPath;
        std::vector<std::string> exts;
        void (*open)(void* user, const char* path_utf8) = nullptr;
        void* user = nullptr;
        int   handle = 0;
    };
    struct ExtensionEntry
    {
        std::string id;
        uint32_t    version = 0;
        std::string owner;
        void*       api = nullptr;
    };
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
    struct TickEntry
    {
        std::string owner;
        std::string ownerPath;   // 该窗口所属插件的 .ruiplug 路径（用于 data_dir）
        void (*callback)(void* user, float dt) = nullptr;
        void* user = nullptr;
        float  interval = 0.0f;
        float  accum = 0.0f;
    };
    // 找出当前条目所属插件是否启用
    bool IsOwnerActive(const std::string& owner) const;
    // 插件回调期间恢复 owner/channel 权限上下文
    void BeginPluginCallback(const std::string& owner);
    void EndPluginCallback();
    // 按启用状态把翻译函数挂上/摘掉（语言包停用即恢复英文）
    void ApplyTranslatorState();
    // 状态快照（供 state_snapshot / state_get）
    int  FillSnapshot(RuiStateSnapshot* out) const;
    bool ReadPath(const std::string& path, double& value) const;
    // 初始化阶段：把注册归属到正在初始化的插件
    // （InitHook 已内联，见 ScanPlugins 中 m_CurrentOwner 的设置）
    // ---- RuiHostApi 静态 thunk ----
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
    // 路径 <-> UTF-8（宿主内部与 HostApi thunk 共用）
    static std::filesystem::path Utf8ToPath(const std::string& s);
    static std::string PathToUtf8(const std::filesystem::path& path);
    RuiHostApi m_HostApi{};
    std::string m_Dir;
    std::string m_DataDir;
    std::vector<std::filesystem::path> m_ScanDirs;   // 按优先级排列的插件目录
    std::string m_CurrentOwner;
    std::string m_CurrentOwnerPath;   // 正在初始化的插件文件（用于推导 data 目录）   // 正在初始化的插件名
    std::string m_CurrentOwnerId;
    std::vector<std::string> m_CurrentProvides;
    std::vector<std::string> m_CurrentRequires;
    std::vector<std::string> m_CurrentChannels;
    std::vector<PluginInfo>   m_Entries;
    std::vector<std::unique_ptr<Plugin>> m_Plugins;
    std::vector<MenuEntry>    m_Menu;
    std::vector<WindowEntry>  m_Windows;
    std::map<std::string, ImGuiID> m_DockRequests;
    std::function<int()> m_PanelOpenCounter;   // 窗口名 → 目标 dock（一次性）
    std::set<std::string>     m_PendingFocus;   // 待置前聚焦的窗口
    std::function<void()>     m_OnPluginsChanged;
    std::vector<TickEntry>    m_Ticks;
    std::vector<FileHandlerEntry> m_FileHandlers;
    std::vector<ExtensionEntry> m_Extensions;
    std::vector<ProtocolProviderEntry> m_ProtocolProviders;
    YAML::Node* m_ActiveProtocolDoc = nullptr;
    std::string m_ActiveProtocolType;
    std::string m_ActiveProtocolPath;
    std::map<void*, void*>      m_Textures;   // 插件纹理：ImTextureID → Walnut::Image*
    std::vector<OverlayEntry> m_Overlays;
    std::set<std::string>     m_Disabled;   // 跨重扫描保留：只影响渲染与回调
    const char* (*m_TranslatorFn)(const char*) = nullptr;
    std::string               m_TranslatorOwner;  // 注册翻译函数的插件名
    int                       m_NextHandle = 1;
    mutable std::string m_DataDirCache;
    LogicGraphEditor* m_NGM = nullptr;
    LiveStreamManager* m_LSM = nullptr;
    RobotStateView* m_RobotState = nullptr;
    std::string            m_WorkspaceDir;
};
