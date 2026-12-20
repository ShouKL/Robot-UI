// ============================================================================
// File   : Robot-UI/src/ui/editors/LogicEditor.cpp
// Module : UI / Editors
// Brief  : 实现控制逻辑图编辑器面板的加载保存、工作区输入/协议视图构建及撤销重做
// Details:
//   - FindWorkspaceRbt 与 LoadSiblingProtocol 定位 .rbt 工程并加载关联输入和协议模型
//   - BuildViews 汇总协议收发帧、输入字段与快捷键视图，并配合 ReloadInputs 动态刷新
//   - 代理 m_Mgr（LogicGraphEditor）执行序列化保存、实时字段注入及 Undo/Redo 恢复
// ============================================================================
#include "ui/editors/LogicEditor.h"
#include "platform/FileService.h"
#include "document/Command.h"
#include "ui/canvas/NodeCanvasCommands.h"
#include "platform/SaveService.h"
#include "runtime/comm/DriveRuntime.h"
#include "runtime/comm/ProtocolRuntime.h"
#include "document/EditorRegistry.h"
#include "model/InputModel.h"
#include "ui/common/YamlPreviewView.h"
#include "ui/common/Style.h"
#include "ui/editors/LogicGraphCanvas.h"
#include "Walnut/Core/Log.h"
#include <yaml-cpp/yaml.h>
#include <map>
#include <tuple>
namespace ed = ax::NodeEditor;

#include <cstdio>
#include <filesystem>
#include <fstream>
namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// 内部辅助函数
// ----------------------------------------------------------------------------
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
    // 沿逻辑图父目录向上查找并校验匹配的 .rbt 工作区清单
    fs::path FindWorkspaceRbt(const fs::path& graphPath)
    {
        for (fs::path dir = graphPath.parent_path(); !dir.empty(); dir = dir.parent_path())
        {
            const fs::path candidate = dir / fs::u8path(FileService::PathToUtf8(dir.filename()) + ".rbt");
            std::error_code ec;
            if (fs::is_regular_file(candidate, ec))
            {
                try
                {
                    const YAML::Node pj = YAML::Load(FileService::ReadTextOrThrow(candidate))["project"];
                    // 兼容读取 logic 与旧版 graph 字段以匹配工作区主图
                    const YAML::Node g0n = pj ? (pj["logic"] ? pj["logic"] : pj["graph"]) : YAML::Node();
                    if (g0n && fs::u8path(g0n.as<std::string>()).stem() == graphPath.stem())
                        return candidate;
                }
                catch (const std::exception& e)
                {
                    WL_WARN_TAG("GRAPH", "Skip unreadable workspace {}: {}",
                        FileService::PathToUtf8(candidate), e.what());
                }
            }
            if (dir == dir.root_path())
                break;
        }
        return {};
    }
    // 加载同级协议文件并将链路与帧定义同步到 GraphBundle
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
            const YAML::Node root = YAML::Load(FileService::ReadTextOrThrow(path));
            if (const YAML::Node t = root["type"]; t && t.IsScalar())
            {
                const std::string type = t.as<std::string>();
                if (!type.empty())
                    b.protocolType = type;
            }
        }
        catch (const std::exception& e)
        {
            WL_WARN_TAG("GRAPH", "Read sibling protocol type failed {}: {}", path, e.what());
        }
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
        // 无显式 TX 帧时回退取首帧作为默认主帧元数据来源
        if (!tx && !pm.Frames().empty())
            tx = &pm.Frames().front();
        b.protocolKey = FileService::PathToUtf8(fs::u8path(path).stem());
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
            b.frame = *tx;
        b.frame.name = b.protocolName;
        b.frame.dir = "TX";
        b.rows = (int)b.frame.fields.size();
        b.bytes = proto::Model::FrameSize(b.frame);
        // 非 raw 协议不使用单一帧定义，重置默认帧及行列字节统计
        if (b.protocolType != "raw")
        {
            b.frame = proto::Frame{};
            b.protocolName = b.protocolKey;
            b.rows = 0;
            b.bytes = 0;
        }
    }
}

