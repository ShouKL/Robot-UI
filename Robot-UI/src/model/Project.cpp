// ==========================================================================
// Project.cpp — 工程清单与链路加载（.rbt / .logic / .protocol / .input / .stream）
// ==========================================================================
#include "Project.h"
#include "Protocol.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cstdio>
namespace project
{
    namespace fs = std::filesystem;
    namespace
    {
        std::string Join(const std::string& dir, const std::string& rel)
        {
            return (fs::u8path(dir) / fs::u8path(rel)).string();
        }
        // R1：.graph → .logic。旧 .rbt 的 graph: 键、旧 .graph 文件都还能读；
        // 若声明的文件不存在，按同 stem 的另一后缀再找一次，旧工程（文件已改名）仍能打开。
        std::string ResolveLogicRel(const std::string& dir, const std::string& rel)
        {
            if (rel.empty())
                return {};
            std::error_code ec;
            if (fs::is_regular_file(fs::u8path(dir) / fs::u8path(rel), ec))
                return rel;
            std::string alt = rel;
            const size_t n = alt.size();
            if (n > 6 && alt.compare(n - 6, 6, ".graph") == 0)
                alt.replace(n - 6, 6, ".logic");
            else if (n > 6 && alt.compare(n - 6, 6, ".logic") == 0)
                alt.replace(n - 6, 6, ".graph");
            else
                return {};
            if (fs::is_regular_file(fs::u8path(dir) / fs::u8path(alt), ec))
                return alt;
            return {};
        }
        // ----------------------------------------------------------------------------
        // 图数据的解析/输出（与旧编辑器字段一一对应）
        // ----------------------------------------------------------------------------
        void ParseNodes(const YAML::Node& seq, std::vector<NodeDef>& out)
        {
            if (!seq || !seq.IsSequence())
                return;
            for (const auto& n : seq)
            {
                NodeDef d;
                d.id = n["id"] ? n["id"].as<int>() : 0;
                d.type = n["type"] ? n["type"].as<int>() : (int)kNodeConstValue;
                d.value = n["value"] ? n["value"].as<double>() : 0.0;
                d.keyName = n["key_name"] ? n["key_name"].as<std::string>() : std::string();
                d.opMode = n["op_mode"] ? n["op_mode"].as<int>() : 0;
                d.outputTarget = n["output_target"] ? n["output_target"].as<std::string>() : std::string();
                d.commIndex = n["comm_index"] ? n["comm_index"].as<int>() : 0;
                d.globalVarId = n["global_var_id"] ? n["global_var_id"].as<int>() : -1;
                d.shortcutAction = n["shortcut_action"] ? n["shortcut_action"].as<int>() : -1;
                d.shortcutSendIndex = n["shortcut_send_index"] ? n["shortcut_send_index"].as<int>() : -1;
                d.shortcutProtocol = n["shortcut_protocol"] ? n["shortcut_protocol"].as<std::string>() : std::string();
                d.shortcutFrame = n["shortcut_frame"] ? n["shortcut_frame"].as<std::string>() : std::string();
                d.shortcutSendMode = n["shortcut_send_mode"] ? n["shortcut_send_mode"].as<int>() : 0;
                if (const YAML::Node p = n["param"]; p && p.IsSequence())
                    for (const auto& x : p) d.param.push_back(x.as<double>());
                if (const YAML::Node m = n["mode_labels"]; m && m.IsSequence())
                    for (const auto& x : m) d.modeLabels.push_back(x.as<std::string>());
                if (const YAML::Node s = n["state_f"]; s && s.IsSequence())
                    for (const auto& x : s) d.stateF.push_back(x.as<double>());
                if (const YAML::Node t = n["input_types"]; t && t.IsSequence())
                    for (const auto& x : t) d.inputTypes.push_back(x.as<int>());
                if (const YAML::Node t = n["output_types"]; t && t.IsSequence())
                    for (const auto& x : t) d.outputTypes.push_back(x.as<int>());
                d.posX = n["pos_x"] ? n["pos_x"].as<float>() : 0.0f;
                d.posY = n["pos_y"] ? n["pos_y"].as<float>() : 0.0f;
                out.push_back(std::move(d));
            }
        }
        void ParseLinks(const YAML::Node& seq, std::vector<LinkDef>& out)
        {
            if (!seq || !seq.IsSequence())
                return;
            for (const auto& l : seq)
            {
                LinkDef d;
                d.id = l["id"] ? l["id"].as<int>() : 0;
                d.fromNode = l["from_node"] ? l["from_node"].as<int>() : 0;
                d.fromPin = l["from_pin"] ? l["from_pin"].as<int>() : 0;
                d.toNode = l["to_node"] ? l["to_node"].as<int>() : 0;
                d.toPin = l["to_pin"] ? l["to_pin"].as<int>() : 0;
                out.push_back(d);
            }
        }
        void ParseGlobals(const YAML::Node& seq, std::vector<GlobalVarDef>& out)
        {
            if (!seq || !seq.IsSequence())
                return;
            for (const auto& g : seq)
            {
                GlobalVarDef d;
                d.id = g["id"] ? g["id"].as<int>() : 0;
                d.name = g["name"] ? g["name"].as<std::string>() : std::string();
                d.value = g["value"] ? g["value"].as<double>() : 0.0;
                d.type = g["type"] ? g["type"].as<int>() : 0;
                d.visible = g["visible"] ? g["visible"].as<bool>() : false;
                if (const YAML::Node e = g["enum_labels"]; e && e.IsSequence())
                    for (const auto& x : e) d.enumLabels.push_back(x.as<std::string>());
                out.push_back(std::move(d));
            }
        }
    } // namespace


