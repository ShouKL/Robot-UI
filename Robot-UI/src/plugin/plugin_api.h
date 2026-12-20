// ============================================================================
// File   : Robot-UI/src/plugin/plugin_api.h
// Module : Plugin / API
// Brief  : 定义插件 C ABI 版本宏、数据结构与宿主函数表 RuiHostApi
// Details:
//   - 声明 API 版本宏、.ruiplug 扩展名及 RUI_PLUGIN_SYM_* 导出符号名常量
//   - 定义状态快照、通道元数据、采样数据与协议 Schema/Provider 等 C 结构体与枚举
//   - 定义 RuiHostApi 回调表，涵盖日志、窗口/菜单、状态、纹理、扩展、通道与协议接口
// ============================================================================
#ifndef RUI_PLUGIN_API_H
#define RUI_PLUGIN_API_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------------------------------------------
// ABI 版本与导出符号常量
// ----------------------------------------------------------------------------
#define RUI_PLUGIN_API_VERSION 26u
#define RUI_PLUGIN_MIN_API_VERSION 14u
#define RUI_PLUGIN_FILE_EXTENSION ".ruiplug"
#define RUI_PLUGIN_MAX_VALUES 192
#define RUI_PLUGIN_SYM_INITIALIZE   "initializePlugin"
#define RUI_PLUGIN_SYM_SHUTDOWN     "shutdownPlugin"
#define RUI_PLUGIN_SYM_NAME         "getPluginName"
#define RUI_PLUGIN_SYM_AUTHOR       "getPluginAuthor"
#define RUI_PLUGIN_SYM_DESCRIPTION  "getPluginDescription"
#define RUI_PLUGIN_SYM_VERSION      "getCompatibleVersion"
#define RUI_PLUGIN_SYM_IMGUI_CTX    "setImGuiContext"
#define RUI_PLUGIN_SYM_HOST_API     "setHostApi"
#define RUI_PLUGIN_SYM_ID           "getPluginId"
#define RUI_PLUGIN_SYM_PROVIDES     "getPluginProvides"
#define RUI_PLUGIN_SYM_REQUIRES     "getPluginRequires"
#define RUI_PLUGIN_SYM_CHANNELS     "getPluginChannels"

    // ----------------------------------------------------------------------------
    // 基础日志与状态快照类型
    // ----------------------------------------------------------------------------
    // 定义插件向宿主输出日志时使用的日志级别枚举
    enum RuiLogLevel
    {
        RUI_LOG_TRACE = 0,
        RUI_LOG_INFO = 1,
        RUI_LOG_WARN = 2,
        RUI_LOG_ERROR = 3
    };
    // 表示状态快照中的单个通道路径、标签与数值条目
    typedef struct RuiValueEntry
    {
        char     path[128];
        char     label[64];
        double   value;
        int32_t  kind;
        int32_t  _pad;
    } RuiValueEntry;
    // 封装宿主连接状态及最多 RUI_PLUGIN_MAX_VALUES 项数值的快照结构体
    typedef struct RuiStateSnapshot
    {
        uint32_t       struct_size;
        int32_t        is_linked;
        int32_t        value_count;
        int32_t        _pad;
        RuiValueEntry  values[RUI_PLUGIN_MAX_VALUES];
    } RuiStateSnapshot;

    // ----------------------------------------------------------------------------
    // 数据通道与目录事件类型
    // ----------------------------------------------------------------------------
    // 标识数据通道或采样样本支持的基础数据类型
    typedef enum RuiValueType
    {
        RUI_VALUE_F64 = 0,
        RUI_VALUE_I64 = 1,
        RUI_VALUE_BOOL = 2,
        RUI_VALUE_STRING = 3,
        RUI_VALUE_BYTES = 4,
        RUI_VALUE_EVENT = 5
    } RuiValueType;
    // 区分数据通道的语义类别，包含仪表量、计数器与事件
    typedef enum RuiChannelKind
    {
        RUI_CHANNEL_GAUGE = 0,
        RUI_CHANNEL_COUNTER = 1,
        RUI_CHANNEL_EVENT = 2
    } RuiChannelKind;
    // 表示通道目录变更事件的操作类型，涵盖全量快照与增删改
    typedef enum RuiCatalogAction
    {
        RUI_CATALOG_SNAPSHOT = 0,
        RUI_CATALOG_ADDED = 1,
        RUI_CATALOG_REMOVED = 2,
        RUI_CATALOG_UPDATED = 3
    } RuiCatalogAction;
    // 描述数据通道的完整元数据，含标识、单位、类型、频率、量程与枚举布尔标签
    typedef struct RuiChannelMeta
    {
        char          id[128];
        char          unit[32];
        char          description[96];
        int32_t       type;
        int32_t       kind;
        float         nominal_hz;
        int32_t       analog;
        int32_t       read_only;
        int32_t       has_range;
        double        range_min;
        double        range_max;
        double        step;
        int32_t       decimals;
        char          enum_labels[512];
        char          true_label[32];
        char          false_label[32];
        char          attributes[512];
    } RuiChannelMeta;
    // 承载单次通道目录变更通知的操作类型、修订号及通道元数据
    typedef struct RuiCatalogEvent
    {
        int32_t       action;
        uint64_t      revision;
        RuiChannelMeta meta;
    } RuiCatalogEvent;
    // 表示单个通道采样数据，包含通道名、类型、字节长度、序号、纳秒时间戳与数据指针
    typedef struct RuiSample
    {
        const char*   channel;
        int32_t       type;
        uint32_t      size;
        uint64_t      sequence;
        int64_t       timestamp_ns;
        const void*   data;
    } RuiSample;

    // ----------------------------------------------------------------------------
    // 协议扩展与运行时接口类型
    // ----------------------------------------------------------------------------
    // 描述协议静态字段的标识、显示名、单位与标志位
    typedef struct RuiProtocolFieldDesc
    {
        const char* id;
        const char* name;
        const char* unit;
        uint32_t    flags;
    } RuiProtocolFieldDesc;
    // 描述协议支持调用动作的标识、显示名、说明与标志位
    typedef struct RuiProtocolActionDesc
    {
        const char* id;
        const char* name;
        const char* description;
        uint32_t    flags;
    } RuiProtocolActionDesc;
    // 聚合协议静态模式下的字段描述列表、动作描述列表与 struct_size
    typedef struct RuiProtocolSchema
    {
        uint32_t                      struct_size;
        const RuiProtocolFieldDesc*   fields;
        uint32_t                      field_count;
        const RuiProtocolActionDesc*  actions;
        uint32_t                      action_count;
    } RuiProtocolSchema;

    // 描述协议消息内部字段的名称、类型、数组长度、单位与说明
    typedef struct RuiProtocolMessageFieldDesc
    {
        const char* name;
        const char* type;
        uint32_t    array_length;
        const char* unit;
        const char* description;
    } RuiProtocolMessageFieldDesc;

    // 描述协议消息的名称、数字 ID 及其包含的字段描述数组
    typedef struct RuiProtocolMessageDesc
    {
        const char* name;
        uint32_t    id;
        const RuiProtocolMessageFieldDesc* fields;
        uint32_t    field_count;
    } RuiProtocolMessageDesc;

    // 定义协议字段值与命令参数通用的载荷类型枚举
    enum
    {
        RUI_PROTOCOL_VALUE_NUMBER = 0,
        RUI_PROTOCOL_VALUE_TEXT   = 1,
        RUI_PROTOCOL_VALUE_BYTES  = 2
    };

    // 传递协议消息或命令的单个字段值，支持数值、文本或字节流载荷
    typedef struct RuiProtocolFieldValue
    {
        const char* field;
        uint32_t    kind;
        double      number;
        const void* data;
        uint32_t    size;
    } RuiProtocolFieldValue;

    // 描述协议命令单个参数的名称、类型、界面标签、单位与说明
    typedef struct RuiProtocolCommandParamDesc
    {
        const char* name;
        const char* type;
        const char* label;
        const char* unit;
        const char* description;
    } RuiProtocolCommandParamDesc;

    // 描述协议命令的名称、数字 ID、说明及参数描述数组
    typedef struct RuiProtocolCommandDesc
    {
        const char* name;
        uint32_t    id;
        const char* description;
        const RuiProtocolCommandParamDesc* params;
        uint32_t    param_count;
    } RuiProtocolCommandDesc;

    // 定义协议插件需提供的回调表，覆盖编辑器绘制、模式查询、运行时生命周期及消息命令收发
    typedef struct RuiProtocolProvider
    {
        uint32_t    struct_size;
        const char* type;
        const char* display_name;
        void (*draw_editor)(void* user, const char* path, uint64_t revision);
        void*       user;
        const RuiProtocolSchema* (*schema)(void* user);
        void* (*runtime_create)(void* user, const char* path);
        void  (*runtime_destroy)(void* user, void* instance);
        int   (*runtime_start)(void* user, void* instance);
        void  (*runtime_stop)(void* user, void* instance);
        int   (*runtime_read_field)(void* user, void* instance,
                                    const char* field_id, double* out);
        int   (*runtime_invoke_action)(void* user, void* instance,
                                       const char* action_id, double value);
        uint32_t (*runtime_field_type)(void* user, const char* field_id);
        int   (*runtime_read_text)(void* user, void* instance,
                                   const char* field_id, char* out, int cap);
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
        uint32_t (*command_count)(void* user);
        const RuiProtocolCommandDesc* (*command_at)(void* user, uint32_t index);
        int   (*runtime_send_command)(void* user, void* instance,
                                      const char* command,
                                      const RuiProtocolFieldValue* values,
                                      uint32_t count);
    } RuiProtocolProvider;

    // ----------------------------------------------------------------------------
    // 宿主 C ABI 服务接口表
    // ----------------------------------------------------------------------------
    // 定义宿主向插件提供的 C ABI 函数指针表，含版本校验、UI 窗口、状态、纹理与通道协议接口
    typedef struct RuiHostApi
    {
        uint32_t     abi_version;
        uint32_t     struct_size;
        const char* host_version;
        void (*log)(int level, const char* message);
        void* (*imgui_context)(void);

        // ----------------------------------------------------------------------------
        // 菜单、窗口与定时器接口
        // ----------------------------------------------------------------------------
        int  (*menu_add)(const char* path, void (*callback)(void* user), void* user);
        void (*menu_remove)(int handle);
        int  (*window_add)(const char* title,
            void (*draw)(void* user, int* open),
            void* user);
        void (*window_remove)(int handle);
        void (*window_set_open)(const char* title, int open);
        int  (*window_is_open)(const char* title);
        int  (*tick_add)(void (*callback)(void* user, float dt),
            void* user,
            float interval_sec);

        // ----------------------------------------------------------------------------
        // 状态快照、数据帧与路径接口
        // ----------------------------------------------------------------------------
        int     (*state_snapshot)(RuiStateSnapshot* out);
        double  (*state_get)(const char* path, int* ok);
        void (*frame_toggle)(int flat_index);
        void (*frame_send_once)(int flat_index);
        const char* (*data_dir)(void);
        const char* (*workspace_dir)(void);

        // ----------------------------------------------------------------------------
        // 面板布局、字体与文件处理器接口
        // ----------------------------------------------------------------------------
        void* implot_context;
        void (*set_translator)(const char* (*translate)(const char* source));
        int (*overlay_add)(void (*draw)(void* user), void* user);
        void (*overlay_remove)(int handle);
        void (*window_set_size)(const char* title, float width, float height);
        int  (*panel_at)(int x, int y, char* out_title, int out_capacity);
        int  (*window_in_dock)(const char* title, unsigned int root_dock_id);
        void (*window_set_visible)(const char* title, int visible);
        int  (*window_list_open)(const char** out_titles, int cap);
        int  (*panel_open_count)(void);
        int   (*panel_rect)(const char* title, int out_rect[4]);
        int   (*panel_list)(const char** out_titles, int max_titles);
        void* (*native_window)(void);
        int (*font_reload)(const char* path, float pixels);
        int  (*file_handler_add)(const char* extensions_csv,
            void (*open)(void* user, const char* path_utf8),
            void* user);
        void (*file_handler_remove)(int handle);

        // ----------------------------------------------------------------------------
        // 纹理与跨插件扩展接口
        // ----------------------------------------------------------------------------
        void* (*texture_create)(int width, int height, const void* rgba);
        void  (*texture_update)(void* texture, int width, int height, const void* rgba);
        void  (*texture_destroy)(void* texture);
        int   (*extension_export)(const char* id, uint32_t version, void* api);
        void* (*extension_import)(const char* id, uint32_t min_version,
                                  uint32_t* out_version);

        // ----------------------------------------------------------------------------
        // 通道目录与样本订阅发布接口
        // ----------------------------------------------------------------------------
        int  (*catalog_subscribe)(void (*callback)(const RuiCatalogEvent*, void*), void* user);
        void (*catalog_unsubscribe)(int token);
        int  (*channel_subscribe)(const char* id, uint32_t min_interval_ms,
                                  void (*callback)(const RuiSample*, void*), void* user);
        void (*channel_unsubscribe)(int token);
        int (*channel_publish)(const RuiSample* sample);
    int (*channel_write)(const RuiSample* sample);

    // ----------------------------------------------------------------------------
    // 协议提供者与配置读写接口
    // ----------------------------------------------------------------------------
    int (*protocol_provider_add)(const RuiProtocolProvider* provider);
    int (*protocol_setting_get_string)(const char* key, char* out, int cap);
    int (*protocol_setting_get_int)(const char* key, int* out);
    int (*protocol_setting_get_bool)(const char* key, int* out);
    int (*protocol_setting_set_string)(const char* key, const char* value);
    int (*protocol_setting_set_int)(const char* key, int value);
    int (*protocol_setting_set_bool)(const char* key, int value);
    } RuiHostApi;
#ifdef __cplusplus
}
#endif
#endif
