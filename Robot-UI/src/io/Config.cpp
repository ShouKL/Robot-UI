// ==========================================================================
// Config.cpp — 配置文件序列化（工程清单 / kernel）
// ==========================================================================
#include "Config.h"
#include "..\core\Core.h"
#include <filesystem>
#include <fstream>
#include <functional>
// ==========================================================================
//  Kernel 文件（.kernel） — 样式 + UI 状态（自动保存）
// ==========================================================================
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
        out << YAML::EndMap;  // robot_ui_kernel
        out << YAML::EndMap;  // root
        if (!out.good())
        {
            if (outError) *outError = "YAML emit error: " + out.GetLastError();
            return false;
        }
        std::ofstream ofs(filepath, std::ios::out | std::ios::binary);
        if (!ofs.is_open())
        {
            if (outError) *outError = "Cannot open file for writing: " + filepath;
            return false;
        }
        ofs << out.c_str();
        ofs.close();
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
bool ConfigSerializer::LoadKernel(const std::string& filepath,
    UIState& uiState,
    std::string* outError)
{
    try
    {
        YAML::Node doc = YAML::LoadFile(filepath);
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
// ==========================================================================
//  YAML 写入（基于 yaml-cpp Emitter）
// ==========================================================================
// ==========================================================================
//  YAML 读取（基于 yaml-cpp Node）
// ==========================================================================
static void SafeStrCpy(char* dst, size_t dstSize, const std::string& src)
{
    if (dstSize == 0) return;
    strncpy_s(dst, dstSize, src.c_str(), dstSize - 1);
}
// ==========================================================================
//  UI 状态持久化辅助方法
// ==========================================================================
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
    out << YAML::Key << "terminal_open" << YAML::Value << uiState.terminal_open;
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
    // FileManager 状态
    out << YAML::Key << "robot_path" << YAML::Value << uiState.robot_path;
    out << YAML::Key << "robot_dirty" << YAML::Value << uiState.robot_dirty;
    out << YAML::Key << "recent_files" << YAML::Value << YAML::BeginSeq;
    for (const auto& f : uiState.recent_files)
        out << f;
    out << YAML::EndSeq;
    // 上次打开的文件窗口（重启后恢复）
    out << YAML::Key << "open_files" << YAML::Value << YAML::BeginSeq;
    for (const auto& f : uiState.open_files)
        out << f;
    out << YAML::EndSeq;
    out << YAML::Key << "active_file" << YAML::Value << uiState.active_file;
    // 截图设置
    // 连接设置
    // 启用的插件列表
    out << YAML::Key << "enabled_plugins" << YAML::Value << YAML::BeginSeq;
    for (const auto& name : uiState.enabled_plugins)
        out << name;
    out << YAML::EndSeq;
    // 停用的插件列表（以此为准；空 = 全部启用）
    out << YAML::Key << "disabled_plugins" << YAML::Value << YAML::BeginSeq;
    for (const auto& name : uiState.disabled_plugins)
        out << name;
    out << YAML::EndSeq;

    out << YAML::EndMap;  // ui_state
}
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
    if (const YAML::Node& n = node["terminal_open"];            n.IsDefined()) uiState.terminal_open = n.as<bool>();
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
    // FileManager 状态
    if (const YAML::Node& n = node["robot_path"];  n.IsDefined()) uiState.robot_path = n.as<std::string>();
    if (const YAML::Node& n = node["robot_dirty"]; n.IsDefined()) uiState.robot_dirty = n.as<bool>();
    if (const YAML::Node& n = node["recent_files"]; n.IsDefined() && n.IsSequence())
    {
        uiState.recent_files.clear();
        for (const auto& item : n)
            uiState.recent_files.push_back(item.as<std::string>());
    }
    // 上次打开的文件窗口
    if (const YAML::Node& n = node["open_files"]; n.IsDefined() && n.IsSequence())
    {
        uiState.open_files.clear();
        for (const auto& item : n)
            if (item.IsScalar()) uiState.open_files.push_back(item.as<std::string>());
    }
    if (const YAML::Node& n = node["active_file"]; n.IsDefined() && n.IsScalar())
        uiState.active_file = n.as<std::string>();
    // 截图设置
    // 连接设置
    // 启用的插件列表
    if (const YAML::Node& n = node["enabled_plugins"]; n.IsDefined() && n.IsSequence())
    {
        uiState.enabled_plugins.clear();
        for (const auto& item : n)
            uiState.enabled_plugins.push_back(item.as<std::string>());
    }
    // 停用的插件列表
    if (const YAML::Node& n = node["disabled_plugins"]; n.IsDefined() && n.IsSequence())
    {
        uiState.disabled_plugins.clear();
        for (const auto& item : n)
            uiState.disabled_plugins.push_back(item.as<std::string>());
    }

    return true;
}
// ==========================================================================
void ConfigSerializer::EmitSoftwareShortcuts(YAML::Emitter& out, const std::string& swYaml)
{
    try {
        YAML::Node node = YAML::Load(swYaml);
        out << YAML::Key << "software_shortcuts" << YAML::Value << node;
    }
    catch (...) {}
}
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
// ==========================================================================
//  工程（工作区）：入口 .rbt（manifest） + 分节 YAML + graphs/
// ----------------------------------------------------------------------------
//  MyProject/
//    MyProject.rbt     ← manifest，双击它打开整个工作区
//    扩展名即编辑器类型：
//    robot.rrobot      机器人组件（执行器/传感器）
//    gamepad.rgamepad  手柄映射
//    streams.rstream   视频流
//    protocols.rproto  通信协议帧
//    graphs/*.rgraph   操作模式（节点图）
//    旧工程仍可读 robot.yaml / gamepad.yaml / ...（向后兼容）
//
//    robot.yaml        机器人组件（执行器/传感器）
//    gamepad.yaml      手柄映射
//    streams.yaml      视频流
//    protocols.yaml    通信协议帧
//    graphs/           每张节点图一个文件
// ==========================================================================
namespace {
    constexpr const char* kManifestRoot = "robot_ui_project";
    constexpr int         kProjectFormat = 3;   // 3 = 增加 configs/（一套配置 = robot+gamepad+graph）
    bool WriteYamlFile(const std::filesystem::path& file,
        const std::function<void(YAML::Emitter&)>& emit,
        std::string* outError)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        emit(out);
        out << YAML::EndMap;
        if (!out.good())
        {
            if (outError) *outError = std::string("YAML emit error: ") + out.GetLastError();
            return false;
        }
        std::ofstream ofs(file, std::ios::binary);
        if (!ofs.is_open())
        {
            if (outError) *outError = "Cannot open for writing: " + file.string();
            return false;
        }
        ofs << out.c_str();
        ofs.close();
        return true;
    }
    std::string SanitizeFileName(const std::string& name)
    {
        std::string out;
        out.reserve(name.size());
        for (char c : name)
        {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_';
            out.push_back(ok ? c : '_');
        }
        if (out.empty()) out = "graph";
        return out;
    }
} // namespace
std::string ConfigSerializer::ResolveProjectEntry(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(path, ec))
        return path;
    const fs::path dir(path);
    // 优先 <目录名>.rbt，其次目录里第一个 .rbt
    const fs::path preferred = dir / (dir.filename().string() + ".rbt");
    if (fs::is_regular_file(preferred, ec))
        return preferred.string();
    for (const auto& entry : fs::directory_iterator(dir, ec))
    {
        if (ec) break;
        if (entry.is_regular_file(ec) && entry.path().extension() == ".rbt")
            return entry.path().string();
    }
    return {};
}
// ==========================================================================
// 分节判定：兼容两种命名
//   旧：整节一个文件     robot.rrobot / protocols.yaml …
//   新：一个对象一个文件  ROV.rrobot / Camera.rproto / item_2.rgamepad …
// 只按固定文件名匹配时，新命名下 EmitToText 会返回空串，
// 导致撤销栈永远拿不到快照（Ctrl+Z/Y 图标一直灰）。
// ==========================================================================
namespace
{
    enum class ConfigSection { None, Robot, Input, Streams, Protocols };
    ConfigSection SectionOfConfigName(const std::string& fileName)
    {
        if (fileName == "robot.rrobot" || fileName == "robot.yaml")         return ConfigSection::Robot;
        if (fileName == "gamepad.rgamepad" || fileName == "gamepad.yaml")   return ConfigSection::Input;
        if (fileName == "streams.rstream" || fileName == "streams.yaml")    return ConfigSection::Streams;
        if (fileName == "protocols.rproto" || fileName == "protocols.yaml") return ConfigSection::Protocols;
        const size_t dot = fileName.find_last_of('.');
        if (dot == std::string::npos) return ConfigSection::None;
        const std::string ext = fileName.substr(dot + 1);
        if (ext == "rrobot")   return ConfigSection::Robot;
        if (ext == "rgamepad") return ConfigSection::Input;
        if (ext == "rstream")  return ConfigSection::Streams;
        if (ext == "rproto")   return ConfigSection::Protocols;
        return ConfigSection::None;
    }
}
bool ConfigSerializer::IsProject(const std::string& path)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(path, ec))
        return false;
    if (fs::is_directory(path, ec))
        return !ResolveProjectEntry(path).empty();
    try
    {
        const YAML::Node doc = YAML::LoadFile(path);
        return doc[kManifestRoot].IsDefined();
    }
    catch (...)
    {
        return false;
    }
}
