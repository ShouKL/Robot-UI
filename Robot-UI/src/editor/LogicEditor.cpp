// ==========================================================================
// LogicEditor.cpp — 图编辑器窗口（复用旧节点图编辑器）
// ==========================================================================
#include "LogicEditor.h"
#include "../core/Command.h"
#include "..\graph\NodeCanvasCommands.h"
#include "../io/SaveService.h"
#include "..\runtime\Driver.h"
#include "..\runtime\ProtocolRuntime.h"
#include "FilePanel.h"
#include "..\model\Input.h"
#include "..\ui\YamlPane.h"
#include "..\ui\Style.h"
#include "..\graph\LogicGraphEditor.h"
#include "..\ui\Style.h"
#include "Walnut/Core/Log.h"
#include <yaml-cpp/yaml.h>
#include <map>
#include <tuple>
namespace ed = ax::NodeEditor;

#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;
namespace
{
    DataEncoding ToEncoding(proto::ScalarType t)
    {
        switch (t)
        {
        case proto::ScalarType::U8:   return DataEncoding::Uint8;
        case proto::ScalarType::U16:  return DataEncoding::Uint16;
        case proto::ScalarType::U32:  return DataEncoding::Uint32;
        case proto::ScalarType::I8:   return DataEncoding::Int8;
        case proto::ScalarType::I16:  return DataEncoding::Int16;
        case proto::ScalarType::I32:  return DataEncoding::Int32;
        case proto::ScalarType::F32:  return DataEncoding::Float32;
        case proto::ScalarType::F64:  return DataEncoding::Float64;
        case proto::ScalarType::Bool: return DataEncoding::Bool;
        }
        return DataEncoding::Float32;
    }
    void SetName(char* dst, size_t size, const std::string& src)
    {
        std::snprintf(dst, size, "%s", src.c_str());
    }
    // 约定：工作区文件夹名 = 入口 .rbt 文件名（C2/C2.rbt）
    // logic 只在“自己所在文件夹/上层文件夹”里找 <文件夹名>.rbt，不扫其它工作区
    fs::path FindWorkspaceRbt(const fs::path& graphPath)
    {
        for (fs::path dir = graphPath.parent_path(); !dir.empty(); dir = dir.parent_path())
        {
            const fs::path candidate = dir / (dir.filename().string() + ".rbt");
            std::error_code ec;
            if (fs::is_regular_file(candidate, ec))
            {
                try
                {
                    const YAML::Node pj = YAML::LoadFile(candidate.string())["project"];
                    const YAML::Node g0n = pj ? (pj["logic"] ? pj["logic"] : pj["graph"]) : YAML::Node();
                    if (g0n && fs::u8path(g0n.as<std::string>()).stem() == graphPath.stem())
                        return candidate;
                }
                catch (...) {}
            }
            if (dir == dir.root_path())
                break;
        }
        return {};
    }
    // 同目录 <stem>.protocol → frame(header/tail/fields) / protocolName
    void LoadSiblingProtocol(const std::string& path, project::GraphBundle& b)
    {
        std::error_code ec;
        if (!fs::is_regular_file(fs::u8path(path), ec))
            return;
        b.protocolFile = path;
        b.protocolPath = path;
        b.protocolType = "raw";
        try
        {
            const YAML::Node root = YAML::LoadFile(path);
            if (const YAML::Node t = root["type"]; t && t.IsScalar())
            {
                const std::string type = t.as<std::string>();
                if (!type.empty())
                    b.protocolType = type;
            }
        }
        catch (...) {}
        // 统一走 proto::Model（comm: 结构）
        proto::Model pm;
        if (!pm.Load(path))
        {
            if (b.protocolType == "raw")
                WL_WARN_TAG("GRAPH", "协议加载失败 {}", path);
            return;
        }
        const proto::Frame* tx = nullptr;
        b.frames.clear();
        b.rxFrames.clear();
        for (const auto& f : pm.Frames())
        {
            if (f.dir == "RX")
                b.rxFrames.push_back(f);
            else
            {
                b.frames.push_back(f);
                if (!tx)
                    tx = &f;
            }
        }
        if (!tx && !pm.Frames().empty())
            tx = &pm.Frames().front();
        b.protocolKey = fs::u8path(path).stem().string();
        b.protocolName = tx ? tx->name : b.protocolKey;
        b.transport = pm.Link().transport;
        b.host = pm.Link().host;
        b.remotePort = pm.Link().remotePort;
        b.localPort = pm.Link().localPort;
        b.sendFreqHz = pm.Link().sendFreqHz;
        b.retryCount = pm.Link().retryCount;
        b.connectRetry = pm.Link().connectRetry;
        b.sendRetry = pm.Link().sendRetry;
        b.comPort = pm.Link().comPort;
        b.baudRate = pm.Link().baudRate;
        b.dataBits = pm.Link().dataBits;
        b.stopBits = pm.Link().stopBits;
        b.parity = pm.Link().parity;
        if (tx)
            b.frame = *tx;               // header / tail / 字段 / 校验 / 命令字全都带上
        b.frame.name = b.protocolName;
        b.frame.dir = "TX";
        b.rows = (int)b.frame.fields.size();
        b.bytes = proto::Model::FrameSize(b.frame);
        if (b.protocolType != "raw")
        {
            b.frame = proto::Frame{};
            b.protocolName = b.protocolKey;
            b.rows = 0;
            b.bytes = 0;
        }
    }
} // namespace
bool LogicEditorPanel::PasteFromClipboard()
{
    return nodecanvas::PasteFromRequest(*m_Mgr, m_Mgr->GetCanvas(), "logic", m_Path);
}

