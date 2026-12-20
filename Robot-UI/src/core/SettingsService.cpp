// ============================================================================
// File   : Robot-UI/src/core/SettingsService.cpp
// Module : Core / Settings
// Brief  : 实现内核配置 YAML 序列化持久化及项目目录与文件识别逻辑
// Details:
//   - SaveKernel 与 LoadKernel 读写 robot_ui_kernel 配置并经 atomicfile 原子落盘
//   - EmitUIState/ApplyUIState 及 SoftwareShortcuts 相关方法编解码界面与快捷键
//   - ResolveProjectEntry 与 IsProject 校验 .rbt 入口路径及 kManifestRoot 清单
// ============================================================================
#include "core/SettingsService.h"
#include "platform/AtomicFile.h"
#include "platform/FileService.h"
#include "core/Core.h"
#include <filesystem>
#include <fstream>
#include <functional>
namespace {
    inline std::string PathToUtf8(const std::filesystem::path& p) { return FileService::PathToUtf8(p); }
}

// ----------------------------------------------------------------------------
// 内核配置保存与加载
// ----------------------------------------------------------------------------
// 将 UIState 与非空快捷键配置序列化为 version 1 格式并原子写盘
bool ConfigSerializer::SaveKernel(const std::string& filepath,
    const UIState& uiState,
    std::string* outError)
{
    try
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "robot_ui_kernel" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "version" << YAML::Value << 1;
        EmitUIState(out, uiState);
        if (!uiState.software_shortcuts_yaml.empty())
            EmitSoftwareShortcuts(out, uiState.software_shortcuts_yaml);
        out << YAML::EndMap;
        out << YAML::EndMap;
        if (!out.good())
        {
            if (outError) *outError = "YAML emit error: " + out.GetLastError();
            return false;
        }
        // 通过 u8path 转换 UTF-8 路径，并经 atomicfile 原子写盘防损坏
        if (!atomicfile::WriteText(std::filesystem::u8path(filepath), out.c_str(), outError))
            return false;
        return true;
    }
    catch (const YAML::Exception& e)
    {
        if (outError) *outError = std::string("SaveKernel YAML exception: ") + e.what();
        return false;
    }
    catch (const std::exception& e)
    {
        if (outError) *outError = std::string("SaveKernel exception: ") + e.what();
        return false;
    }
}
// 解析内核 YAML 根键 robot_ui_kernel 并恢复 UIState 与快捷键配置
bool ConfigSerializer::LoadKernel(const std::string& filepath,
    UIState& uiState,
    std::string* outError)
{
    try
    {
        // 使用 u8path 兼容非 ASCII 路径，并以二进制模式读取避免换行符转换
        std::ifstream ifs(std::filesystem::u8path(filepath), std::ios::binary);
        if (!ifs.is_open())
        {
            if (outError) *outError = "Cannot open kernel file: " + filepath;
            return false;
        }
        YAML::Node doc = YAML::Load(ifs);
        if (!doc.IsMap())
        {
            if (outError) *outError = "Root YAML node is not a map";
            return false;
        }
        const YAML::Node& cfg = doc["robot_ui_kernel"];
        if (!cfg.IsDefined() || cfg.IsNull())
        {
            if (outError) *outError = "Missing top-level key: robot_ui_kernel";
            return false;
        }
        if (const YAML::Node& uiNode = cfg["ui_state"]; uiNode.IsDefined())
        {
            if (!ApplyUIState(uiNode, uiState, outError))
                return false;
        }
        // 快捷键节点解析失败不会阻断 LoadKernel 返回，保证基础界面状态可用
        if (const YAML::Node& swNode = cfg["software_shortcuts"]; swNode.IsDefined())
            ApplySoftwareShortcuts(swNode, uiState.software_shortcuts_yaml, outError);
        return true;
    }
    catch (const YAML::BadFile& e)
    {
        if (outError) *outError = std::string("Cannot open kernel file: ") + e.what();
        return false;
    }
    catch (const YAML::Exception& e)
    {
        if (outError) *outError = std::string("LoadKernel YAML exception: ") + e.what();
        return false;
    }
    catch (const std::exception& e)
    {
        if (outError) *outError = std::string("LoadKernel exception: ") + e.what();
        return false;
    }
}