    bool Model::Load(const std::string& rbtPath)
    {
        m_Errors.clear();
        m_Graphs.clear();
        m_Streams.clear();
        YAML::Node root;
        try
        {
            root = YAML::LoadFile(rbtPath);
        }
        catch (const std::exception& e)
        {
            m_Errors.push_back(std::string("读取失败: ") + e.what());
            return false;
        }
        const YAML::Node p = root["project"] ? root["project"] : root;
        if (!p || !p.IsMap())
        {
            m_Errors.push_back("文件里没有 project 段");
            return false;
        }
        const int format = p["format"] ? p["format"].as<int>() : 0;
        m_Name = p["name"] ? p["name"].as<std::string>() : fs::u8path(rbtPath).stem().string();
        m_Dir = fs::u8path(rbtPath).parent_path().string();
        if (const YAML::Node ss = p["streams"]; ss && ss.IsSequence())
        {
            for (const auto& s : ss)
            {
                StreamEntry e;
                e.streamFile = s.as<std::string>();
                e.name = fs::u8path(e.streamFile).stem().string();
                if (e.streamFile.empty())
                    m_Errors.push_back("streams 里有空条目");
                else
                    m_Streams.push_back(std::move(e));
            }
        }
        // ---- format 5：logic（旧键 graph: 兼容）/ protocols / inputs / streams ----
        const YAML::Node logicNode = p["logic"] ? p["logic"] : p["graph"];
        if (logicNode || p["protocols"] || p["inputs"] || p["gamepad"])
        {
            GraphEntry e;
            e.name = m_Name;
            if (const YAML::Node ps = p["protocols"]; ps && ps.IsSequence())
                for (const auto& one : ps)
                {
                    const std::string rel = one.as<std::string>();
                    if (std::find(e.files.protocols.begin(), e.files.protocols.end(), rel)
                        == e.files.protocols.end())
                        e.files.protocols.push_back(rel);
                }
            if (const YAML::Node is = p["inputs"]; is && is.IsSequence())
                for (const auto& one : is)
                {
                    const std::string rel = one.as<std::string>();
                    if (std::find(e.files.inputs.begin(), e.files.inputs.end(), rel)
                        == e.files.inputs.end())
                        e.files.inputs.push_back(rel);
                }
            if (e.files.inputs.empty() && p["gamepad"])
                e.files.inputs.push_back(p["gamepad"].as<std::string>());

            if (!e.files.protocols.empty())
                e.files.protocol = e.files.protocols.front();
            else
                e.files.protocol.clear();

            if (logicNode && logicNode.IsScalar())
                e.files.graph = logicNode.as<std::string>();
            if (e.files.graph.empty())
                m_Errors.push_back("缺少 logic:（工作区必须声明逻辑图文件；旧键 graph: 仍可读）");
            else
            {
                // 旧工程可能还写着 X.graph 而磁盘上已经是 X.logic（或反过来）
                const std::string resolved = ResolveLogicRel(m_Dir, e.files.graph);
                if (resolved.empty())
                    m_Errors.push_back("逻辑图文件不存在: " + e.files.graph);
                else
                {
                    e.files.graph = resolved;
                    m_Graphs.push_back(std::move(e));
                }
            }
        }
        if (const YAML::Node a = p["active"]; a && a.IsMap())
        {
            if (a["logic"])      m_ActiveGraph = a["logic"].as<std::string>();
            else if (a["graph"]) m_ActiveGraph = a["graph"].as<std::string>();   // 旧键
            if (a["stream"])     m_ActiveStream = a["stream"].as<std::string>();
        }
        // ---- R3：视频节点图（可选）----
        if (const YAML::Node v = p["video"]; v && v.IsScalar())
            m_VideoFile = v.as<std::string>();
        if (m_ActiveGraph.empty() && !m_Graphs.empty())
            m_ActiveGraph = m_Graphs.front().name;
        if (m_Graphs.empty() && m_Errors.empty() && format < 5)
            m_Errors.push_back("工程里没有任何数传链路");
        return m_Errors.empty();
    }
bool LoadInputBound(const std::string& path, InputBound& out)
{
    YAML::Node gj;
    try { gj = YAML::LoadFile(path); }
    catch (...) { return false; }
    const YAML::Node gp = gj["input"] ? gj["input"] : (gj["gamepad"] ? gj["gamepad"] : gj);
    if (!gp || !gp.IsMap())
        return false;
    out = InputBound{};
    out.file = fs::u8path(path).filename().string();
    if (gp["device"]) out.device = gp["device"].as<std::string>();
    if (gp["type"])   out.inputType = gp["type"].as<std::string>();
    if (gp["base"])   out.templateName = gp["base"].as<std::string>();
    if (!gp["type"])
        out.inputType = (out.device == "keyboard") ? "keyboard"
            : (out.device == "custom" ? "custom" : "xbox");
    if (gp["name"]) out.name = gp["name"].as<std::string>();
    if (out.name.empty())
        out.name = fs::u8path(path).stem().string();
    if (const YAML::Node srcNode = gp["source"]; srcNode && srcNode.IsMap())
    {
        if (srcNode["kind"])  out.source.kind = srcNode["kind"].as<std::string>();
        if (srcNode["index"]) out.source.index = srcNode["index"].as<int>();
    }
    std::string padName, padType, padBase;
    std::vector<InputField> fields;
    if (!LoadInputFields(path, padName, padType, padBase, fields))
        return false;
    if (!padName.empty()) out.name = padName;
    out.inputType = padType;
    out.templateName = padBase;
    out.axes.clear();
    out.buttons.clear();
    out.physical.clear();
    for (const auto& f : fields)
    {
        (f.analog ? out.axes : out.buttons).insert(f.key);
        if (padType == "custom" && !f.physical.empty())
            out.physical[f.key] = f.physical;
    }
    return true;
}