LogicEditorPanel::LogicEditorPanel()
{
    m_Mgr = std::make_unique<LogicGraphEditor>();
    m_Mgr->SetPasteHandler([this]() { return PasteFromClipboard(); });
    m_Mgr->SetOnStateRestored([this](const std::string& state) { OnGraphStateRestored(state); });
    auto pushHistory = [this](std::unique_ptr<ICommand> command) {
        m_Mgr->NotifyHistoryPushed();
        m_Session.PushCommand(std::move(command));
        m_Session.MarkDirty();
    };
    m_Mgr->SetCommandSink(pushHistory);
    m_Mgr->SetHistorySink(pushHistory);
}
LogicEditorPanel::~LogicEditorPanel()
{
    // 关闭只是隐藏，对象保留到退出；这里仍兜底清焦点，避免 Focused() 悬空
    filepanel::Forget(this);
    filepanel::CancelAutoSaveFor(this);
    m_Mgr.reset();
}
void LogicEditorPanel::Open(const std::string& path)
{
    m_Path = path;
    m_Session.Open(path);
    m_DockFrames = 3;
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    if (Load())
        m_Open = true;
}
bool LogicEditorPanel::Load()
{
    if (m_Path.empty())
        return false;
    std::vector<std::string> errors;
    if (!project::LoadGraphFile(m_Path, m_Bundle, errors))
    {
        for (const auto& e : errors)
            WL_ERROR_TAG("GRAPH", "{}: {}", m_Path, e);
        if (m_Bundle.nodes.empty())
            return false;
    }
    for (const auto& e : errors)
        WL_WARN_TAG("GRAPH", "{}: {}", m_Path, e);
    // 每次打开都从空输入/协议开始；没有 .input 时不能沿用上一次工程的字段
    m_Bundle.inputs.clear();
    m_Bundle.protocols.clear();
    // ---- 工作区清单是唯一来源：<文件夹名>.rbt 的 inputs/protocols ----
    {
        const fs::path graphPath = fs::u8path(m_Path);
        const fs::path rbt = FindWorkspaceRbt(graphPath);
        if (!rbt.empty())
        {
            try
            {
                const fs::path dir = rbt.parent_path();
                const YAML::Node pj = YAML::LoadFile(rbt.string())["project"];
                if (pj)
                {
                    m_Bundle.inputs.clear();
                    if (const YAML::Node ins = pj["inputs"]; ins && ins.IsSequence())
                    {
                        for (const auto& one : ins)
                        {
                            const std::string rel = one.as<std::string>();
                            if (!fs::exists(dir / fs::u8path(rel)))
                                continue;
                            project::InputBound ib;
                            ib.file = rel;
                            ib.name = fs::u8path(rel).stem().string();
                            std::string type = "xbox";
                            try
                            {
                                const YAML::Node gp = YAML::LoadFile((dir / fs::u8path(rel)).string());
                                const YAML::Node g = gp["input"] ? gp["input"] : (gp["gamepad"] ? gp["gamepad"] : gp);
                                const std::string oldInputName = g["name"] ? g["name"].as<std::string>() : std::string();
                                if (!oldInputName.empty() && oldInputName != ib.name)
                                {
                                    const std::string oldPrefix = oldInputName + ".";
                                    for (auto& n : m_Bundle.nodes)
                                        if (n.keyName.rfind(oldPrefix, 0) == 0)
                                            n.keyName = ib.name + n.keyName.substr(oldInputName.size());
                                }
                                if (g["device"]) ib.device = g["device"].as<std::string>();
                                if (g["type"]) type = g["type"].as<std::string>();
                                else if (ib.device == "keyboard") type = "keyboard";
                                else if (ib.device == "custom") type = "custom";
                                if (ib.device == "keyboard" && type != "custom")
                                    type = "keyboard";
                                ib.inputType = type;
                                if (g["base"]) ib.templateName = g["base"].as<std::string>();
                                if (type == "custom")
                                {
                                    auto collect = [&](const char* k, std::set<std::string>& dst) {
                                        const YAML::Node seq = g[k];
                                        if (!seq || !seq.IsSequence())
                                            return;
                                        for (const auto& x : seq)
                                            if (x["key"])
                                                dst.insert(x["key"].as<std::string>());
                                    };
                                    collect("axes", ib.axes);
                                    collect("buttons", ib.buttons);
                                }
                            }
                            catch (...) {}
                            if (type != "custom")
                            {
                                ib.axes.clear();
                                ib.buttons.clear();
                                project::TemplateFields(type, ib.axes, ib.buttons);
                            }
                            m_Bundle.inputs.push_back(std::move(ib));
                        }
                    }

                    m_Bundle.protocols.clear();
                    if (const YAML::Node ps = pj["protocols"]; ps && ps.IsSequence())
                    {
                        for (const auto& one : ps)
                        {
                            const std::string rel = one.as<std::string>();
                            std::string relFile = rel;
                            if (!fs::exists(dir / fs::u8path(relFile)))
                            {
                                std::vector<std::string> found;
                                for (const auto& e : fs::directory_iterator(dir))
                                    if (e.is_regular_file() && e.path().extension() == ".protocol")
                                        found.push_back(e.path().filename().string());
                                if (found.size() == 1)
                                    relFile = found.front();
                            }
                            project::GraphBundle tmp;
                            LoadSiblingProtocol((dir / fs::u8path(relFile)).string(), tmp);
                            project::ProtocolBound pb;
                            pb.file = relFile;
                            pb.sourcePath = (dir / fs::u8path(relFile)).string();
                            pb.type = tmp.protocolType;
                            pb.key = fs::u8path(relFile).stem().string();
                            pb.frames = tmp.frames;
                            pb.rxFrames = tmp.rxFrames;
                            pb.transport = tmp.transport;
                            pb.host = tmp.host;
                            pb.remotePort = tmp.remotePort;
                            pb.localPort = tmp.localPort;
                            pb.sendFreqHz = tmp.sendFreqHz;
                            pb.connectRetry = tmp.connectRetry;
                            pb.sendRetry = tmp.sendRetry;
                            pb.comPort = tmp.comPort;
                            pb.baudRate = tmp.baudRate;
                            pb.dataBits = tmp.dataBits;
                            pb.stopBits = tmp.stopBits;
                            pb.parity = tmp.parity;
                            if (pb.type != "raw")
                            {
                                std::string profileError;
                                if (!hostprofile::LoadFromProtocol(pb.sourcePath, pb.profile, &profileError))
                                    WL_WARN_TAG("GRAPH", "宿主字段加载失败 {}: {}",
                                        pb.sourcePath, profileError);
                            }
                            m_Bundle.protocols.push_back(std::move(pb));
                        }
                    }
                    if (!m_Bundle.protocols.empty())
                    {
                        m_Bundle.protocolType = m_Bundle.protocols.front().type;
                        m_Bundle.protocolPath = m_Bundle.protocols.front().sourcePath;
                    }
                    // output_target 只保留 帧.字段（旧前缀自动剥掉）
                    for (auto& n : m_Bundle.nodes)
                    {
                        if (n.type != (int)project::kNodeCustomOutput || n.outputTarget.empty())
                            continue;
                        for (const auto& pb : m_Bundle.protocols)
                        {
                            if (pb.type != "raw")
                                continue;
                            bool hit = false;
                            for (const auto& f : pb.frames)
                                for (const auto& r : f.fields)
                                {
                                    const std::string suffix = f.name + "." + r.name;
                                    if (n.outputTarget == suffix ||
                                        (n.outputTarget.size() > suffix.size() &&
                                         n.outputTarget.compare(n.outputTarget.size() - suffix.size(),
                                             suffix.size(), suffix) == 0 &&
                                         n.outputTarget[n.outputTarget.size() - suffix.size() - 1] == '.'))
                                    {
                                        n.outputTarget = suffix;
                                        hit = true;
                                        break;
                                    }
                                }
                            if (hit) break;
                        }
                    }
                    WL_INFO_TAG("GRAPH", "工作区载入: 输入 {} 份 / 协议 {} 份",
                        (int)m_Bundle.inputs.size(), (int)m_Bundle.protocols.size());
                }
            }
            catch (...) {}
        }
    }    BuildViews();
    LogicGraph* ng = m_Mgr->GetSelectedGraph();
    if (!ng)
    {
        m_Mgr->AddItem();
        ng = m_Mgr->GetSelectedGraph();
    }
    if (!ng)
    {
        WL_ERROR_TAG("GRAPH", "编辑器没有可用的图");
        return false;
    }
    const std::string yaml = project::GraphToYaml(m_Bundle);
    if (!m_Mgr->LoadGraphYaml(*ng, yaml))
    {
        WL_ERROR_TAG("GRAPH", "图数据装载失败 '{}'", m_Path);
        return false;
    }
    SetName(ng->name, sizeof(ng->name), fs::u8path(m_Path).stem().string());
    {
        std::vector<int> refs;
        for (int ci = 0; ci < (int)m_Bundle.protocols.size(); ++ci)
            refs.push_back(ci);
        ng->SetCommRefs(refs);
    }
    m_Session.Loaded(m_Mgr->GraphYamlSafe(*ng));
    m_ProtocolsStamp = ProtocolsStamp();
    m_InputsStamp = InputsStamp();
    WL_INFO_TAG("GRAPH", "编辑器打开 '{}': {} 节点 / {} 连线 / {} 全局变量",
        fs::u8path(m_Path).filename().string(),
        (int)m_Bundle.nodes.size(), (int)m_Bundle.links.size(), (int)m_Bundle.globals.size());
    return true;
}
std::string LogicEditorPanel::InputsStamp() const
{
    const fs::path rbt = FindWorkspaceRbt(fs::u8path(m_Path));
    if (rbt.empty())
        return "no-rbt";
    std::error_code ec;
    std::string s = "rbt:" + rbt.string();
    s += "|" + std::to_string((long long)fs::last_write_time(rbt, ec).time_since_epoch().count());
    for (const auto& ib : m_Bundle.inputs)
    {
        const fs::path p = fs::u8path(ib.file);
        const bool exists = fs::is_regular_file(p, ec);
        s += "|" + ib.file + ":" + (exists ? "1" : "0");
        if (exists)
        {
            s += ":" + std::to_string((long long)fs::file_size(p, ec));
            s += ":" + std::to_string((long long)fs::last_write_time(p, ec).time_since_epoch().count());
        }
    }
    return s;
}

