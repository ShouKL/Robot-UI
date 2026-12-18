// ==========================================================================
// plugin_api.h — 插件宿主 API 导出表
// ==========================================================================
/* plugin_api.h — Robot-UI 原生插件 ABI（纯 C，零依赖）
 * SPDX-License-Identifier: MIT
 *
 * 插件是动态库（.dll 改名 .ruiplug），与宿主同进程加载。
 * 宿主解析 5 个必需符号 + 3 个可选符号，随后按顺序注入：
 *   setImGuiContext → setHostApi → initializePlugin
 * 卸载：shutdownPlugin → FreeLibrary
 */
#ifndef RUI_PLUGIN_API_H
#define RUI_PLUGIN_API_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
    /* ---- 版本与文件约定 ------------------------------------------------------ */
    /* HostApi 结构布局版本。仅当字段顺序/含义变化时才 +1。 */
#define RUI_PLUGIN_API_VERSION 26u
/* 允许加载的最低 ABI：14 之后只做尾部追加，旧插件可安全忽略新字段。 */
#define RUI_PLUGIN_MIN_API_VERSION 14u
/* 插件文件扩展名（由 .dll 改名而来）。 */
#define RUI_PLUGIN_FILE_EXTENSION ".ruiplug"
/* 单个插件的状态快照容量上限。超出部分静默丢弃。 */
#define RUI_PLUGIN_MAX_VALUES 192
/* ---- 入口符号名（宿主按这些字符串 GetProcAddress） ---------------------- */
#define RUI_PLUGIN_SYM_INITIALIZE   "initializePlugin"
#define RUI_PLUGIN_SYM_SHUTDOWN     "shutdownPlugin"
#define RUI_PLUGIN_SYM_NAME         "getPluginName"
#define RUI_PLUGIN_SYM_AUTHOR       "getPluginAuthor"
#define RUI_PLUGIN_SYM_DESCRIPTION  "getPluginDescription"
#define RUI_PLUGIN_SYM_VERSION      "getCompatibleVersion"
#define RUI_PLUGIN_SYM_IMGUI_CTX    "setImGuiContext"
#define RUI_PLUGIN_SYM_HOST_API     "setHostApi"
/* 可选：插件身份与扩展依赖（v14）
 * getPluginId       稳定 ID，例如 "com.vendor.camera"
 * getPluginProvides CSV，例如 "com.vendor.camera.renderer@1"
 * getPluginRequires CSV，例如 "com.vendor.core.api@1"
 * 没有 getPluginId 时，宿主用插件名生成 ID。 */