    bool LoadInputFields(const std::string& path,
        std::string& name, std::string& type, std::string& base,
        std::vector<InputField>& out)
    {
        out.clear();
        YAML::Node root;
        try { root = YAML::LoadFile(path); }
        catch (...) { return false; }
        const YAML::Node g = root["input"] ? root["input"] : (root["gamepad"] ? root["gamepad"] : root);

        name = g["name"] ? g["name"].as<std::string>() : fs::u8path(path).stem().string();
        const std::string device = g["device"] ? g["device"].as<std::string>() : std::string();
        type = g["type"] ? g["type"].as<std::string>()
             : (device == "keyboard" ? "keyboard" : (device == "custom" ? "custom" : "xbox"));
        // device 是物理事实：旧文件 type 还写着 xbox、device 已改 keyboard 时以 device 为准
        if (device == "keyboard" && type != "custom")
            type = "keyboard";
        base = g["base"] ? g["base"].as<std::string>()
             : (type == "keyboard" ? "keyboard" : "xbox");

        if (type != "custom")
        {
            // 固定类型：字段 = 硬件名，由类型决定；文件里的列表只是 custom 的备份
            std::set<std::string> axes, buttons;
            TemplateFields(type, axes, buttons);
            for (const auto& a : axes) { InputField f; f.key = a; f.physical = a; f.analog = true; out.push_back(f); }
            for (const auto& b : buttons) { InputField f; f.key = b; f.physical = b; out.push_back(f); }
            return true;
        }

        auto collect = [&](const char* k, bool analog) {
            const YAML::Node seq = g[k];
            if (!seq || !seq.IsSequence())
                return;
            for (const auto& x : seq)
            {
                if (!x["key"])
                    continue;
                InputField f;
                f.key = x["key"].as<std::string>();
                f.physical = x["physical"] ? x["physical"].as<std::string>() : std::string();
                f.analog = analog;
                out.push_back(std::move(f));
            }
        };
        collect("axes", true);
        collect("buttons", false);
        return true;
    }
    void TemplateFields(const std::string& type, std::set<std::string>& axes,
        std::set<std::string>& buttons)
    {
        if (type == "keyboard")
        {
            static const char* kLetters[] = {
                "A","B","C","D","E","F","G","H","I","J","K","L","M",
                "N","O","P","Q","R","S","T","U","V","W","X","Y","Z" };
            for (const char* k : kLetters)
                buttons.insert(std::string("Key_") + k);
            for (int d = 0; d <= 9; ++d)
                buttons.insert("Key_" + std::to_string(d));
            for (const char* k : { "Key_Space","Key_Enter","Key_Tab","Key_Escape",
                                   "Key_Shift","Key_Ctrl","Key_Alt",
                  "Key_Up","Key_Down","Key_Left","Key_Right",
                 "Key_Grave","Key_Minus","Key_Equal","Key_LeftBracket","Key_RightBracket",
                 "Key_Backslash","Key_Semicolon","Key_Apostrophe","Key_Comma","Key_Period","Key_Slash",
                 "Key_Backspace","Key_CapsLock","Key_Menu","Key_Win",
                 "Key_Insert","Key_Delete","Key_Home","Key_End","Key_PageUp","Key_PageDown",
"Key_PrintScreen","Key_ScrollLock","Key_Pause",
                 "Key_NumLock","Key_KP_Divide","Key_KP_Multiply","Key_KP_Subtract","Key_KP_Add",
                 "Key_KP_Enter","Key_KP_Decimal",
                 "Key_KP_0","Key_KP_1","Key_KP_2","Key_KP_3","Key_KP_4",
                 "Key_KP_5","Key_KP_6","Key_KP_7","Key_KP_8","Key_KP_9",
                 "Key_LeftShift","Key_RightShift","Key_LeftCtrl","Key_RightCtrl",
                 "Key_LeftAlt","Key_RightAlt","Key_RightWin" })
                buttons.insert(k);
            for (int f = 1; f <= 12; ++f)
                buttons.insert("Key_F" + std::to_string(f));
            return;
        }
        // 默认 xbox
        for (const char* a : { "LT","RT","LSX","LSY","RSX","RSY" })
            axes.insert(a);
        for (const char* b : { "A","B","X","Y","LB","RB","LS","RS","VIEW","MENU",
                               "UP","DOWN","LEFT","RIGHT" })
            buttons.insert(b);
    }
    bool Model::LoadGraph(const std::string& name, GraphBundle& out) const
    {
        out = GraphBundle{};
        out.name = name;
        const GraphEntry* entry = nullptr;
        for (const auto& g : m_Graphs)
            if (g.name == name) { entry = &g; break; }
        if (!entry)
        {
            out.errors.push_back("工程里没有链路 '" + name + "'");
            return false;
        }
        // ---- protocol：交给 proto::Model（统一 comm: 结构，兼容旧写法）----
        const std::string protoPath = Join(m_Dir, entry->files.protocol);
        const bool hasProto = !entry->files.protocol.empty() && fs::exists(fs::u8path(protoPath));
        std::set<std::string> fieldNames;
        std::set<std::string> canonicalFields;
        auto readProtocolType = [](const std::string& path) -> std::string {
            try
            {
                const YAML::Node root = YAML::LoadFile(path);
                if (const YAML::Node t = root["type"]; t && t.IsScalar())
                {
                    const std::string type = t.as<std::string>();
                    if (!type.empty())
                        return type;
                }
            }
            catch (...) {}
            return "raw";
        };
        if (hasProto)
        {
        proto::Model pmProto;
        if (!pmProto.Load(protoPath))
        {
            const std::string type = readProtocolType(protoPath);
            if (type == "raw")
            {
                out.errors.push_back("协议加载失败: " + entry->files.protocol);
                return false;
            }
        }
        const proto::Frame* tx = nullptr;
        for (const auto& f : pmProto.Frames())
            if (f.dir != "RX") { tx = &f; break; }
        if (!tx && !pmProto.Frames().empty())
            tx = &pmProto.Frames().front();
        out.protocolName = tx ? tx->name : fs::u8path(entry->files.protocol).stem().string();
        // 输出命名空间：协议名（缺省用文件名）
        out.protocolKey = fs::u8path(entry->files.protocol).stem().string();
        if (out.protocolKey.empty())
            out.protocolKey = "protocol";
        out.protocolType = readProtocolType(protoPath);
        if (tx)
            out.frame = *tx;              // 含 command_bytes / 校验 / 大小端
        out.frame.name = out.protocolName;
        out.frame.dir = "TX";
        // 全部发送帧：驱动每帧都要发（旧软件的 8 帧就是这样）
        out.frames.clear();
        for (const auto& f : pmProto.Frames())
            if (f.dir != "RX" && f.enabled)
                out.frames.push_back(f);
        // 接收帧：驱动收到回包后按帧头/命令字/校验/帧尾匹配
        out.rxFrames.clear();
        for (const auto& f : pmProto.Frames())
            if (f.dir == "RX")
                out.rxFrames.push_back(f);
        if (out.protocolType != "raw")
        {
            // 插件协议的帧仍由宿主持有：每帧用 message 指向协议消息，
            // 插件只负责按消息名读写字段，不提供字段/动作 schema。
            out.frame = proto::Frame{};
            out.frames.clear();
            out.rxFrames.clear();
            out.protocolName = out.protocolKey;
        }
        out.transport = pmProto.Link().transport;
        out.host = pmProto.Link().host;
        out.remotePort = pmProto.Link().remotePort;
        out.localPort = pmProto.Link().localPort;
        out.sendFreqHz = pmProto.Link().sendFreqHz;
        out.retryCount = pmProto.Link().retryCount;
        out.connectRetry = pmProto.Link().connectRetry;
        out.sendRetry = pmProto.Link().sendRetry;
        out.comPort = pmProto.Link().comPort;
        out.baudRate = pmProto.Link().baudRate;
        out.dataBits = pmProto.Link().dataBits;
        out.stopBits = pmProto.Link().stopBits;
        out.parity = pmProto.Link().parity;
        for (const auto& fr : out.frames)
            for (const auto& row : fr.fields)
            {
                if (row.name.empty())
                {
                    out.errors.push_back("协议里有字段缺少 name");
                    continue;
                }
                canonicalFields.insert(fr.name + "." + row.name);
                const std::string key = out.protocolKey + "." + fr.name + "." + row.name;
                if (fieldNames.count(key))
                    out.errors.push_back("协议字段名重复: " + key);
                fieldNames.insert(key);
            }
        out.rows = (int)out.frame.fields.size();
        out.bytes = proto::Model::FrameSize(out.frame);
        }
        // ---- 输入（可多份 .input，各自一个设备命名空间）----
        out.inputs.clear();
        for (const auto& inFile : entry->files.inputs)
        {
            InputBound ib;
            ib.file = inFile;
            const std::string padPath = Join(m_Dir, inFile);
            if (!fs::exists(fs::u8path(padPath)))
            {
                out.errors.push_back("输入文件不存在: " + inFile);
                continue;
            }
            YAML::Node gj;
            try
            {
                gj = YAML::LoadFile(padPath);
            }
            catch (const std::exception& e)
            {
                out.errors.push_back(std::string("输入文件解析失败: ") + e.what());
                continue;
            }
            const YAML::Node gp = gj["input"] ? gj["input"] : (gj["gamepad"] ? gj["gamepad"] : gj);
            if (gp && gp.IsMap())
            {
                if (gp["device"]) ib.device = gp["device"].as<std::string>();
        if (gp["type"])   ib.inputType = gp["type"].as<std::string>();
        if (gp["base"])   ib.templateName = gp["base"].as<std::string>();
        // 老文件没有 type：按 device 推断
        if (!gp["type"])
            ib.inputType = (ib.device == "keyboard") ? "keyboard"
                : (ib.device == "custom" ? "custom" : "xbox");
                if (gp["name"])   ib.name = gp["name"].as<std::string>();
                if (ib.name.empty())
                    ib.name = fs::u8path(inFile).stem().string();
                if (const YAML::Node srcNode = gp["source"]; srcNode && srcNode.IsMap())
                {
                    if (srcNode["kind"])  ib.source.kind = srcNode["kind"].as<std::string>();
                    if (srcNode["index"]) ib.source.index = srcNode["index"].as<int>();
                }
                // 字段解析走唯一入口：固定类型用模板，custom 用文件里的自定义字段
                {
                    std::string padName, padType, padBase;
                    std::vector<InputField> fields;
                    if (LoadInputFields(padPath, padName, padType, padBase, fields))
                    {
                        if (!padName.empty()) ib.name = padName;
                        ib.inputType = padType;
                        ib.templateName = padBase;
                        ib.axes.clear();
                        ib.buttons.clear();
                        ib.physical.clear();
                        for (const auto& f : fields)
                        {
                            (f.analog ? ib.axes : ib.buttons).insert(f.key);
                            if (padType == "custom" && !f.physical.empty())
                                ib.physical[f.key] = f.physical;
                        }
                    }
                }
            }
            // 工作区里输入的身份就是文件名；内部 name 只作为旧文件兼容字段
            ib.name = fs::u8path(inFile).stem().string();
            // 设备名重复 = 命名空间冲突
            for (const auto& prev : out.inputs)
                if (prev.name == ib.name)
                    out.errors.push_back("设备名重复: " + ib.name + "（" + prev.file + " / " + ib.file + "）");
            out.inputs.push_back(std::move(ib));
        }
        // ---- 多协议：protocols[0] 同步到旧字段（单协议行为不变）----
        out.protocols.clear();
        {
            const auto& list = entry->files.protocols;
            for (size_t pi = 0; pi < list.size(); ++pi)
            {
                proto::Model pmx;
                std::string rel = list[pi];
                if (!fs::exists(fs::u8path(Join(m_Dir, rel))))
                {
                    // 文件改名但 .rbt 未更新：目录里只有一个 .protocol 时自动采用
                    std::vector<std::string> found;
                    for (const auto& e : fs::directory_iterator(fs::u8path(m_Dir)))
                        if (e.is_regular_file() && e.path().extension() == ".protocol")
                            found.push_back(e.path().filename().string());
                    if (found.size() == 1)
                        rel = found.front();
                }
                const std::string pathX = Join(m_Dir, rel);
                std::string type = readProtocolType(pathX);
                if (!pmx.Load(pathX))
                {
                    if (type == "raw")
                    {
                        out.errors.push_back("协议加载失败: " + list[pi]);
                        continue;
                    }
                }
                ProtocolBound pb;
                pb.file = rel;
                pb.sourcePath = pathX;
                pb.type = type;
                pb.key = fs::u8path(rel).stem().string();
                if (pb.key.empty())
                    pb.key = "protocol";
                // raw 协议继续用 .protocol 里的自定义帧；typed 协议从同一文件的
                // 顶层 read / writable 读取宿主字段选择。
                if (pb.type == "raw")
                {
                    for (const auto& f : pmx.Frames())
                    {
                        if (f.dir == "RX") { pb.rxFrames.push_back(f); continue; }
                        if (f.enabled) pb.frames.push_back(f);
                    }
                }
                else
                {
                    std::string profileError;
                    if (!hostprofile::LoadFromProtocol(pathX, pb.profile, &profileError))
                    {
                        out.errors.push_back("宿主字段加载失败: " + rel +
                            " (" + profileError + ")");
                    }
                }
                pb.transport = pmx.Link().transport;
                pb.host = pmx.Link().host;
                pb.remotePort = pmx.Link().remotePort;
                pb.localPort = pmx.Link().localPort;
                pb.sendFreqHz = pmx.Link().sendFreqHz;
                pb.retryCount = pmx.Link().retryCount;
                pb.connectRetry = pmx.Link().connectRetry;
                pb.sendRetry = pmx.Link().sendRetry;
                pb.comPort = pmx.Link().comPort;
                pb.baudRate = pmx.Link().baudRate;
                pb.dataBits = pmx.Link().dataBits;
                pb.stopBits = pmx.Link().stopBits;
                pb.parity = pmx.Link().parity;
                out.protocols.push_back(std::move(pb));
            }
            if (!out.protocols.empty())
            {
                out.protocolType = out.protocols.front().type;
                out.protocolPath = out.protocols.front().sourcePath;
            }
        }
        std::set<std::string> typedProtocolKeys;
        for (const auto& pb : out.protocols)
            if (pb.type != "raw")
                typedProtocolKeys.insert(pb.key + ".");
        auto isTypedProtocolKey = [&](const std::string& key) {
            for (const auto& prefix : typedProtocolKeys)
                if (key.size() > prefix.size() &&
                    key.compare(0, prefix.size(), prefix) == 0)
                    return true;
            return false;
        };

        // ---- 输入命名空间：文件名.字段 ----
        std::set<std::string> qualifiedKeys;
        for (const auto& ib : out.inputs)
        {
            auto qualify = [&](const std::string& k) -> std::string {
                if (k.empty() || k.find('.') != std::string::npos)
                    return k;
                return ib.name.empty() ? k : (ib.name + "." + k);
                };
            for (const auto& k : ib.axes)    qualifiedKeys.insert(qualify(k));
            for (const auto& k : ib.buttons) qualifiedKeys.insert(qualify(k));
        }

        // ---- nodes ----
        out.protocolFile = entry->files.protocol;
        out.graphFile = entry->files.graph;
        const std::string nodesPath = Join(m_Dir, entry->files.graph);
        if (!fs::exists(fs::u8path(nodesPath)))
        {
            out.errors.push_back("逻辑图文件不存在: " + entry->files.graph);
            return false;
        }
        YAML::Node nn;
        try
        {
            nn = YAML::LoadFile(nodesPath);
        }
        catch (const std::exception& e)
        {
            out.errors.push_back(std::string("节点解析失败: ") + e.what());
            return false;
        }
        const YAML::Node& gn = nn;

        std::set<int> ids;
        ParseNodes(gn["nodes"], out.nodes);
        auto qualify = [&](const std::string& k) -> std::string {
            if (k.empty() || k.find('.') != std::string::npos || out.inputs.empty())
                return k;
            return out.inputs.front().name + "." + k;
            };
        for (auto& d : out.nodes)   // 非 const：把 "A" 迁移成 "设备.A"
        {
            if (ids.count(d.id))
                out.errors.push_back("节点 id 重复: " + std::to_string(d.id));
            ids.insert(d.id);
            // 逻辑引用校验：只写名字
            if (d.type == (int)kNodeKeySource && !d.keyName.empty())
            {
                d.keyName = qualify(d.keyName);   // 旧图："A" → "XBOX.A"
                if (!qualifiedKeys.count(d.keyName) && !isTypedProtocolKey(d.keyName))
                    out.warnings.push_back("KeySource 节点引用了不存在的输入: " + d.keyName);
            }
            if (d.type == (int)kNodeCustomOutput && !d.outputTarget.empty())
            {
                if (isTypedProtocolKey(d.outputTarget))
                {
                    // 插件协议的动作目标由 ProtocolRuntime schema 提供，不按 raw 帧字段校验。
                }
                else
                {
                // output_target 只存 帧.字段；命名空间在加载/运行期由协议文件名派生
                std::string canonical;
                const auto matchFrames = [&](const std::vector<proto::Frame>& frames)
                {
                    for (const auto& f : frames)
                        for (const auto& r : f.fields)
                        {
                            if (r.source != proto::FieldSource::Writable)
                                continue;   // Logic 输出只能选择可写字段
                            const std::string suffix = f.name + "." + r.name;
                            if (d.outputTarget == suffix ||
                                (d.outputTarget.size() > suffix.size() &&
                                 d.outputTarget.compare(d.outputTarget.size() - suffix.size(),
                                     suffix.size(), suffix) == 0 &&
                                 d.outputTarget[d.outputTarget.size() - suffix.size() - 1] == '.'))
                            {
                                canonical = suffix;
                                return true;
                            }
                        }
                    return false;
                };
                if (!matchFrames(out.frames))
                    for (const auto& pb : out.protocols)
                        if (matchFrames(pb.frames))
                            break;
                if (!canonical.empty())
                    d.outputTarget = canonical;
                if (canonical.empty() && !fieldNames.empty() && !canonicalFields.count(d.outputTarget))
                    out.warnings.push_back("Output 节点引用了协议里不存在的字段: " + d.outputTarget);
                }
            }
            if (!d.shortcutProtocol.empty() && d.shortcutProtocol != out.protocolKey &&
                out.protocols.size() <= 1)
                d.shortcutProtocol = out.protocolKey;
        }
        ParseLinks(gn["links"], out.links);
        for (const auto& l : out.links)
        {
            if (!ids.count(l.fromNode) || !ids.count(l.toNode))
                out.errors.push_back("连线指向不存在的节点: " +
                    std::to_string(l.fromNode) + " -> " + std::to_string(l.toNode));
        }
        ParseGlobals(gn["globals"], out.globals);
        return out.errors.empty();
    }
    // ==========================================================================
    // 单个 .logic 文件：一张图一个文件，字段与旧编辑器一致
    // ==========================================================================
    std::string GraphToYaml(const GraphBundle& g)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
        for (const auto& n : g.nodes)
        {
            out << YAML::BeginMap;
            out << YAML::Key << "id" << YAML::Value << n.id;
            out << YAML::Key << "type" << YAML::Value << n.type;
            out << YAML::Key << "value" << YAML::Value << n.value;
            out << YAML::Key << "key_name" << YAML::Value << n.keyName;
            out << YAML::Key << "op_mode" << YAML::Value << n.opMode;
            out << YAML::Key << "output_target" << YAML::Value << n.outputTarget;
            out << YAML::Key << "comm_index" << YAML::Value << n.commIndex;
            out << YAML::Key << "global_var_id" << YAML::Value << n.globalVarId;
            if (n.shortcutAction >= 0)
                out << YAML::Key << "shortcut_action" << YAML::Value << n.shortcutAction;
            if (n.shortcutSendIndex >= 0 || !n.shortcutProtocol.empty())
            {
                out << YAML::Key << "shortcut_send_index" << YAML::Value << n.shortcutSendIndex;
                if (!n.shortcutProtocol.empty())
                    out << YAML::Key << "shortcut_protocol" << YAML::Value << n.shortcutProtocol;
                if (!n.shortcutFrame.empty())
                    out << YAML::Key << "shortcut_frame" << YAML::Value << n.shortcutFrame;
                out << YAML::Key << "shortcut_send_mode" << YAML::Value << n.shortcutSendMode;
            }
            out << YAML::Key << "param" << YAML::Value << YAML::BeginSeq;
            for (size_t i = 0; i < 8; ++i)
                out << (i < n.param.size() ? n.param[i] : 0.0);
            out << YAML::EndSeq;
            out << YAML::Key << "mode_labels" << YAML::Value << YAML::BeginSeq;
            for (const auto& m : n.modeLabels) out << m;
            out << YAML::EndSeq;
            out << YAML::Key << "state_f" << YAML::Value << YAML::BeginSeq;
            for (size_t i = 0; i < 4; ++i)
                out << (i < n.stateF.size() ? n.stateF[i] : 0.0);
            out << YAML::EndSeq;
            out << YAML::Key << "input_types" << YAML::Value << YAML::BeginSeq;
            for (int v : n.inputTypes) out << v;
            out << YAML::EndSeq;
            out << YAML::Key << "output_types" << YAML::Value << YAML::BeginSeq;
            for (int v : n.outputTypes) out << v;
            out << YAML::EndSeq;
            out << YAML::Key << "pos_x" << YAML::Value << n.posX;
            out << YAML::Key << "pos_y" << YAML::Value << n.posY;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
        for (size_t i = 0; i < g.links.size(); ++i)
        {
            const auto& l = g.links[i];
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "id" << YAML::Value << (l.id ? l.id : (int)i + 1);
            out << YAML::Key << "from_node" << YAML::Value << l.fromNode;
            out << YAML::Key << "from_pin" << YAML::Value << l.fromPin;
            out << YAML::Key << "to_node" << YAML::Value << l.toNode;
            out << YAML::Key << "to_pin" << YAML::Value << l.toPin;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::Key << "globals" << YAML::Value << YAML::BeginSeq;
        for (const auto& v : g.globals)
        {
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "id" << YAML::Value << v.id;
            out << YAML::Key << "name" << YAML::Value << v.name;
            out << YAML::Key << "value" << YAML::Value << v.value;
            out << YAML::Key << "type" << YAML::Value << v.type;
            out << YAML::Key << "visible" << YAML::Value << v.visible;
            out << YAML::Key << "enum_labels" << YAML::Value << YAML::BeginSeq;
            for (const auto& e : v.enumLabels) out << e;
            out << YAML::EndSeq;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
        out << YAML::EndMap;
        return out.good() ? std::string(out.c_str()) : std::string();
    }
    bool GraphFromYaml(const std::string& yamlStr, GraphBundle& out, std::vector<std::string>& errors)
    {
        errors.clear();
        out.nodes.clear();
        out.links.clear();
        out.globals.clear();
        if (yamlStr.empty())
        {
            errors.push_back("图内容为空");
            return false;
        }
        YAML::Node doc;
        try
        {
            doc = YAML::Load(yamlStr);
        }
        catch (const std::exception& e)
        {
            errors.push_back(std::string("图解析失败: ") + e.what());
            return false;
        }
        const YAML::Node& gn = doc;
        if (!gn || !gn.IsMap())
        {
            errors.push_back("图格式不合法（缺少 nodes/links）");
            return false;
        }
        ParseNodes(gn["nodes"], out.nodes);
        ParseLinks(gn["links"], out.links);
        ParseGlobals(gn["globals"], out.globals);
        return true;
    }
    bool LoadGraphFile(const std::string& path, GraphBundle& out, std::vector<std::string>& errors)
    {
        out = GraphBundle{};
        out.graphFile = fs::u8path(path).filename().string();
        std::ifstream ifs(fs::u8path(path), std::ios::binary);
        if (!ifs.is_open())
        {
            errors.push_back("打开失败: " + path);
            return false;
        }
        std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        return GraphFromYaml(text, out, errors);
    }
    // ==========================================================================
    // 只重写工程清单（graphs / streams / active），文件内容保持新格式
    // ==========================================================================
    std::string Model::SerializeManifest(const std::string& rbtPath) const
    {
        // 新格式（format 5）：工作区只描述"现场"——协议 / 输入 / 图传 / 逻辑图。
        // 逻辑图仍然写在 .rbt 里（logic:），保存时原样写回，不改名、不复制。
        const LinkFiles* f = m_Graphs.empty() ? nullptr : &m_Graphs.front().files;
        YAML::Emitter out;
        out << YAML::BeginMap << YAML::Key << "project" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "name" << YAML::Value << m_Name;
        out << YAML::Key << "format" << YAML::Value << 5;
        // 逻辑图：显式写出来（一份）
        if (f)
        {
            std::string logicFile = f->graph;
            if (logicFile.empty())
            {
                const std::string stem = rbtPath.empty()
                    ? m_Name : fs::u8path(rbtPath).stem().string();
                logicFile = stem + ".logic";
            }
            out << YAML::Key << "logic" << YAML::Value << logicFile;
            if (!rbtPath.empty())
                std::printf("[PROJECT] Save: logic=%s -> %s\n", logicFile.c_str(), rbtPath.c_str());
        }
        if (!m_VideoFile.empty())
            out << YAML::Key << "video" << YAML::Value << m_VideoFile;
        {
            std::vector<std::string> protos;
            if (f)
                for (const auto& x : f->protocols)
                    if (!x.empty() && std::find(protos.begin(), protos.end(), x) == protos.end())
                        protos.push_back(x);
            if (!protos.empty())
            {
                out << YAML::Key << "protocols" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                for (const auto& x : protos) out << x;
                out << YAML::EndSeq;
            }
        }
        {
            std::vector<std::string> ins;
            if (f)
                for (const auto& x : f->inputs)
                    if (!x.empty() && std::find(ins.begin(), ins.end(), x) == ins.end())
                        ins.push_back(x);
            if (!ins.empty())
            {
                out << YAML::Key << "inputs" << YAML::Value << YAML::Flow << YAML::BeginSeq;
                for (const auto& x : ins) out << x;
                out << YAML::EndSeq;
            }
        }
        // 图传：扁平文件名列表（可多路）
        if (!m_Streams.empty())
        {
            out << YAML::Key << "streams" << YAML::Value << YAML::Flow << YAML::BeginSeq;
            for (const auto& s : m_Streams) out << s.streamFile;
            out << YAML::EndSeq;
        }
        if (!m_ActiveStream.empty())
        {
            out << YAML::Key << "active" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "stream" << YAML::Value << m_ActiveStream;
            out << YAML::EndMap;
        }
        out << YAML::EndMap << YAML::EndMap;
        if (!out.good())
            return {};
        return std::string(out.c_str()) + "\n";
    }
    // ==========================================================================
    // 链路约定校验：1 graph ↔ 1 gamepad（映射文件不共享）；物理设备允许读共享
    // ==========================================================================
    namespace
    {
        std::string JoinNames(const std::vector<std::string>& v)
        {
            std::string s;
            for (const auto& n : v)
                s += (s.empty() ? "" : ", ") + n;
            return s;
        }
    }
    void ValidatePipelines(const std::vector<GraphBundle>& bundles,
        std::vector<std::string>& errors,
        std::vector<std::string>& warnings)
    {
        // 现行规则（单图 + 多协议 + 多输入）：
        //   · 端点不能重复驱动（同一 host:port / 串口只能有一条链路发）
        //   · 协议/输入可以在链路之间共享（读共享是允许的）
        //   · 设备命名空间重复在 LoadGraph 里已经报错，这里只补警告
        std::map<std::string, std::vector<std::string>> outUsers;   // protocol+endpoint → 链路
        for (const auto& b : bundles)
        {
            const auto checkOne = [&](const std::string& protoFile, const std::string& transport,
                                      const std::string& host, int port, const std::string& comPort)
            {
                const std::string ep = (transport == "serial")
                    ? ("serial:" + comPort)
                    : ("udp:" + host + ":" + std::to_string(port));
                outUsers[protoFile + " @ " + ep].push_back(b.name);
            };
            if (!b.protocols.empty())
                for (const auto& pb : b.protocols)
                    checkOne(pb.file, pb.transport, pb.host, pb.remotePort, pb.comPort);
            else
                checkOne(b.protocolFile, b.transport, b.host, b.remotePort, b.comPort);

            if (b.inputs.empty())
                warnings.push_back("链路 '" + b.name + "' 没有声明任何输入");
        }

        for (const auto& kv : outUsers)
            if (kv.second.size() > 1)
                errors.push_back("输出冲突：'" + kv.first + "' 被多条链路共用：" + JoinNames(kv.second));
    }
} // namespace project