std::string LogicEditorPanel::ProtocolsStamp() const
{
    const fs::path rbt = FindWorkspaceRbt(fs::u8path(m_Path));
    if (rbt.empty())
        return "no-rbt";
    std::error_code ec;
    std::string s = rbt.string();
    s += "|" + std::to_string((long long)fs::last_write_time(rbt, ec).time_since_epoch().count());
    for (const auto& pb : m_Bundle.protocols)
    {
        const fs::path p = rbt.parent_path() / fs::u8path(pb.file);
        const bool exists = fs::is_regular_file(p, ec);
        s += "|" + pb.file + ":" + pb.type + ":" + (exists ? "1" : "0");
        if (exists)
            s += ":" + std::to_string((long long)fs::last_write_time(p, ec).time_since_epoch().count());
    }
    return s;
}

void LogicEditorPanel::BuildViews()
{
    LogicGraph* ng = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    if (!ng)
        return;
    auto protocolAbsPath = [&](const project::ProtocolBound& pb) -> std::string {
        if (!pb.sourcePath.empty())
            return pb.sourcePath;
        if (pb.file.empty())
            return {};
        return (fs::u8path(m_Path).parent_path() / fs::u8path(pb.file)).string();
    };
    std::map<std::string, std::shared_ptr<protocol_runtime::Binding>> protocolBindings;
    for (const auto& pb : m_Bundle.protocols)
    {
        if (pb.type.empty() || pb.type == "raw")
            continue;
        const std::string abs = protocolAbsPath(pb);
        auto binding = protocol_runtime::Manager::Get().ConfigureFromProfile(
            pb.type, abs, pb.key, pb.profile);
        if (binding)
            protocolBindings[pb.key] = std::move(binding);
    }
    if (!protocolBindings.empty())
    {
        size_t fieldCount = 0;
        size_t actionCount = 0;
        for (const auto& kv : protocolBindings)
        {
            for (const auto& f : kv.second->fields)
                if (f.valueType != RUI_VALUE_STRING)
                    ++fieldCount;
            actionCount += kv.second->actions.size();
        }
        WL_INFO_TAG("GRAPH", "宿主协议字段: {} 个协议 / {} 只读字段 / {} 可写字段",
            (int)protocolBindings.size(), (int)fieldCount, (int)actionCount);
    }
    // ---- 输入字段（可能多份 .input）：左栏 Keys / 模拟量标记 ----
    // 命名空间统一为 "设备名.字段名"（与 GraphInput::Compile 的前缀一致）
    {
        std::vector<std::string> keys;
        std::set<std::string> analog;
        auto addInput = [&](const std::string& devName,
                            const std::set<std::string>& axes,
                            const std::set<std::string>& buttons)
        {
            const std::string pre = devName.empty() ? std::string() : (devName + ".");
            for (const auto& k : axes)    { keys.push_back(pre + k); analog.insert(pre + k); }
            for (const auto& k : buttons) { keys.push_back(pre + k); }
        };
        for (const auto& ib : m_Bundle.inputs)
            addInput(ib.name, ib.axes, ib.buttons);
        WL_INFO_TAG("GRAPH", "Inputs 键: {} 个（仅输入设备；协议遥测走 Telemetry / RX Source）",
            (int)keys.size());
        ng->SetPadKeys(keys, analog);
        // SetPadKeys 只更新可用字段；旧的运行值还在 snapshot 里，
        // 必须一起清掉，否则 Inputs 左栏仍会把 Input1.* 显示出来。
        ng->PruneKeyValues(std::set<std::string>(keys.begin(), keys.end()));
    }

    // ---- 旧图迁移：节点里的裸字段名（"LSY"）补成 "设备.字段" ----
    {
        std::set<std::string> all;
        std::string onlyDev;
        int devCount = 0;
        for (const auto& ib : m_Bundle.inputs)
        {
            onlyDev = ib.name;
            ++devCount;
            for (const auto& a : ib.axes)    all.insert(ib.name + "." + a);
            for (const auto& b : ib.buttons) all.insert(ib.name + "." + b);
        }
        int migrated = 0;
        if (devCount == 1)
        {
            for (auto& n : ng->m_Nodes)
            {
                if (n.KeyName.empty() || n.KeyName.find('.') != std::string::npos)
                    continue;
                const std::string full = onlyDev + "." + n.KeyName;
                if (all.count(full))
                {
                    n.KeyName = full;
                    ++migrated;
                }
            }
        }
        if (migrated > 0)
            WL_INFO_TAG("GRAPH", "已把 {} 个节点的键名补成 '设备.字段'", migrated);
    }

    // ---- 协议帧（来自 .protocol，可能多份）：右栏 Output Values 的目标 ----
    {
        std::vector<CommView> comms;
        auto addProtocol = [&](const std::string& protoName, const std::string& protoFile, const std::vector<proto::Frame>& frames,
            const std::vector<proto::Frame>& rxFrames)
        {
            CommView cv;
            cv.name = protoName;
            cv.file = protoFile;
            cv.rxFrames = rxFrames;
            for (const proto::Frame& fr : frames)
            {
                ProtocolSendConfig cfg;
                SetName(cfg.name, sizeof(cfg.name), fr.name.empty() ? "TX" : fr.name.c_str());
                const std::string frameName = fr.name.empty() ? std::string("Frame") : fr.name;
                for (const auto& f : fr.fields)
                {
                    if (f.source != proto::FieldSource::Writable)
                        continue;
                    SendField sf;
                    sf.name = f.name;
                    sf.field_path = frameName + "." + f.name;   // 帧.字段（命名空间由协议文件派生）
                    sf.encoding = ToEncoding(f.scalar);
                    sf.spec = f;   // 复制枚举/范围/步进等属性
                    cfg.fields.push_back(std::move(sf));
                }
                cv.sends.push_back(std::move(cfg));
            }
            comms.push_back(std::move(cv));
        };
        if (!m_Bundle.protocols.empty())
        {
            for (size_t pi = 0; pi < m_Bundle.protocols.size(); ++pi)
            {
                const auto& pb = m_Bundle.protocols[pi];
                if (pb.type != "raw")
                {
                    // 插件协议：Telemetry 用 schema 的只读字段生成伪帧，Transmit 用可写字段分组。
                    CommView cv;
                    cv.name = pb.key;
                    cv.file = protocolAbsPath(pb);
                    const auto bindingIt = protocolBindings.find(pb.key);
                    if (bindingIt != protocolBindings.end() && bindingIt->second)
                    {
                        const auto& binding = *bindingIt->second;
                        std::map<std::string, proto::Frame> rxGroups;
                        for (const auto& field : binding.fields)
                        {
                            if (field.valueType == RUI_VALUE_STRING)
                                continue;
                            const size_t dot = field.id.find('.');
                            const std::string group = dot == std::string::npos
                                ? std::string("fields") : field.id.substr(0, dot);
                            const std::string leaf = dot == std::string::npos
                                ? field.id : field.id.substr(dot + 1);
                            proto::Frame& frame = rxGroups[group];
                            if (frame.name.empty())
                            {
                                frame.name = group;
                                frame.dir = "RX";
                                frame.enabled = true;
                            }
                            proto::FieldRow row;
                            row.name = leaf;
                            row.source = proto::FieldSource::Writable;
                            row.visible = true;
                            row.unit = field.unit;
                            if (field.valueType == RUI_VALUE_BOOL)
                                row.scalar = proto::ScalarType::Bool;
                            else if (field.valueType == RUI_VALUE_I64)
                                row.scalar = proto::ScalarType::I32;
                            else
                                row.scalar = proto::ScalarType::F64;
                            frame.fields.push_back(std::move(row));
                        }
                        for (auto& kv : rxGroups)
                            cv.rxFrames.push_back(std::move(kv.second));

                        std::map<std::string, ProtocolSendConfig> sendGroups;
                        for (const auto& action : binding.actions)
                        {
                            const std::string group = action.kind ==
                                protocol_runtime::ActionKind::Command
                                ? std::string("commands") : std::string("messages");
                            ProtocolSendConfig& cfg = sendGroups[group];
                            if (cfg.fields.empty())
                                SetName(cfg.name, sizeof(cfg.name), group.c_str());
                            SendField sf;
                            sf.name = action.name.empty() ? action.id : action.name;
                            sf.field_path = pb.key + "." + action.id;
                            sf.encoding = DataEncoding::Float32;
                            cfg.fields.push_back(std::move(sf));
                        }
                        for (auto& kv : sendGroups)
                            cv.sends.push_back(std::move(kv.second));
                    }
                    comms.push_back(std::move(cv));
                }
                else
                {
                    addProtocol(fs::u8path(pb.file).stem().string(), (fs::u8path(m_Path).parent_path() / fs::u8path(pb.file)).string(), pb.frames, pb.rxFrames);
                }
                comms.back().rbtPath = FindWorkspaceRbt(fs::u8path(m_Path)).string();
                comms.back().protocolIndex = (int)pi;
            }
        }
        else
        {
            // 兼容：单协议（旧字段）
            const std::vector<proto::Frame>& txFrames =
                m_Bundle.frames.empty() ? std::vector<proto::Frame>{ m_Bundle.frame } : m_Bundle.frames;
            if (!txFrames.empty())
            addProtocol(m_Bundle.protocolKey.empty() ? fs::u8path(m_Path).stem().string() : m_Bundle.protocolKey, std::string(),
                txFrames, m_Bundle.rxFrames);
        }
        ng->SetComms(std::move(comms));
    }

    // ---- Shortcut 触发节点：窗口/面板开关 + 运行控制 ----
    {
        std::vector<ShortcutView> actions = {
            { (int)UiActionId::Explorer,      TR("Explorer"), "", TR("Windows / Panels") },
            { (int)UiActionId::Extensions,    TR("Extensions"), "", TR("Windows / Panels") },
            { (int)UiActionId::RobotStatus,   TR("Robot Status"), "", TR("Windows / Panels") },
            { (int)UiActionId::Windows,       TR("Window Panel"), "", TR("Windows / Panels") },
            { (int)UiActionId::Terminal,      TR("Terminal"), "", TR("Windows / Panels") },
            { (int)UiActionId::MonitorWallPanel,   TR("Monitor Wall"), "", TR("Windows / Panels") },
            { (int)UiActionId::Yaml,          TR("YAML"), "", TR("View / Layout") },
            { (int)UiActionId::Fullscreen,    TR("Maximize / Restore"), "", TR("View / Layout") },
            { (int)UiActionId::ResetLayout,   TR("Reset Layout"), "", TR("View / Layout") },
            { (int)UiActionId::NextCamera,    TR("Next Stream"), "", TR("View / Layout") },
            { (int)UiActionId::Simulate,      TR("Preview / Stop"), "", TR("Run / Connect") },
            { (int)UiActionId::Flow,          TR("Run / Stop Flow"), "", TR("Run / Connect") },
            { (int)UiActionId::ConnectAll,    TR("Connect All"), "", TR("Run / Connect") },
            { (int)UiActionId::EmergencyStop, TR("Emergency Stop"), "", TR("Run / Connect") },
            { (int)UiActionId::Save,          TR("Save Current File"), "", TR("Document") },
        };
        ng->SetShortcutActions(std::move(actions));
    }
}
void LogicEditorPanel::SetUiActionCb(std::function<void(int)> cb)
{
    if (m_Mgr)
        m_Mgr->SetUiActionCb(std::move(cb));
}
void LogicEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Logic (*.logic)|*.logic||", "logic");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    if (Save())
    {
        m_Status.Set(TR("Saved as ") + fs::u8path(picked).filename().string());
    }
    else
        m_Status.Set(TR("Save As failed"), true);
}
bool LogicEditorPanel::SaveNow()
{
    return Save();
}
bool LogicEditorPanel::IsDirty() const
{
    const LogicGraph* g = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    return m_Session.Dirty();
}
bool LogicEditorPanel::Save()
{
    LogicGraph* ng = m_Mgr->GetSelectedGraph();
    if (!ng)
        return false;
    // 直接写画布 YAML，避免“解析成 bundle 再序列化”两次 YAML 往返
    const std::string text = m_Mgr->GraphYamlSafe(*ng);
    if (text.empty())
    {
        WL_ERROR_TAG("GRAPH", "保存前序列化失败：空 YAML");
        return false;
    }
    // 记录“编辑器当前内容”，保存完成后 baseline 才能对齐，星号才会消失
    m_Session.Edited(text + "\n");
    const uint64_t gen = m_Session.Save(DocumentKind::Logic, text + "\n");
    if (gen == 0)
    {
        WL_ERROR_TAG("GRAPH", "保存失败：无法提交 {}", m_Path);
        return false;
    }
    filepanel::CancelAutoSaveFor(this);
    m_AutoSaveScheduled = false;
    // 图文件是自包含的：保存后不需要让宿主重载整个工作区。
    // 重载会重新走一遍 .rbt/面板装配，曾导致刚选的 Binding 被旧图状态覆盖。
    WL_TRACE_TAG("GRAPH", "submit '{}': {} 节点 / {} 连线",
        fs::u8path(m_Path).filename().string(),
        (int)ng->m_Nodes.size(), (int)ng->m_Links.size());
    return true;
}
void LogicEditorPanel::SaveAsync()
{
    filepanel::CancelAutoSaveFor(this);
    m_AutoSaveScheduled = false;
    LogicGraph* ng = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    if (!ng)
        return;
    std::string text = m_Mgr->GraphYamlSafe(*ng);
    if (text.empty())
        return;
    m_Session.Edited(text + "\n");
    const uint64_t gen = m_Session.Save(DocumentKind::Logic, text + "\n");
    if (gen != 0)
        WL_TRACE_TAG("GRAPH", "autosave submit: {}", fs::u8path(m_Path).filename().string());
}
void LogicEditorPanel::ReloadInputs()
{
    // 重新按当前 .rbt / .input 解析输入定义（字段来源规则只有一份：
    // project::LoadInputFields —— 固定类型用模板，custom 用文件里的自定义字段）
    if (m_Path.empty())
        return;
    const fs::path gp = fs::u8path(m_Path);
    const fs::path rbt = FindWorkspaceRbt(gp);
    if (rbt.empty())
    {
        m_Bundle.inputs.clear();
        BuildViews();
        return;
    }
    project::GraphBundle fresh;
    try
    {
        const YAML::Node root = YAML::LoadFile(rbt.string());
        const YAML::Node proj = root["project"] ? root["project"] : root;
        // 没有 inputs: 是合法状态，必须得到空集合；不能因为迭代 undefined 抛异常
        // 而保留上一次的旧输入。
        if (const YAML::Node ins = proj["inputs"]; ins && ins.IsSequence())
        {
            for (const auto& item : ins)
            {
                const std::string rel = item.as<std::string>();
                const fs::path padPath = rbt.parent_path() / rel;
                if (!fs::exists(padPath))
                    continue;
                std::string name, type, base;
                std::vector<project::InputField> fields;
                if (!project::LoadInputFields(padPath.string(), name, type, base, fields))
                    continue;
                project::InputBound ib;
                ib.file = padPath.string();
                ib.name = fs::u8path(rel).stem().string();   // 文件名即输入命名空间
                ib.inputType = type;
                ib.templateName = base;
                for (const auto& f : fields)
                    (f.analog ? ib.axes : ib.buttons).insert(f.key);
                WL_INFO_TAG("GRAPH", "输入 '{}': type={} base={} 字段 {}+{}",
                    ib.name, type, base, (int)ib.axes.size(), (int)ib.buttons.size());
                fresh.inputs.push_back(std::move(ib));
            }
        }
    }
    catch (const std::exception& e)
    {
        WL_WARN_TAG("GRAPH", "刷新输入定义失败: {}", e.what());
        m_Bundle.inputs.clear();
        BuildViews();
        return;
    }
    m_Bundle.inputs = std::move(fresh.inputs);
    BuildViews();
    WL_INFO_TAG("GRAPH", "输入定义已刷新：{} 份输入", (int)m_Bundle.inputs.size());
}
void LogicEditorPanel::ReloadInput(const std::string& inputName)
{
    if (m_Path.empty())
        return;
    for (auto& ib : m_Bundle.inputs)
    {
        if (ib.name != inputName && fs::u8path(ib.file).stem().string() != inputName)
            continue;
        std::string name, type, base;
        std::vector<project::InputField> fields;
        if (project::LoadInputFields(ib.file, name, type, base, fields))
        {
            ib.inputType = type;
            ib.templateName = base;
            ib.axes.clear();
            ib.buttons.clear();
            for (const auto& f : fields)
                (f.analog ? ib.axes : ib.buttons).insert(f.key);
        }
        BuildViews();
        WL_INFO_TAG("GRAPH", "输入增量刷新: {}", inputName);
        return;
    }
    ReloadInputs();
}
void LogicEditorPanel::FeedFields(const std::map<std::string, float>& fields)
{
    LogicGraph* ng = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    if (!ng)
        return;
    std::map<std::string, float> merged = fields;
    // 协议遥测值进入图的求值键，用于变化触发；Inputs 页只显示物理输入字段，
    // 协议遥测在 Telemetry 页通过 RX Source 使用。
    for (const auto& pb : m_Bundle.protocols)
    {
        if (pb.type.empty() || pb.type == "raw")
            continue;
        std::string path = pb.sourcePath;
        if (path.empty() && !pb.file.empty())
            path = (fs::u8path(m_Path).parent_path() / fs::u8path(pb.file)).string();
        if (path.empty())
            continue;
        const auto values = protocol_runtime::Manager::Get().Values(path);
        for (const auto& kv : values)
            merged[pb.key + "." + kv.first] = (float)kv.second;
    }
    ng->SetKeyValues(merged);
}void LogicEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    {
        const std::string ps = ProtocolsStamp();
        if (m_ProtocolsStamp.empty())
            m_ProtocolsStamp = ps;
        else if (ps != m_ProtocolsStamp)
        {
            m_ProtocolsStamp = ps;
            WL_INFO_TAG("GRAPH", "协议文件变化，重新加载绑定");
            Load();
            if (!m_Open)
                return;
        }
    }
    if (!m_Open)
        return;
    const fs::path p = fs::u8path(m_Path);
    LogicGraph* ng = m_Mgr->GetSelectedGraph();
    const bool dirty = m_Session.Dirty();
    char title[512];
    std::snprintf(title, sizeof(title), "%s%s###graphfile:%s",
        dirty ? "* " : "", p.filename().string().c_str(), m_Path.c_str());
    if (m_DockFrames > 0)
    {
        --m_DockFrames;
        if (ImGuiContext* ctx = ImGui::GetCurrentContext())
            if (ctx->CurrentWindow)
                ImGui::SetNextWindowDockID(ImGui::GetID("MyDockspace"), ImGuiCond_Always);
    }
    else
    {
        ImGui::SetNextWindowSize(ImVec2(1280, 780), ImGuiCond_FirstUseEver);
    }
    m_Focus.Apply();
    if (!ImGui::Begin(title, &m_Open))
    {
        ImGui::End();
        if (!m_Open)
        {
            filepanel::Forget(this);
            WL_INFO_TAG("GRAPH", "面板关闭（保留对象，可再次打开）: {}", m_Path);
        }
        return;
    }
    // 统一的保存契约：获得焦点即登记，Ctrl+S 存的就是这张图
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        filepanel::MarkFocused(this);
    // 工作区清单/输入文件变化：统一在这里刷新一次，避免打开的 logic 长期显示已删除的字段
    if (ImGui::GetTime() >= m_InputsCheckAt)
    {
        m_InputsCheckAt = (float)ImGui::GetTime() + 0.5f;
        const std::string stamp = InputsStamp();
        if (stamp != m_InputsStamp)
        {
            m_InputsStamp = stamp;
            ReloadInputs();
        }
    }
    // 顶部一行：路径 + YAML 开关（旧文件窗口的样子，不放保存/重新加载）
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    // 免得画布被挤小、缩放/拖动不灵。
    ImGui::PushID("graphs_editor");
    const bool split = m_ShowYaml;
    // 旧编辑器的三栏（左 200 / 画布 / 右 200）按固定宽度算，窗口太宽时右栏会被挤出屏幕；
    // 这里给编辑器一个上限宽度，保证三栏都在。
    float editorW = split ? avail.x - yamlW - 8.0f : avail.x;
    if (editorW > 1200.0f) editorW = 1200.0f;
    // 不套子窗口（旧软件就是这样直接画的），否则滚轮/缩放在嵌套子窗口里失效
    if (split)
        ImGui::BeginChild("##visual", ImVec2(editorW, 0), true);
    // 旧编辑器本体（含左 Input Keys / 右 Output Fields / 画布 / Play-Stop）
    m_Mgr->SetClipboardPath(m_Path);
    LogicGraph* dragGraph = m_Mgr->GetSelectedGraph();
    if (dragGraph && !m_MoveCapture && ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        m_Mgr->BeginMoveCapture();
        m_MoveCapture = true;
    }
    m_Mgr->DrawContent();
    nodecanvas::HandleCommonShortcuts(*m_Mgr,
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows),
        ImGui::GetIO().WantTextInput);
    if (dragGraph && m_MoveCapture && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        m_MoveCapture = false;
        m_Mgr->EndMoveCapture();   // 坐标写回数据；撤销由 TickEditScope 的快照负责
    }
    // 连续编辑按交互边界成事务；离散操作在画布/编辑器内 Transact
    const bool interacting = ImGui::IsAnyItemActive() ||
        ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseDown(ImGuiMouseButton_Right);
    m_Mgr->TickEditScope(interacting);

    // 脏了就调度一次自动保存
    if (m_Session.Dirty() && !m_AutoSaveScheduled && !m_Session.Saving())
    {
        m_AutoSaveScheduled = true;
        filepanel::ScheduleAutoSaveFor(this, [this]() {
            m_AutoSaveScheduled = false;
            SaveAsync();
            return true;
        });
    }
    {
        bool ok = false;
        std::string err;
        if (m_Session.Poll(ok, err))
        {
            if (ok)
                m_Status.Clear();
            else
                m_Status.Set(TR("Save failed: ") + err, true);
        }
    }
    if (split)
        ImGui::EndChild();   // ##visual
    ImGui::PopID();
    // 点 X 关窗时补一次保存，避免关掉就丢改动
    if (!m_Open)
        if (m_Session.Dirty())
            Save();
    if (m_ShowYaml)
    // 用 data-only 序列化：GetGraphYaml() 内部会调 ed::GetNodePosition，
    // 而这里已经不在 node editor 上下文里（会空指针崩溃）
        filewin::DrawYamlPane(m_Path, m_Mgr->GetSelectedGraph() ? m_Mgr->GetSelectedGraph()->GetGraphDataYaml()
            : std::string());
    // 外部修改检测（别的程序改了它）
    if (m_Session.ExternalChanged())
    {
        if (!IsDirty())
        {
            if (Load())
            {
                m_Status.Set(TR("File changed on disk, reloaded"));
            }
        }
        else
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
    }
    ImGui::End();
}
// ---------------------------------------------------------------------------
// 撤销 / 重做（YAML 快照）
// ---------------------------------------------------------------------------
void LogicEditorPanel::ToggleSimulate()
{
    if (m_Mgr)
        if (LogicGraph* g = m_Mgr->GetSelectedGraph())
            g->ToggleRunning();
}
bool LogicEditorPanel::IsSimulating() const
{
    if (!m_Mgr)
        return false;
    LogicGraph* g = m_Mgr->GetSelectedGraph();
    return g && g->IsRunning();
}
void LogicEditorPanel::SetDrivePreview(bool on)
{
    const std::string name = m_Bundle.name;
    if (name.empty())
        return;
    if (on)
    {
        if (!drive::IsRunningNamed(name))
            drive::StartNamed(name, m_Bundle, std::string(), true);
    }
    else if (drive::IsPreviewNamed(name))
    {
        drive::StopNamed(name);
    }
}
void LogicEditorPanel::Undo()
{
    LogicGraph* g = m_Mgr->GetSelectedGraph();
    if (!g)
        return;
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(std::string(), snap, command))
        return;
    if (!command && !snap.empty())
        m_Mgr->LoadGraphYaml(*g, snap);
    m_Session.MarkDirty();
}
void LogicEditorPanel::Redo()
{
    LogicGraph* g = m_Mgr->GetSelectedGraph();
    if (!g)
        return;
    std::string snap;
    bool command = false;
    if (!m_Session.Redo(std::string(), snap, command))
        return;
    if (!command && !snap.empty())
        m_Mgr->LoadGraphYaml(*g, snap);
    m_Session.MarkDirty();
}

// 撤销/重做恢复快照后标记脏（保存由自动保存统一调度）
void LogicEditorPanel::OnGraphStateRestored(const std::string& /*state*/)
{
    m_Session.MarkDirty();
}