#define RUI_PLUGIN_SYM_ID           "getPluginId"
#define RUI_PLUGIN_SYM_PROVIDES     "getPluginProvides"
#define RUI_PLUGIN_SYM_REQUIRES     "getPluginRequires"
#define RUI_PLUGIN_SYM_CHANNELS     "getPluginChannels"
/* ---- 日志级别（对应 WL_TRACE/WL_INFO/WL_WARN/WL_ERROR） ------------------ */
    enum RuiLogLevel
    {
        RUI_LOG_TRACE = 0,
        RUI_LOG_INFO = 1,
        RUI_LOG_WARN = 2,
        RUI_LOG_ERROR = 3
    };
    /* ---- 状态快照 -----------------------------------------------------------
     * 插件用一次调用取回「当前可观测变量」的扁平列表，避免在 ABI 里引入 JSON、
     * 容器或跨模块堆分配。path 是稳定索引，可用于 state_get() 持续轮询。
     * ----------------------------------------------------------------------- */
    typedef struct RuiValueEntry
    {
        /* 稳定路径，例如：
         *   "sensor/depth"                             传感器
         *   "gamepad/LX"                               手柄按键/轴
         *   "var/PID_out"                              节点图全局变量
         *   "out/brushlessmotor.Left.target_speed"     节点图输出
         */
        char     path[128];
        /* 展示名，例如 "Depth" / "LX" / "Left · Speed" */
        char     label[64];
        double   value;
        int32_t  kind;   /* 0=未知 1=传感器 2=手柄 3=变量 4=输出 5=执行器 */
        int32_t  _pad;
    } RuiValueEntry;
    typedef struct RuiStateSnapshot
    {
        uint32_t       struct_size;   /* = sizeof(RuiStateSnapshot)，调用方填写 */
        int32_t        is_linked;     /* 是否有任意连接在线 */
        int32_t        value_count;   /* values[] 中有效条目数 */
        int32_t        _pad;
        RuiValueEntry  values[RUI_PLUGIN_MAX_VALUES];
    } RuiStateSnapshot;
    /* ---- 数据通道（v15）-----------------------------------------------
     * 宿主把系统状态发布到 channel；插件只读。
     * data 指向宿主线程本地拷贝，在下一次 channel_read 前有效。
     * ----------------------------------------------------------------- */
    typedef enum RuiValueType
    {
        RUI_VALUE_F64 = 0,
        RUI_VALUE_I64 = 1,
        RUI_VALUE_BOOL = 2,
        RUI_VALUE_STRING = 3,
        RUI_VALUE_BYTES = 4,
        RUI_VALUE_EVENT = 5
    } RuiValueType;
    /* 通道语义（专业监控约定）：瞬时值 / 累计值 / 事件。Counter 由消费方求导成速率。 */
    typedef enum RuiChannelKind
    {
        RUI_CHANNEL_GAUGE = 0,
        RUI_CHANNEL_COUNTER = 1,
        RUI_CHANNEL_EVENT = 2
    } RuiChannelKind;
    /* 目录事件：快照 / 新增 / 删除 / 元数据变化 */
    typedef enum RuiCatalogAction
    {
        RUI_CATALOG_SNAPSHOT = 0,
        RUI_CATALOG_ADDED = 1,
        RUI_CATALOG_REMOVED = 2,
        RUI_CATALOG_UPDATED = 3
    } RuiCatalogAction;
    typedef struct RuiChannelMeta
    {
        char          id[128];
        char          unit[32];
        char          description[96];
        int32_t       type;       /* RuiValueType */
        int32_t       kind;       /* RuiChannelKind */
        float         nominal_hz; /* 0 = 未知 */
        int32_t       analog;     /* 模拟轴/扳机 */
        int32_t       read_only;
        int32_t       has_range;
        double        range_min;
        double        range_max;
        double        step;
        int32_t       decimals;
        char          enum_labels[512]; /* "0=Manual;1=Auto" */
        char          true_label[32];
        char          false_label[32];
        char          attributes[512]; /* "size=38;command=01;enabled=1" */
    } RuiChannelMeta;
    typedef struct RuiCatalogEvent
    {
        int32_t       action;     /* RuiCatalogAction */
        uint64_t      revision;
        RuiChannelMeta meta;      /* REMOVED 时只有 id 有效 */
    } RuiCatalogEvent;
    typedef struct RuiSample
    {
        const char*   channel;    /* 宿主线程本地字符串 */
        int32_t       type;
        uint32_t      size;
        uint64_t      sequence;
        int64_t       timestamp_ns;
        const void*   data;
    } RuiSample;
    /* ---- 协议插件（v22 / v23–v24 旧字段接口 / 通用消息 v25 / 命令 v26）-------
     * 协议类型插件不注册自己的顶层窗口；它注册一个 type，并把类型专属配置页
     * 画到宿主的 Protocol 编辑器中。
     *   type        稳定协议类型，如 "mavlink"
     *   display_name 下拉框显示名
     *   draw_editor 由宿主在 Protocol 窗口内调用
     *   path        当前 .protocol 文件路径
     *   revision    文档打开/类型切换/外部重载时递增，用于让插件重新加载配置
     * ---------------------------------------------------------------------- */
    /* v23/v24 旧接口：保留 ABI 兼容。v25 起宿主不再用插件提供的字段/动作
     * schema 定义数据流和 Logic；宿主自己的 .protocol read/writable 只引用插件字典。 */
    typedef struct RuiProtocolFieldDesc
    {
        const char* id;      /* 稳定字段 id，例如 "attitude.roll_deg" */
        const char* name;    /* 显示名 */
        const char* unit;    /* 单位，可为 NULL */
        uint32_t    flags;   /* 保留，当前 0 */
    } RuiProtocolFieldDesc;
    typedef struct RuiProtocolActionDesc
    {
        const char* id;          /* 稳定可写字段 id，例如 "command.arm" */
        const char* name;        /* 显示名 */
        const char* description; /* 参数语义，可为 NULL */
        uint32_t    flags;       /* 保留，当前 0 */
    } RuiProtocolActionDesc;
    typedef struct RuiProtocolSchema
    {
        uint32_t                      struct_size;
        const RuiProtocolFieldDesc*   fields;
        uint32_t                      field_count;
        const RuiProtocolActionDesc*  actions;
        uint32_t                      action_count;
    } RuiProtocolSchema;

    /* ---- v25：通用协议描述与消息级读写 ----
     * 插件不再提供业务字段/动作 schema；宿主自己保存字段与可写字段定义。
     * 插件只提供方言消息字典和按消息/字段的通用读写。 */
    typedef struct RuiProtocolMessageFieldDesc
    {
        const char* name;
        const char* type;          /* char/u8/i8/u16/i16/u32/i32/u64/i64/f32/f64 */
        uint32_t    array_length;  /* 0 表示标量 */
        const char* unit;          /* 可为 NULL */
        const char* description;   /* 可为 NULL */
    } RuiProtocolMessageFieldDesc;

    typedef struct RuiProtocolMessageDesc
    {
        const char* name;
        uint32_t    id;
        const RuiProtocolMessageFieldDesc* fields;
        uint32_t    field_count;
    } RuiProtocolMessageDesc;

    enum
    {
        RUI_PROTOCOL_VALUE_NUMBER = 0,
        RUI_PROTOCOL_VALUE_TEXT   = 1,
        RUI_PROTOCOL_VALUE_BYTES  = 2
    };

    typedef struct RuiProtocolFieldValue
    {
        const char* field;   /* 协议字段名 */
        uint32_t    kind;    /* RUI_PROTOCOL_VALUE_* */
        double      number;  /* NUMBER */
        const void* data;    /* TEXT / BYTES */
        uint32_t    size;
    } RuiProtocolFieldValue;

    /* ---- v26：MAV_CMD 等协议命令字典及命令发送 ----
     * 命令参数名使用线上参数名（COMMAND_LONG 的 param1..param7）；label/unit/
     * description 来自方言 XML，可为空。字典数据随插件静态生命周期有效。 */
    typedef struct RuiProtocolCommandParamDesc
    {
        const char* name;          /* param1..param7 */
        const char* type;          /* f32 等 */
        const char* label;         /* 参数标签，可为 NULL */
        const char* unit;          /* 可为 NULL */
        const char* description;   /* 可为 NULL */
    } RuiProtocolCommandParamDesc;

    typedef struct RuiProtocolCommandDesc
    {
        const char* name;          /* MAV_CMD_* */
        uint32_t    id;            /* MAVLink command value */
        const char* description;
        const RuiProtocolCommandParamDesc* params;
        uint32_t    param_count;
    } RuiProtocolCommandDesc;

    typedef struct RuiProtocolProvider
    {
        uint32_t    struct_size;
        const char* type;
        const char* display_name;
        void (*draw_editor)(void* user, const char* path, uint64_t revision);
        void*       user;
        /* ---- v23 运行时/描述接口；旧插件没有这些字段 ---- */
        const RuiProtocolSchema* (*schema)(void* user);
        void* (*runtime_create)(void* user, const char* path);
        void  (*runtime_destroy)(void* user, void* instance);
        int   (*runtime_start)(void* user, void* instance);
        void  (*runtime_stop)(void* user, void* instance);
        int   (*runtime_read_field)(void* user, void* instance,
                                    const char* field_id, double* out);
        int   (*runtime_invoke_action)(void* user, void* instance,
                                       const char* action_id, double value);
        /* v24：字段值类型与字符串读取。字段描述本身保持 ABI 不变；
         * 没有这个回调的旧 provider 按 F64 处理，字符串字段为空。 */
        uint32_t (*runtime_field_type)(void* user, const char* field_id);
        int   (*runtime_read_text)(void* user, void* instance,
                                   const char* field_id, char* out, int cap);
        /* v25：通用方言字典与消息字段读写。 */
        uint32_t (*message_count)(void* user);
        const RuiProtocolMessageDesc* (*message_at)(void* user, uint32_t index);
        int   (*runtime_read_message_field)(void* user, void* instance,
                                            const char* message, const char* field,
                                            double* out);
        int   (*runtime_read_message_text)(void* user, void* instance,
                                           const char* message, const char* field,
                                           char* out, int cap);
        int   (*runtime_send_message)(void* user, void* instance,
                                      const char* message,
                                      const RuiProtocolFieldValue* values,
                                      uint32_t count);
        /* v26：命令字典 + 发送。宿主 Profile 按 command/field 选择参数后，
         * 构造命令参数列表交给插件编码为 COMMAND_LONG/COMMAND_INT。 */
        uint32_t (*command_count)(void* user);
        const RuiProtocolCommandDesc* (*command_at)(void* user, uint32_t index);
        int   (*runtime_send_command)(void* user, void* instance,
                                      const char* command,
                                      const RuiProtocolFieldValue* values,
                                      uint32_t count);
    } RuiProtocolProvider;
    /* ---- 宿主能力表 ---------------------------------------------------------
     * 由宿主填充并交给插件；指针生命周期 == 宿主进程生命周期。
     * 返回 const char* 的函数，指针在宿主下一次调用同类函数前有效。
     * ----------------------------------------------------------------------- */
    typedef struct RuiHostApi
    {
        uint32_t     abi_version;   /* 宿主填 RUI_PLUGIN_API_VERSION */
        uint32_t     struct_size;   /* 宿主填 sizeof(RuiHostApi) */
        const char* host_version;  /* 宿主版本，如 "1.0.0" */
        /* ---- 日志 ---- */
        void (*log)(int level, const char* message);
        /* ---- ImGui 上下文（void* 以免 ABI 依赖 imgui 头文件） ---- */
        void* (*imgui_context)(void);
        /* ---- 菜单：返回值 >= 0 为句柄，< 0 失败 ---- */
        int  (*menu_add)(const char* path, void (*callback)(void* user), void* user);
        void (*menu_remove)(int handle);
        /* ---- 窗口：宿主负责 Begin/End，插件只画内容 ---- */
        int  (*window_add)(const char* title,
            void (*draw)(void* user, int* open),
            void* user);
        void (*window_remove)(int handle);
        void (*window_set_open)(const char* title, int open);
        int  (*window_is_open)(const char* title);
        /* ---- 周期回调（窗口关闭时依然触发，供后台采样） ---- */
        int  (*tick_add)(void (*callback)(void* user, float dt),
            void* user,
            float interval_sec);
        /* ---- 状态读取 ---- */
        /* 填充快照；返回有效条目数（<= RUI_PLUGIN_MAX_VALUES）。 */
        int     (*state_snapshot)(RuiStateSnapshot* out);
        /* 按 path 读取单个标量；ok 可为 NULL。失败返回 0.0。 */
        double  (*state_get)(const char* path, int* ok);
        /* ---- 指令下发 ---- */
        void (*frame_toggle)(int flat_index);
        void (*frame_send_once)(int flat_index);
        /* ---- 路径 ---- */
        const char* (*data_dir)(void);       /* 插件自己的数据目录（全局） */
        const char* (*workspace_dir)(void);  /* 当前工作区文件夹；未打开时为空串 */
        /* ---- ImPlot 上下文 ----
         * 宿主创建的 ImPlotContext 指针。插件必须用同一份 ImPlot 源码编译，
         * 并在调用 ImPlot 前执行 ImPlot::SetCurrentContext((ImPlotContext*)该指针)。 */
        void* implot_context;
        /* ---- 本地化（语言包） ----
         * 插件注册翻译函数；宿主对 UI 文案调用它，返回 NULL/空串则用原文。
         * 传 NULL 可注销（恢复英文）。 */
        void (*set_translator)(const char* (*translate)(const char* source));
        /* ---- 覆盖层（v6）----
         * 每帧在宿主 UI 之后调用，插件可以往 foreground draw list 上画东西
         * （选区虚线框、录制角标等）。没有窗口、没有标题栏、不影响布局。
         * 注意：回调运行在 ImGui 帧内，只允许绘制与读取输入，不要做耗时操作。 */
        int (*overlay_add)(void (*draw)(void* user), void* user);
        void (*overlay_remove)(int handle);
        /* ---- 窗口尺寸（v7）：插件窗口首次打开时的建议尺寸 ----
         * 宿主会在下一次 Begin 前应用一次；用户手动调整后不再覆盖。 */
        void (*window_set_size)(const char* title, float width, float height);
        /* ---- 拾取辅助（v8）----
         * 取指定点（ImGui 逻辑坐标）下最上层的可见窗口名，成功返回 1。
         * 停靠的标签页共享矩形，只有宿主知道哪个是当前页。 */
        int  (*panel_at)(int x, int y, char* out_title, int out_capacity);
        /* ---- 停靠归属查询（v9）----
         * 窗口是否停靠在以 root_dock_id 为根的那块 DockSpace 里。
         * 返回 1=是 0=否 -1=窗口不存在。 */
        int  (*window_in_dock)(const char* title, unsigned int root_dock_id);
        /* ---- 显示/隐藏窗口（v10）----
         * 隐藏不销毁窗口：保持停靠关系与内部状态，只是不绘制。 */
        void (*window_set_visible)(const char* title, int visible);
        /* ---- 已打开的插件窗口列表（v11）----
         * 写入最多 cap 个标题指针，返回实际写出的数量。 */
        int  (*window_list_open)(const char** out_titles, int cap);
        /* ---- 宿主内置面板的打开数量（v12）---- */
        int  (*panel_open_count)(void);
        /* ---- 捕获（v5）：只给几何，不给像素 ----
         * panel_rect：某个面板在「窗口客户区物理像素」中的矩形；成功返回 1，out = {x,y,w,h}
         * panel_list：列出可见面板标题（UTF-8），返回写入数量
         * native_window：宿主主窗口句柄（Windows 为 HWND），供插件自行抓帧 */
        int   (*panel_rect)(const char* title, int out_rect[4]);
        int   (*panel_list)(const char** out_titles, int max_titles);
        void* (*native_window)(void);
        /* ---- 字体（v4）：请求宿主在下一帧重建字体图集 ----
         * path 为 UTF-8 字体文件路径（.ttf/.ttc），pixels 为目标字号。
         * 返回 0 表示已排队；宿主在帧开始前统一处理，插件不必关心 Vulkan。 */
        int (*font_reload)(const char* path, float pixels);
        /* ---- 文件打开路由（v13）----
         * 插件声明自己能处理的后缀（逗号分隔，如 "mp4,mov,mkv"），宿主在资源管理器
         * 打开这类文件时调用 open(user, path_utf8)，由插件自己弹窗展示。
         * 返回 >= 0 为句柄；< 0 失败。 */
        int  (*file_handler_add)(const char* extensions_csv,
            void (*open)(void* user, const char* path_utf8),
            void* user);
        void (*file_handler_remove)(int handle);
        /* ---- 纹理（v13）----
         * 插件把像素交给宿主上传到 GPU，返回值可直接当 ImTextureID 用。
         * 像素格式固定 RGBA8，行宽 = width*4。返回 0 失败。
         * 必须在 ImGui 帧内（draw 回调 / tick 回调）调用。 */
        void* (*texture_create)(int width, int height, const void* rgba);
        void  (*texture_update)(void* texture, int width, int height, const void* rgba);
        void  (*texture_destroy)(void* texture);
        /* ---- 扩展点（v14）----
         * 插件 A 通过 extension_export 发布一个 C ABI 句柄；
         * 插件 B 只有在 getPluginRequires 里声明了同一个 ID 时才能 import。
         * id 必须是全限定名：com.vendor.plugin.extension。
         * 返回 0 成功，-1 失败（重复 ID / 未初始化 / 无权限）。
         * 卸载提供者前，宿主会先清空所有扩展条目。 */
        int   (*extension_export)(const char* id, uint32_t version, void* api);
        void* (*extension_import)(const char* id, uint32_t min_version,
                                  uint32_t* out_version);
        /* ---- 数据面（v18）----
         * 目录：注册一次监听，宿主在通道新增/删除/元数据变化时推送事件；
         *       插件加载后先收到 SNAPSHOT（每通道一条）。
         * 值：按单 id 订阅，宿主在值变化且超过 min_interval_ms 时回调；
         *     订阅成功立即补一次当前值；事件通道逐条回调。
         * 所有回调在宿主 UI tick 执行，不会在生产者线程执行。 */
        int  (*catalog_subscribe)(void (*callback)(const RuiCatalogEvent*, void*), void* user);
        void (*catalog_unsubscribe)(int token);
        int  (*channel_subscribe)(const char* id, uint32_t min_interval_ms,
                                  void (*callback)(const RuiSample*, void*), void* user);
        void (*channel_unsubscribe)(int token);
        /* 发布插件自己的通道：id 必须是 plugin/<plugin_id>/* */
        int (*channel_publish)(const RuiSample* sample);
    /* 写入可写通道（字段 source=writable）：id 如 ROV.Motion.TargetDepth */
    int (*channel_write)(const RuiSample* sample);
    /* ---- 协议插件（v22）--------------------------------------------------- */
    int (*protocol_provider_add)(const RuiProtocolProvider* provider);
    int (*protocol_setting_get_string)(const char* key, char* out, int cap);
    int (*protocol_setting_get_int)(const char* key, int* out);
    int (*protocol_setting_get_bool)(const char* key, int* out);
    int (*protocol_setting_set_string)(const char* key, const char* value);
    int (*protocol_setting_set_int)(const char* key, int value);
    int (*protocol_setting_set_bool)(const char* key, int value);
    } RuiHostApi;
    /* ---- 插件侧导出约定 -----------------------------------------------------
     *   const char* getPluginName(void);
     *   const char* getPluginAuthor(void);
     *   const char* getPluginDescription(void);
     *   const char* getCompatibleVersion(void);
     *   void        setImGuiContext(void* ctx);      [可选]
     *   void        setHostApi(const RuiHostApi*);   [可选]
     *   void        initializePlugin(void);          [必需]
     *   void        shutdownPlugin(void);            [可选]
     * ----------------------------------------------------------------------- */
#ifdef __cplusplus
} /* extern "C" */
#endif
#endif /* RUI_PLUGIN_API_H */