// ----------------------------------------------------------------------------
// UI 状态序列化与反序列化
// ----------------------------------------------------------------------------
// 将 UIState 各字段按标量与序列格式写入 ui_state 映射节点
void ConfigSerializer::EmitUIState(YAML::Emitter& out, const UIState& uiState)
{
    out << YAML::Key << "ui_state" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "about_open" << YAML::Value << uiState.about_open;
    out << YAML::Key << "option_open" << YAML::Value << uiState.option_open;
    out << YAML::Key << "simulation_open" << YAML::Value << uiState.simulation_open;
    out << YAML::Key << "live_streamer_open" << YAML::Value << uiState.live_streamer_open;
    out << YAML::Key << "robot_status_open" << YAML::Value << uiState.robot_status_open;
    out << YAML::Key << "thrust_curve_editor_open" << YAML::Value << uiState.thrust_curve_editor_open;
    out << YAML::Key << "notification_open" << YAML::Value << uiState.notification_open;
    out << YAML::Key << "autosave" << YAML::Value << uiState.autosave;
    out << YAML::Key << "onboarding_version" << YAML::Value << uiState.onboarding_version;
    out << YAML::Key << "terminal_open" << YAML::Value << uiState.terminal_open;
    // 侧边栏与工具箱布局仅在非空时输出，避免空序列冗余写入配置
    if (!uiState.sidebar_bag.empty())
    {
        out << YAML::Key << "sidebar_bag" << YAML::Value << YAML::BeginSeq;
        for (const auto& s : uiState.sidebar_bag)
            out << s;
        out << YAML::EndSeq;
    }
    if (!uiState.toolbox_layout.empty())
    {
        out << YAML::Key << "toolbox_layout" << YAML::Value << YAML::BeginSeq;
        for (const auto& s : uiState.toolbox_layout)
            out << s;
        out << YAML::EndSeq;
    }
    out << YAML::Key << "monitor_wall_open" << YAML::Value << uiState.monitor_wall_open;
    out << YAML::Key << "node_left_side_width" << YAML::Value << uiState.node_left_side_width;
    out << YAML::Key << "node_right_side_width" << YAML::Value << uiState.node_right_side_width;
    out << YAML::Key << "robot_path" << YAML::Value << uiState.robot_path;
    out << YAML::Key << "robot_dirty" << YAML::Value << uiState.robot_dirty;
    out << YAML::Key << "recent_files" << YAML::Value << YAML::BeginSeq;
    for (const auto& f : uiState.recent_files)
        out << f;
    out << YAML::EndSeq;
    out << YAML::Key << "open_files" << YAML::Value << YAML::BeginSeq;
    for (const auto& f : uiState.open_files)
        out << f;
    out << YAML::EndSeq;
    out << YAML::Key << "active_file" << YAML::Value << uiState.active_file;
    out << YAML::Key << "enabled_plugins" << YAML::Value << YAML::BeginSeq;
    for (const auto& name : uiState.enabled_plugins)
        out << name;
    out << YAML::EndSeq;
    out << YAML::Key << "disabled_plugins" << YAML::Value << YAML::BeginSeq;
    for (const auto& name : uiState.disabled_plugins)
        out << name;
    out << YAML::EndSeq;

    out << YAML::EndMap;
}
// 按 YAML 中已定义的键增量覆盖 uiState 字段，缺失键保留默认值
bool ConfigSerializer::ApplyUIState(const YAML::Node& node, UIState& uiState, std::string* outError)
{
    (void)outError;
    if (const YAML::Node& n = node["about_open"];               n.IsDefined()) uiState.about_open = n.as<bool>();
    if (const YAML::Node& n = node["option_open"];              n.IsDefined()) uiState.option_open = n.as<bool>();
    if (const YAML::Node& n = node["simulation_open"];          n.IsDefined()) uiState.simulation_open = n.as<bool>();
    if (const YAML::Node& n = node["live_streamer_open"];       n.IsDefined()) uiState.live_streamer_open = n.as<bool>();
    if (const YAML::Node& n = node["robot_status_open"];        n.IsDefined()) uiState.robot_status_open = n.as<bool>();
    if (const YAML::Node& n = node["thrust_curve_editor_open"]; n.IsDefined()) uiState.thrust_curve_editor_open = n.as<bool>();
    if (const YAML::Node& n = node["notification_open"];        n.IsDefined()) uiState.notification_open = n.as<bool>();
    if (const YAML::Node& n = node["autosave"]; n.IsDefined()) uiState.autosave = n.as<bool>();
    if (const YAML::Node& n = node["onboarding_version"]; n.IsDefined()) uiState.onboarding_version = n.as<int>();
    if (const YAML::Node& n = node["terminal_open"];            n.IsDefined()) uiState.terminal_open = n.as<bool>();
    // 各序列字段解析前先清空旧容器内容，避免与默认或既有列表叠加
    if (const YAML::Node& n = node["sidebar_bag"]; n.IsDefined() && n.IsSequence())
    {
        uiState.sidebar_bag.clear();
        for (const auto& item : n)
            if (item.IsScalar()) uiState.sidebar_bag.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["toolbox_layout"]; n.IsDefined() && n.IsSequence())
    {
        uiState.toolbox_layout.clear();
        for (const auto& item : n)
            if (item.IsScalar()) uiState.toolbox_layout.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["monitor_wall_open"];        n.IsDefined()) uiState.monitor_wall_open = n.as<bool>();
    if (const YAML::Node& n = node["node_left_side_width"];     n.IsDefined()) uiState.node_left_side_width = n.as<float>();
    if (const YAML::Node& n = node["node_right_side_width"];    n.IsDefined()) uiState.node_right_side_width = n.as<float>();
    if (const YAML::Node& n = node["robot_path"];  n.IsDefined()) uiState.robot_path = n.as<std::string>();
    if (const YAML::Node& n = node["robot_dirty"]; n.IsDefined()) uiState.robot_dirty = n.as<bool>();
    if (const YAML::Node& n = node["recent_files"]; n.IsDefined() && n.IsSequence())
    {
        uiState.recent_files.clear();
        for (const auto& item : n)
            uiState.recent_files.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["open_files"]; n.IsDefined() && n.IsSequence())
    {
        uiState.open_files.clear();
        for (const auto& item : n)
            if (item.IsScalar()) uiState.open_files.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["active_file"]; n.IsDefined() && n.IsScalar())
        uiState.active_file = n.as<std::string>();
    if (const YAML::Node& n = node["enabled_plugins"]; n.IsDefined() && n.IsSequence())
    {
        uiState.enabled_plugins.clear();
        for (const auto& item : n)
            uiState.enabled_plugins.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["disabled_plugins"]; n.IsDefined() && n.IsSequence())
    {
        uiState.disabled_plugins.clear();
        for (const auto& item : n)
            uiState.disabled_plugins.push_back(item.as<std::string>());
    }

    return true;
}

