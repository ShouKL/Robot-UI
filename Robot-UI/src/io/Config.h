#pragma once
// ==========================================================================
// Config.h — 配置文件序列化（工程清单 / kernel）
// ==========================================================================
#include "..\core\Core.h"
struct UIState
{
    bool about_open = false;
    bool option_open = false;
    bool simulation_open = false;
    bool live_streamer_open = false;
    bool robot_status_open = false;
    bool thrust_curve_editor_open = false;
    bool notification_open = false;
    bool terminal_open = false;
    bool autosave = true;    // 编辑后自动保存
    bool monitor_wall_open = false;
    float node_left_side_width = 180.0f;
    float node_right_side_width = 200.0f;
    // ---- 软件 UI 快捷键键值（.kernel 持久化） ----
    std::string software_shortcuts_yaml;
    // ---- FileManager 状态（.kernel 中持久化） ----
    std::string robot_path;
    bool robot_dirty = false;
    bool kernel_dirty = false;
    std::vector<std::string> recent_files;
    // ---- 上次打开的文件窗口（.kernel 持久化，重启后恢复；相对 exe 目录） ----
    std::vector<std::string> open_files;
    std::string active_file;
    // ---- 侧栏「窗口袋」内容（.kernel 持久化） ----
    std::vector<std::string> sidebar_bag;
    // ---- 收纳盒内部布局（.kernel 持久化）：每行一个节点/叶子 ----
    std::vector<std::string> toolbox_layout;
    // ---- 截图设置（.kernel 持久化） ----
    // ---- 连接设置（.kernel 持久化） ----
    // ---- 插件启停状态（.kernel 持久化） ----
    // 以「停用列表」为准：空列表表示全部启用，避免"启用列表为空"产生歧义。
    std::vector<std::string> enabled_plugins;    // 旧字段，保留读取兼容
    std::vector<std::string> disabled_plugins;
    // ---- 通信节点配置（.kernel 持久化，记住发送帧 enable 状态等） ----
};
class ConfigSerializer
{
public:
    // ---- 工程（工作区）— 入口 .rbt + 分节 YAML + graphs/ + configs/ ----
    static bool IsProject(const std::string& path);
    // 目录 -> 其中的入口 .rbt；文件 -> 原样返回
    static std::string ResolveProjectEntry(const std::string& path);
    // ---- Kernel 文件（.kernel） — 仅样式 + UI 状态 ----
    static bool SaveKernel(const std::string& filepath,
        const UIState& uiState,
        std::string* outError = nullptr);
    static bool LoadKernel(const std::string& filepath,
        UIState& uiState,
        std::string* outError = nullptr);
    // 默认扩展名
    static const char* DefaultExtension() { return ".rbt"; }
    static const char* KernelDefaultExtension() { return ".kernel"; }
private:
    static void EmitUIState(YAML::Emitter& out, const UIState& uiState);
    static void EmitSoftwareShortcuts(YAML::Emitter& out, const std::string& swYaml);
    static bool ApplySoftwareShortcuts(const YAML::Node& node, std::string& outYaml, std::string* outError);
    // ---- YAML 读取（基于 yaml-cpp） ----
    static bool ApplyUIState(const YAML::Node& node, UIState& uiState, std::string* outError);
};