// ----------------------------------------------------------------------------
// 面板生命周期与文件加载
// ----------------------------------------------------------------------------
// 初始化 LogicGraphEditor 并将撤销重做与脏状态接入会话
LogicEditorPanel::LogicEditorPanel()
{
    m_Mgr = std::make_unique<LogicGraphEditor>();
    m_Mgr->SetOnStateRestored([this](const std::string& state) { OnGraphStateRestored(state); });
    auto pushHistory = [this](std::unique_ptr<ICommand> command) {
        m_Mgr->NotifyHistoryPushed();
        m_Session.PushCommand(std::move(command));
        m_Session.MarkDirty();
    };
    m_Mgr->SetCommandSink(pushHistory);
    m_Mgr->SetHistorySink(pushHistory);
}
// 注销文件面板监听与自动保存回调后再销毁图编辑器
LogicEditorPanel::~LogicEditorPanel()
{
    filepanel::Forget(this);
    filepanel::CancelAutoSaveFor(this);
    m_Mgr.reset();
}
// 绑定文件路径与编辑会话，请求停靠并加载图数据
void LogicEditorPanel::Open(const std::string& path)
{
    m_Path = path;
    m_Session.Open(path);
    m_Window.RequestDock();
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    if (Load())
        m_Open = true;
}
// 加载逻辑图文件与关联工作区输入协议，重建编辑器视图
bool LogicEditorPanel::Load()
{
    if (m_Path.empty())
        return false;
    std::vector<std::string> errors;
    if (!project::LoadGraphFile(m_Path, m_Bundle, errors))
    {
        for (const auto& e : errors)
            WL_ERROR_TAG("GRAPH", "{}: {}", m_Path, e);
        // 仅在未解析出任何节点时中止加载，允许部分错误降级打开
        if (m_Bundle.nodes.empty())
            return false;
    }
    for (const auto& e : errors)
        WL_WARN_TAG("GRAPH", "{}: {}", m_Path, e);
    m_Bundle.inputs.clear();
    m_Bundle.protocols.clear();
    {
        const fs::path graphPath = fs::u8path(m_Path);
        const fs::path rbt = FindWorkspaceRbt(graphPath);
        if (!rbt.empty())
        {
            try
            {
                const fs::path dir = rbt.parent_path();
                const YAML::Node pj = YAML::Load(FileService::ReadTextOrThrow(rbt))["project"];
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
                            ib.name = FileService::PathToUtf8(fs::u8path(rel).stem());
                            std::string type = "xbox";
                            try
                            {
                                const YAML::Node gp = YAML::Load(FileService::ReadTextOrThrow(dir / fs::u8path(rel)));
                                const YAML::Node g = gp["input"] ? gp["input"] : (gp["gamepad"] ? gp["gamepad"] : gp);
                                const std::string oldInputName = g["name"] ? g["name"].as<std::string>() : std::string();
                                // 输入设备改名后同步迁移节点 keyName 前缀以保持引用有效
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
                            catch (const std::exception& e)
                            {
                                WL_WARN_TAG("GRAPH", "Input parse failed {}: {}", rel, e.what());
                            }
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
                            // 配置协议路径缺失且目录内仅有单一 .protocol 文件时自动回退
                            if (!fs::exists(dir / fs::u8path(relFile)))
                            {
                                std::vector<std::string> found;
                                for (const auto& e : fs::directory_iterator(dir))
                                    if (e.is_regular_file() && e.path().extension() == ".protocol")
                                        found.push_back(FileService::PathToUtf8(e.path().filename()));
                                if (found.size() == 1)
                                    relFile = found.front();
                            }
                            project::GraphBundle tmp;
                            const std::string protoUtf8 = FileService::PathToUtf8(dir / fs::u8path(relFile));
                            LoadSiblingProtocol(protoUtf8, tmp);
                            project::ProtocolBound pb;
                            pb.file = relFile;
                            pb.sourcePath = protoUtf8;
                            pb.type = tmp.protocolType;
                            pb.key = FileService::PathToUtf8(fs::u8path(relFile).stem());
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
                    // 将 raw 协议自定义输出节点的长路径目标规范化为帧.字段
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
            catch (const std::exception& e)
            {
                WL_WARN_TAG("GRAPH", "Workspace manifest load failed {}: {}",
                    FileService::PathToUtf8(rbt), e.what());
            }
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
    SetName(ng->name, sizeof(ng->name), FileService::PathToUtf8(fs::u8path(m_Path).stem()));
    {
        std::vector<int> refs;
        for (int ci = 0; ci < (int)m_Bundle.protocols.size(); ++ci)
            refs.push_back(ci);
        ng->SetCommRefs(refs);
    }
    // 加载完成后同步会话基线与输入协议时间戳以便检测外部变更
    m_Session.Loaded(m_Mgr->GraphYamlSafe(*ng));
    m_ProtocolsStamp = ProtocolsStamp();
    m_InputsStamp = InputsStamp();
    WL_INFO_TAG("GRAPH", "编辑器打开 '{}': {} 节点 / {} 连线 / {} 全局变量",
        FileService::PathToUtf8(fs::u8path(m_Path).filename()),
        (int)m_Bundle.nodes.size(), (int)m_Bundle.links.size(), (int)m_Bundle.globals.size());
    return true;
}

// ----------------------------------------------------------------------------
// 外部资源变更指纹与视图同步
// ----------------------------------------------------------------------------
// 汇总 .rbt 及各输入配置文件的修改时间与大小生成变更指纹
std::string LogicEditorPanel::InputsStamp() const
{
    const fs::path rbt = FindWorkspaceRbt(fs::u8path(m_Path));
    if (rbt.empty())
        return "no-rbt";
    std::error_code ec;
    std::string s = "rbt:" + FileService::PathToUtf8(rbt);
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

// 汇总 .rbt 及各关联协议文件的类型与修改时间生成变更指纹
std::string LogicEditorPanel::ProtocolsStamp() const
{
    const fs::path rbt = FindWorkspaceRbt(fs::u8path(m_Path));
    if (rbt.empty())
        return "no-rbt";
    std::error_code ec;
    std::string s = FileService::PathToUtf8(rbt);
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

// 根据当前 Bundle 配置宿主协议绑定、输入按键集合并迁移节点键名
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
        return FileService::PathToUtf8(fs::u8path(m_Path).parent_path() / fs::u8path(pb.file));
    };
    std::map<std::string, std::shared_ptr<protocol_runtime::Binding>> protocolBindings;
    // 跳过 raw 协议，仅将宿主类型协议注册到 protocol_runtime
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
        // 仅注入输入设备键位并按其裁剪无效历史键值
        ng->SetPadKeys(keys, analog);
        ng->PruneKeyValues(std::set<std::string>(keys.begin(), keys.end()));
    }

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
        // 仅存在单一输入设备时，将无设备前缀的旧节点键名自动补全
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

    {
        // ----------------------------------------------------------------------------
        // 构建通信协议视图
        // ----------------------------------------------------------------------------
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
                    sf.field_path = frameName + "." + f.name;
                    sf.encoding = ToEncoding(f.scalar);
                    sf.spec = f;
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
                            // 跳过字符串字段，仅将数值与布尔字段按点号路径分组映射为 RX 帧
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
                        // 将运行期协议动作按指令或消息分组，并统一以 Float32 编码生成发送字段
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
                    addProtocol(FileService::PathToUtf8(fs::u8path(pb.file).stem()),
                        FileService::PathToUtf8(fs::u8path(m_Path).parent_path() / fs::u8path(pb.file)),
                        pb.frames, pb.rxFrames);
                }
                comms.back().rbtPath = FileService::PathToUtf8(FindWorkspaceRbt(fs::u8path(m_Path)));
                comms.back().protocolIndex = (int)pi;
            }
        }
        // 兼容无多协议列表的旧版工程束，回退采用单协议配置构建通信视图
        else
        {
            const std::vector<proto::Frame>& txFrames =
                m_Bundle.frames.empty() ? std::vector<proto::Frame>{ m_Bundle.frame } : m_Bundle.frames;
            if (!txFrames.empty())
            addProtocol(m_Bundle.protocolKey.empty() ? FileService::PathToUtf8(fs::u8path(m_Path).stem()) : m_Bundle.protocolKey, std::string(),
                txFrames, m_Bundle.rxFrames);
        }
        ng->SetComms(std::move(comms));
    }

    {
        // ----------------------------------------------------------------------------
        // 注册画布快捷操作视图
        // ----------------------------------------------------------------------------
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

// ----------------------------------------------------------------------------
// 文档保存与自动保存
// ----------------------------------------------------------------------------
// 选择新保存路径并切换文档会话后执行保存，同时更新状态栏提示
void LogicEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Logic (*.logic)|*.logic||", "logic");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    if (Save())
    {
        m_Status.Set(TR("Saved as ") + FileService::PathToUtf8(fs::u8path(picked).filename()));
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
    return m_Session.Dirty();
}
// 将选中逻辑图序列化为 YAML 并提交会话保存，成功后清除自动保存调度
bool LogicEditorPanel::Save()
{
    LogicGraph* ng = m_Mgr->GetSelectedGraph();
    if (!ng)
        return false;
    const std::string text = m_Mgr->GraphYamlSafe(*ng);
    if (text.empty())
    {
        WL_ERROR_TAG("GRAPH", "保存前序列化失败：空 YAML");
        return false;
    }
    // 先同步会话编辑缓冲再执行持久化提交，并在 YAML 文本末尾补全换行符
    m_Session.Edited(text + "\n");
    const uint64_t gen = m_Session.Save(DocumentKind::Logic, text + "\n");
    if (gen == 0)
    {
        WL_ERROR_TAG("GRAPH", "保存失败：无法提交 {}", m_Path);
        return false;
    }
    filepanel::CancelAutoSaveFor(this);
    m_AutoSaveScheduled = false;
    WL_TRACE_TAG("GRAPH", "submit '{}': {} 节点 / {} 连线",
        FileService::PathToUtf8(fs::u8path(m_Path).filename()),
        (int)ng->m_Nodes.size(), (int)ng->m_Links.size());
    return true;
}
// 取消待触发的自动保存任务并将当前逻辑图 YAML 提交至文档会话保存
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
        WL_TRACE_TAG("GRAPH", "autosave submit: {}", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
}

// ----------------------------------------------------------------------------
// 输入配置重载与实时字段注入
// ----------------------------------------------------------------------------
// 查找工作区 RBT 文件并全量重新解析输入设备字段定义，随后重建视图
void LogicEditorPanel::ReloadInputs()
{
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
        const YAML::Node root = YAML::Load(FileService::ReadTextOrThrow(rbt));
        const YAML::Node proj = root["project"] ? root["project"] : root;
        if (const YAML::Node ins = proj["inputs"]; ins && ins.IsSequence())
        {
            for (const auto& item : ins)
            {
                const std::string rel = item.as<std::string>();
                const fs::path padPath = rbt.parent_path() / fs::u8path(rel);
                if (!fs::exists(padPath))
                    continue;
                const std::string padPathUtf8 = FileService::PathToUtf8(padPath);
                std::string name, type, base;
                std::vector<project::InputField> fields;
                if (!project::LoadInputFields(padPathUtf8, name, type, base, fields))
                    continue;
                project::InputBound ib;
                ib.file = padPathUtf8;
                ib.name = FileService::PathToUtf8(fs::u8path(rel).stem());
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
    // 解析 RBT 或输入配置异常时清空输入列表并重建视图，防止残留旧绑定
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
// 按名称或文件名主干增量刷新单个输入字段，未命中时回退至全量重载
void LogicEditorPanel::ReloadInput(const std::string& inputName)
{
    if (m_Path.empty())
        return;
    for (auto& ib : m_Bundle.inputs)
    {
        if (ib.name != inputName && FileService::PathToUtf8(fs::u8path(ib.file).stem()) != inputName)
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
// 合并外部传入字段与非 raw 运行期协议实时值并推送至选中逻辑图
void LogicEditorPanel::FeedFields(const std::map<std::string, float>& fields)
{
    LogicGraph* ng = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    if (!ng)
        return;
    std::map<std::string, float> merged = fields;
    for (const auto& pb : m_Bundle.protocols)
    {
        // 跳过空类型与 raw 协议，仅从运行期协议管理器拉取字段并按协议键前缀合并
        if (pb.type.empty() || pb.type == "raw")
            continue;
        std::string path = pb.sourcePath;
        if (path.empty() && !pb.file.empty())
            path = FileService::PathToUtf8(fs::u8path(m_Path).parent_path() / fs::u8path(pb.file));
        if (path.empty())
            continue;
        const auto values = protocol_runtime::Manager::Get().Values(path);
        for (const auto& kv : values)
            merged[pb.key + "." + kv.first] = (float)kv.second;
    }
    ng->SetKeyValues(merged);

// ----------------------------------------------------------------------------
// 面板绘制与帧级同步
// ----------------------------------------------------------------------------
// 绘制逻辑图主编辑窗口，处理协议与输入热重载、画布交互、自动保存及 YAML 分栏
}void LogicEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    {
        const std::string ps = ProtocolsStamp();
        // 首次记录协议签名，后续帧检测到签名变化时立即重载并在关闭时提前退出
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
    const fs::path p = fs::u8path(m_Path);
    const bool dirty = m_Session.Dirty();
    char title[512];
    // 使用 ###graphfile 固定 ImGui 窗口标识，避免脏标记变化导致窗口布局丢失
    std::snprintf(title, sizeof(title), "%s%s###graphfile:%s",
        dirty ? "* " : "", FileService::PathToUtf8(p.filename()).c_str(), m_Path.c_str());
    // BeginDocumentWindow 返回 false 时仍需调用 ImGui::End 保持窗口栈配对
    if (!filepanel::BeginDocumentWindow(this, title, &m_Open, m_Window, ImVec2(1280, 780)))
    {
        ImGui::End();
        if (!m_Open)
        {
            filepanel::Forget(this);
            WL_INFO_TAG("GRAPH", "面板关闭（保留对象，可再次打开）: {}", m_Path);
        }
        return;
    }
    // 按 0.5 秒周期节流检查输入配置签名，避免每帧重复计算与重载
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
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::PushID("graphs_editor");
    const bool split = m_ShowYaml;
    float editorW = split ? avail.x - yamlW - 8.0f : avail.x;
    if (editorW > 1200.0f) editorW = 1200.0f;
    if (split)
        ImGui::BeginChild("##visual", ImVec2(editorW, 0), true);
    m_Mgr->SetClipboardPath(m_Path);
    LogicGraph* dragGraph = m_Mgr->GetSelectedGraph();
    // 右键按住期间开启画布移动捕获并在松开右键后成对结束捕获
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
        m_Mgr->EndMoveCapture();
    }
    const bool interacting = ImGui::IsAnyItemActive() ||
        ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseDown(ImGuiMouseButton_Right);
    m_Mgr->TickEditScope(interacting);

    // 仅在文档脏且无已调度或正在进行的保存任务时挂载自动保存回调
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
        ImGui::EndChild();
    ImGui::PopID();
    // 用户关闭面板且尚有未保存修改时在销毁帧前同步落盘
    if (!m_Open)
        if (m_Session.Dirty())
            Save();
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, m_Mgr->GetSelectedGraph() ? m_Mgr->GetSelectedGraph()->GetGraphDataYaml()
            : std::string());
    // 检测到磁盘外部修改时若本地干净则自动重载，否则保留本地编辑并告警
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

// ----------------------------------------------------------------------------
// 仿真控制、撤销重做与图统计
// ----------------------------------------------------------------------------
// 切换当前选中逻辑图的运行仿真开关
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
// 按工程名开启或停止逻辑图对应的驱动预览实例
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
    // 关闭时仅停止处于预览状态的同名驱动，避免误停正式运行实例
    else if (drive::IsPreviewNamed(name))
    {
        drive::StopNamed(name);
    }
}
// 执行一步会话撤销并在非命令式操作时按 YAML 快照重建图后标脏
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
// 执行一步会话重做并在非命令式操作时按 YAML 快照重建图后标脏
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

// 画布状态恢复回调，将文档会话重新标记为有未保存修改
void LogicEditorPanel::OnGraphStateRestored(const std::string&  )
{
    m_Session.MarkDirty();
}

int LogicEditorPanel::NodeCount() const
{
    LogicGraph* g = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    return g ? (int)g->m_Nodes.size() : 0;
}

int LogicEditorPanel::LinkCount() const
{
    LogicGraph* g = m_Mgr ? m_Mgr->GetSelectedGraph() : nullptr;
    return g ? (int)g->m_Links.size() : 0;
}
