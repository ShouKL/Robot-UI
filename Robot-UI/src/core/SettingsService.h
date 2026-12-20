// ============================================================================
// File   : Robot-UI/src/core/SettingsService.h
// Module : Core / Settings
// Brief  : 声明界面状态数据结构 UIState 与配置序列化器 ConfigSerializer
// Details:
//   - UIState 汇总面板开关、侧栏与工具箱布局、文件历史及插件启停列表
//   - ConfigSerializer 提供项目判定、.rbt/.kernel 扩展名及内核配置读写接口
// ============================================================================
#pragma once

#include "core/Core.h"
// 集中存储编辑器界面面板开关、布局尺寸、工程路径与插件启停状态
struct UIState
{
    // ----------------------------------------------------------------------------
    // 窗口面板开关与通用选项
    // ----------------------------------------------------------------------------
    bool about_open = false;
    bool option_open = false;
    bool simulation_open = false;
    bool live_streamer_open = false;
    bool robot_status_open = false;
    bool thrust_curve_editor_open = false;
    bool notification_open = false;
    bool terminal_open = false;
    bool autosave = true;
    int  onboarding_version = 0;
    bool monitor_wall_open = false;

    // ----------------------------------------------------------------------------
    // 布局尺寸与工程状态
    // ----------------------------------------------------------------------------
    float node_left_side_width = 180.0f;
    float node_right_side_width = 200.0f;
    std::string software_shortcuts_yaml;
    std::string robot_path;
    bool robot_dirty = false;
    bool kernel_dirty = false;

    // ----------------------------------------------------------------------------
    // 文件会话、布局及插件列表
    // ----------------------------------------------------------------------------
    std::vector<std::string> recent_files;
    std::vector<std::string> open_files;
    std::string active_file;
    std::vector<std::string> sidebar_bag;
    std::vector<std::string> toolbox_layout;
    std::vector<std::string> enabled_plugins;
    std::vector<std::string> disabled_plugins;
};
// 负责工程路径识别与 UIState 内核配置文件 YAML 读写工具类
class ConfigSerializer
{
public:

    // ----------------------------------------------------------------------------
    // 工程识别与内核读写接口
    // ----------------------------------------------------------------------------
    // 判断指定路径是否为含 .rbt 入口的工程目录或有效工程文件
    static bool IsProject(const std::string& path);
    // 解析工程目录对应的 .rbt 入口文件路径，非目录则原样返回
    static std::string ResolveProjectEntry(const std::string& path);
    // 将 UIState 与快捷键配置序列化为 YAML 并原子写入内核文件
    static bool SaveKernel(const std::string& filepath,
        const UIState& uiState,
        std::string* outError = nullptr);
    // 从内核 YAML 文件读取并恢复 UIState 与快捷键配置
    static bool LoadKernel(const std::string& filepath,
        UIState& uiState,
        std::string* outError = nullptr);
    static const char* DefaultExtension() { return ".rbt"; }
    static const char* KernelDefaultExtension() { return ".kernel"; }
private:

    // ----------------------------------------------------------------------------
    // 内部 YAML 序列化辅助方法
    // ----------------------------------------------------------------------------
    // 将 UIState 各字段序列化写入 YAML::Emitter 输出流
    static void EmitUIState(YAML::Emitter& out, const UIState& uiState);
    // 将软件快捷键 YAML 字符串解析后写入输出流节点
    static void EmitSoftwareShortcuts(YAML::Emitter& out, const std::string& swYaml);
    // 将 YAML 快捷键节点重新渲染为字符串并写入 outYaml
    static bool ApplySoftwareShortcuts(const YAML::Node& node, std::string& outYaml, std::string* outError);
    // 从 YAML 节点按已定义键增量解析并更新 uiState 字段
    static bool ApplyUIState(const YAML::Node& node, UIState& uiState, std::string* outError);
};