// ----------------------------------------------------------------------------
// 快捷键配置节点转换
// ----------------------------------------------------------------------------
// 将快捷键 YAML 文本解析为节点并写入 software_shortcuts 键
void ConfigSerializer::EmitSoftwareShortcuts(YAML::Emitter& out, const std::string& swYaml)
{
    try {
        YAML::Node node = YAML::Load(swYaml);
        out << YAML::Key << "software_shortcuts" << YAML::Value << node;
    }
    // 快捷键 YAML 解析失败仅记录警告日志，避免中断内核其余配置保存
    catch (const std::exception& e) {
        WL_WARN_TAG("CONFIG", "EmitSoftwareShortcuts failed: {}", e.what());
    }
}
// 将 software_shortcuts 节点重新序列化为 YAML 文本并输出至 outYaml
bool ConfigSerializer::ApplySoftwareShortcuts(const YAML::Node& node, std::string& outYaml, std::string* outError)
{
    (void)outError;
    try {
        YAML::Emitter em;
        em << node;
        outYaml = em.c_str();
        return true;
    }
    catch (...) {
        return false;
    }
}
namespace {
    constexpr const char* kManifestRoot = "robot_ui_project";
}

// ----------------------------------------------------------------------------
// 工程目录识别与入口解析
// ----------------------------------------------------------------------------
// 在目录内查找同名 .rbt 入口文件，缺失时回退至首个 .rbt 文件
std::string ConfigSerializer::ResolveProjectEntry(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::u8path(path);
    // 非目录路径视为直接文件入口原样返回，无有效 .rbt 文件时返回空串
    if (!fs::is_directory(dir, ec))
        return path;
    // 优先匹配与目录同名的 .rbt 文件，采用宽字符拼接兼容 Windows 路径
    const fs::path preferred = dir / (dir.filename().wstring() + L".rbt");
    if (fs::is_regular_file(preferred, ec))
        return PathToUtf8(preferred);
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (ec) break;
        if (entry.is_regular_file(ec) && entry.path().extension() == L".rbt")
            return PathToUtf8(entry.path());
    }
    return {};
}
// 判定路径是否为包含 .rbt 入口的工程目录或含 robot_ui_project 根键的文件
bool ConfigSerializer::IsProject(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path p = fs::u8path(path);
    if (!fs::exists(p, ec))
        return false;
    // 目录按是否存在有效 .rbt 入口判定，普通文件则读取 YAML 校验清单根键
    if (fs::is_directory(p, ec))
        return !ResolveProjectEntry(path).empty();
    try
    {
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs.is_open())
            return false;
        const YAML::Node doc = YAML::Load(ifs);
        return doc[kManifestRoot].IsDefined();
    }
    catch (...)
    {
        return false;
    }
}
