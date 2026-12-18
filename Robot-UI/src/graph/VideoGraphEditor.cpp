// ==========================================================================
// VideoEditor.cpp — .video 画布编辑器（R4）
// ==========================================================================
#include "VideoGraphEditor.h"
#include <fstream>
#include "../core/RuntimeManager.h"
#include "../core/Clipboard.h"
#include "../core/Command.h"
#include "..\graph\NodeCanvasCommands.h"
#include "../io/SaveService.h"
#include <yaml-cpp/yaml.h>
#include <tuple>
#include "..\runtime\VideoRuntime.h"
#include "..\ui\Style.h"
#include "..\ui\YamlPane.h"
#include "..\io\FileManager.h"
#include "Walnut/Core/Log.h"

#include <imgui.h>
#include <imgui_node_editor.h>

#include <algorithm>
#include <cfloat>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace ed = ax::NodeEditor;
namespace fs = std::filesystem;

namespace
{
    const ImVec4 kStreamColor(0.30f, 0.55f, 0.95f, 1.0f);
    const ImVec4 kElementColor(0.72f, 0.74f, 0.80f, 1.0f);
    const ImVec4 kSinkColor(0.35f, 0.82f, 0.55f, 1.0f);

    ed::PinId InputPin(int nodeId) { return ed::PinId((uintptr_t)(nodeId * 2)); }
    ed::PinId OutputPin(int nodeId) { return ed::PinId((uintptr_t)(nodeId * 2 + 1)); }
    int NodeOfPin(ed::PinId pin) { return (int)(pin.Get() / 2); }
    bool IsOutputPin(ed::PinId pin) { return (pin.Get() % 2) == 1; }
    ed::LinkId LinkOf(int from, int to) { return ed::LinkId((uintptr_t)(from * 100000 + to)); }

    // 属性默认值 → 字符串
    std::string ValueToString(const GValue* v)
    {
        const GType t = G_VALUE_TYPE(v);
        if (t == G_TYPE_BOOLEAN) return g_value_get_boolean(v) ? "true" : "false";
        if (t == G_TYPE_INT)     return std::to_string(g_value_get_int(v));
        if (t == G_TYPE_UINT)    return std::to_string(g_value_get_uint(v));
        if (t == G_TYPE_INT64)   return std::to_string((long long)g_value_get_int64(v));
        if (t == G_TYPE_UINT64)  return std::to_string((unsigned long long)g_value_get_uint64(v));
        if (t == G_TYPE_FLOAT)   return std::to_string(g_value_get_float(v));
        if (t == G_TYPE_DOUBLE)  return std::to_string(g_value_get_double(v));
        if (t == G_TYPE_STRING)
        {
            const gchar* s = g_value_get_string(v);
            return s ? s : "";
        }
        if (G_TYPE_IS_ENUM(t))
        {
            const gint e = g_value_get_enum(v);
            GEnumClass* ec = (GEnumClass*)g_type_class_ref(t);
            const GEnumValue* ev = ec ? g_enum_get_value(ec, e) : nullptr;
            std::string s = ev ? ev->value_nick : std::to_string(e);
            if (ec) g_type_class_unref(ec);
            return s;
        }
        if (G_TYPE_IS_FLAGS(t))
        {
            const guint f = g_value_get_flags(v);
            GFlagsClass* fc = (GFlagsClass*)g_type_class_ref(t);
            std::string s;
            if (fc)
            {
                for (guint i = 0; i < fc->n_values; ++i)
                    if ((f & fc->values[i].value) == fc->values[i].value && fc->values[i].value)
                    {
                        if (!s.empty()) s += "+";
                        s += fc->values[i].value_nick;
                    }
                g_type_class_unref(fc);
            }
            return s.empty() ? std::to_string(f) : s;
        }
        return {};
    }
}

VideoGraphEditor::VideoGraphEditor()
{
    SetHistorySink([this](std::unique_ptr<ICommand> cmd) {
        NotifyHistoryPushed();
        m_Session.PushCommand(std::move(cmd));
    });
}
VideoGraphEditor::~VideoGraphEditor()
{
    filepanel::Forget(m_Owner);
    filepanel::CancelAutoSaveFor(m_Owner);
    if (m_Session.Dirty())
        SaveNow();
}
void VideoGraphEditor::Open(const std::string& path)
{
    m_Path = path;
    m_Session.Open(path);
    m_Dir = fs::u8path(path).parent_path().string();
    m_DockFrames = 3;
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_AutoRun = (std::getenv("ROBOTUI_VIDEO_EDITOR_AUTORUN") != nullptr);
    ScanStreams();
    if (Load())
        m_Open = true;
    if (const char* sel = std::getenv("ROBOTUI_VIDEO_SELECT"))
        m_Selected = std::atoi(sel);
}
void VideoGraphEditor::ScanStreams(){
    m_StreamNames.clear();
    m_Streams.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::u8path(m_Dir), ec))
    {
        if (ec)
            break;
        if (!e.is_regular_file())
            continue;
        if (e.path().extension() != ".stream")
            continue;
        const std::string name = e.path().stem().string();
        m_StreamNames.push_back(name);
        LiveStream ls;
        if (LoadStreamFile(e.path().string(), ls))
            m_Streams[name] = ls;
    }
    std::sort(m_StreamNames.begin(), m_StreamNames.end());
}
void VideoGraphEditor::OnStreamRenamed(const std::string& oldName, const std::string& newName)
{
    for (auto& n : m_Graph.nodes)
        if (n.type == VideoNodeType::Stream && n.stream == oldName)
            n.stream = newName;

    const auto it = m_Streams.find(oldName);
    if (it != m_Streams.end())
    {
        LiveStream ls = it->second;
        m_Streams.erase(it);
        std::snprintf(ls.name, sizeof(ls.name), "%s", newName.c_str());
        m_Streams[newName] = std::move(ls);
    }
    for (auto& s : m_StreamNames)
        if (s == oldName)
            s = newName;
    MarkDirty();
}
bool VideoGraphEditor::Load()
{
    std::vector<std::string> errors;
    if (!m_Graph.LoadFile(m_Path, &errors))
    {
        for (const auto& e : errors)
            WL_ERROR_TAG("VIDEO", "{}: {}", m_Path, e);
        m_Status.Set(errors.empty() ? TR("Load failed") : errors.front(), true);
        return false;
    }
    for (const auto& e : errors)
        WL_WARN_TAG("VIDEO", "{}: {}", m_Path, e);
    m_Selected = 0;
    // 坐标现在存在 .video 里；旧文件把坐标存在 <file>.layout，只用来给缺坐标的节点补一次。
    // 补完后的下一次保存会把 x/y 写进 .video，之后 .layout 不再参与。
    std::map<int, ImVec2> legacyPos;
    {
        std::ifstream lf(std::filesystem::u8path(m_Path + ".layout"), std::ios::binary);
        int id = 0, x = 0, y = 0;
        while (lf >> id >> x >> y)
            legacyPos[id] = ImVec2((float)x, (float)y);
    }
    // 仍然没有坐标的节点（新建/外部手写的 .video）：按网格摆开，避免全部叠在原点
    float gridX = 60.0f;
    for (const auto& n : m_Graph.nodes)
        if (n.hasPos)
            gridX = std::max(gridX, n.x + 300.0f);
    int slot = 0;
    for (auto& n : m_Graph.nodes)
    {
        if (n.hasPos)
            continue;
        if (const auto it = legacyPos.find(n.id); it != legacyPos.end())
        {
            n.x = it->second.x;
            n.y = it->second.y;
            continue;
        }
        n.x = gridX + 300.0f * (slot % 2);
        n.y = 60.0f + 200.0f * (slot / 2);
        ++slot;
    }
    m_Session.Loaded(m_Graph.ToText());
    QueueNodePositions();
    m_StringBufs.clear();
    m_Session.ClearHistory();
    return true;
}


void VideoGraphEditor::MarkDirty()
{
    m_Session.MarkDirty();
    filepanel::ScheduleAutoSaveFor(m_Owner, [this]() { return SaveNow(); });
}
void VideoGraphEditor::Undo()
{
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(m_Graph.ToText(), snap, command))
        return;
    if (command)
    {
        QueueNodePositions();
        MarkDirty();
        return;
    }
    m_Graph.LoadFromText(snap, nullptr);
    QueueNodePositions();
    m_StringBufs.clear();
    MarkDirty();
}
void VideoGraphEditor::Redo()
{
    std::string snap;
    bool command = false;
    if (!m_Session.Redo(m_Graph.ToText(), snap, command))
        return;
    if (command)
    {
        QueueNodePositions();
        MarkDirty();
        return;
    }
    m_Graph.LoadFromText(snap, nullptr);
    QueueNodePositions();
    m_StringBufs.clear();
    MarkDirty();
}
void VideoGraphEditor::Close()
{
    filepanel::CancelAutoSaveFor(m_Owner);
    if (m_Runtime && m_Runtime->IsPreviewOwner(this) && m_StopRuntime)
    {
        m_StopRuntime();
        m_Runtime->Stop();
    }
    // 关窗前把未到防抖时间的图改动补存，避免直接丢
    if (m_Session.Dirty())
        SaveNow();
    // 源属性是 .stream 的只读引用，由 .stream 编辑器保存
    m_Open = false;
}
void VideoGraphEditor::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Video (*.video)|*.video||", "video");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    m_Dir = fs::u8path(picked).parent_path().string();
    m_StringBufs.clear();
    ScanStreams();
    if (SaveNow())
        m_Status.Set(TR("Saved as ") + fs::u8path(picked).filename().string());
}
bool VideoGraphEditor::SaveNow()
{
    // 坐标已经在 m_Graph.ToText() 里，不再单独写 .layout（旧文件只读一次做迁移）
    const std::string text = m_Graph.ToText();
    const uint64_t gen = text.empty() ? 0 :
        m_Session.Save(DocumentKind::Video, text + "\n");
    if (gen == 0)
    {
        m_Status.Set(TR("Save failed"), true);
        return false;
    }
    filepanel::CancelAutoSaveFor(m_Owner);
    m_Status.Set(TR("Saving..."));
    return true;
}
void VideoGraphEditor::RemoveLinkWithCommand(int from, int to)
{
    if (IsRunning())
        return;
    Transact([&] { RemoveLinkById((uint64_t)LinkOf(from, to).Get()); });
}
void VideoGraphEditor::DuplicateSelectedNodes()
{
    std::vector<int> selected;
    for (const auto& n : m_Graph.nodes)
        if (ed::IsNodeSelected(ed::NodeId(n.id)))
            selected.push_back(n.id);
    if (selected.empty())
        return;

    // 先收集副本，避免遍历 m_Graph.nodes / links 时 push_back 造成迭代器失效
    int nextId = 1;
    for (const auto& n : m_Graph.nodes)
        nextId = std::max(nextId, n.id + 1);
    std::vector<VideoNode> copies;
    std::map<int, int> remap;
    for (const auto& n : m_Graph.nodes)
    {
        if (std::find(selected.begin(), selected.end(), n.id) == selected.end())
            continue;
        VideoNode copy = n;
        copy.id = nextId++;
        copy.x += 40.0f;
        copy.y += 40.0f;
        remap[n.id] = copy.id;
        copies.push_back(std::move(copy));
    }
    std::vector<VideoLink> newLinks;
    for (const auto& l : m_Graph.links)
    {
        auto a = remap.find(l.from);
        auto b = remap.find(l.to);
        if (a != remap.end() && b != remap.end())
            newLinks.push_back({ a->second, b->second });
    }

    Transact([&] {
        for (auto& c : copies)
            m_Graph.nodes.push_back(c);
        for (const auto& l : newLinks)
            m_Graph.links.push_back(l);
    });
    QueueNodePositions();
    MarkDirty();
}

void VideoGraphEditor::QueueNodePositions()
{
    m_Canvas.Pending().Clear();
    for (const auto& n : m_Graph.nodes)
        m_Canvas.Pending().Set(n.id, ImVec2(n.x, n.y));
}

void VideoGraphEditor::CommitAddNode(const VideoNode& node)
{
    if (IsRunning())
        return;
    const int id = node.id;
    Transact([&] {
        m_Graph.nodes.push_back(node);
        // 与 logic 的 AddNode 一致：登记后立刻把坐标交给 node editor，首帧就落在目标位置
        m_Canvas.SetNodePosition(id, ImVec2(node.x, node.y));
    });
    QueueNodePositions();
    MarkDirty();
}
void VideoGraphEditor::AddElementNode(const std::string& factory, float x, float y)
{
    VideoNode n;
    n.id = 1;
    for (const auto& e : m_Graph.nodes)
        n.id = std::max(n.id, e.id + 1);
    n.type = VideoNodeType::Element;
    n.factory = factory;
    n.name = "e" + std::to_string(n.id);
    n.x = x;
    n.y = y;
    CommitAddNode(n);
}
void VideoGraphEditor::AddStreamNode(const std::string& streamName, float x, float y)
{
    VideoNode n;
    n.id = 1;
    for (const auto& e : m_Graph.nodes)
        n.id = std::max(n.id, e.id + 1);
    n.type = VideoNodeType::Stream;
    n.stream = streamName;
    n.x = x;
    n.y = y;
    CommitAddNode(n);
}
void VideoGraphEditor::AddSinkNode(const std::string& role, float x, float y)
{
    VideoNode n;
    n.id = 1;
    for (const auto& e : m_Graph.nodes)
        n.id = std::max(n.id, e.id + 1);
    n.type = VideoNodeType::Sink;
    n.role = role;
    n.name = role + "_" + std::to_string(n.id);
    n.x = x;
    n.y = y;
    CommitAddNode(n);
}
void VideoGraphEditor::DeleteNode(int id)
{
    if (IsRunning())
        return;
    Transact([&] { RemoveNode(id); });
}
bool VideoGraphEditor::CheckNewLink(int from, int to, std::string& why) const
{
    return VideoRuntime::CheckLink(m_Graph, from, to, why);
}

void VideoGraphEditor::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    const fs::path p = fs::u8path(m_Path);
    char title[512];
    std::snprintf(title, sizeof(title), "%s%s###video:%s",
        m_Session.Dirty() ? "* " : "", p.filename().string().c_str(), m_Path.c_str());
    if (m_DockFrames > 0)
    {
        --m_DockFrames;
        if (ImGuiContext* ctx = ImGui::GetCurrentContext())
            if (ctx->CurrentWindow)
                ImGui::SetNextWindowDockID(ImGui::GetID("MyDockspace"), ImGuiCond_Always);
    }
    else
    {
        ImGui::SetNextWindowSize(ImVec2(1400, 860), ImGuiCond_FirstUseEver);
    }
    m_Focus.Apply();
    if (!ImGui::Begin(title, &m_Open))
    {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        filepanel::MarkFocused(m_Owner);

    if (m_AutoRun)
    {
        m_AutoRun = false;
        StartRuntime();
    }

    const float avail = ImGui::GetContentRegionAvail().x;
    const float yamlW = m_ShowYaml ? 380.0f : 0.0f;
    const float canvasW = avail - yamlW - (m_ShowYaml ? 8.0f : 0.0f);
    ImGui::BeginChild("##video_canvas", ImVec2(canvasW, 0), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawCanvas();
    ImGui::EndChild();

    if (m_ShowYaml)
    {
        ImGui::SameLine();
        ImGui::BeginChild("##video_yaml", ImVec2(yamlW, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::TextDisabled("YAML");
        ImGui::SameLine();
        if (ImGui::SmallButton(TR("Copy")))
            clipboard::Set(m_Graph.ToText());
        ImGui::Separator();
        static std::string yamlBuf;
        yamlBuf = m_Graph.ToText();
        ImGui::InputTextMultiline("##video_yaml_text", yamlBuf.data(), yamlBuf.size() + 1,
            ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndChild();
    }

    // 每帧把当前图交给 session，保存完成时才能正确清除 dirty
    m_Session.Edited(m_Graph.ToText());
    // 关窗补存
    if (!m_Open && m_Session.Dirty())
        SaveNow();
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
    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            if (Load())
            {
                m_Session.ExternalLoaded(m_Graph.ToText());
                m_Status.Set(TR("File changed on disk, reloaded"));
            }
        }
        else
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
    }

    m_Status.Draw();
    ImGui::End();
}
void VideoGraphEditor::OnFileRenamed(const std::string& newPath)
{
    m_Path = newPath;
    m_Session.Open(newPath);
    m_Dir = fs::u8path(newPath).parent_path().string();
    m_Status.Set(TR("File name updated"));
}
void VideoGraphEditor::ToggleRun()
{
    if (VideoRuntime::Active() && VideoRuntime::Active()->IsRunning())
    {
        if (m_StopRuntime)
            m_StopRuntime();
        if (m_Runtime && m_Runtime->IsPreviewOwner(this))
            m_Runtime->Stop();
    }
    else
        StartRuntime();
}
bool VideoGraphEditor::IsRunning() const
{
    return VideoRuntime::Active() && VideoRuntime::Active()->IsRunning();
}
bool VideoGraphEditor::IsPreviewRunning() const
{
    return IsRunning() && m_Runtime && m_Runtime->IsPreviewOwner(this);
}
void VideoGraphEditor::StartRuntime()
{
    std::map<std::string, LiveStream> streams;
    for (const auto& name : m_StreamNames)
    {
        LiveStream ls;
        if (LoadStreamFile((fs::u8path(m_Dir) / (name + ".stream")).string(), ls))
        {
            std::snprintf(ls.name, sizeof(ls.name), "%s", name.c_str());
            streams[name] = ls;
        }
    }
    m_RunErrors.clear();
    if (!m_StartRuntime)
    {
        m_Status.Set(TR("Video runtime is not hosted"), true);
        return;
    }
    if (!m_StartRuntime(m_Graph, streams, m_RunErrors))
        m_Status.Set(m_RunErrors.empty() ? TR("Startup failed") : m_RunErrors.front(), true);
    else
    {
        if (m_Runtime)
            m_Runtime->StartPreview(this);
        m_Status.Set(TR("Running"));
    }
}

void VideoGraphEditor::DrawNode(VideoNode& node)
{
    ImVec4 accent = kElementColor;
    char header[256];
    float nodeW = 220.0f;
    if (node.type == VideoNodeType::Stream)
    {
        accent = kStreamColor;
        std::snprintf(header, sizeof(header), "stream: %s", node.stream.c_str());
    }
    else if (node.type == VideoNodeType::Sink)
    {
        accent = kSinkColor;
        std::snprintf(header, sizeof(header), "%s: %s", node.role.c_str(), node.name.c_str());
    }
    else
    {
        std::snprintf(header, sizeof(header), "%s", node.factory.c_str());
    }
    ed::PushStyleColor(ed::StyleColor_NodeBg, ImColor(60, 60, 60, 200));
    ed::PushStyleColor(ed::StyleColor_NodeBorder, (ImColor)accent);
    ed::PushStyleColor(ed::StyleColor_PinRect, ImColor(60, 180, 255, 150));
    ed::PushStyleColor(ed::StyleColor_PinRectBorder, ImColor(60, 180, 255, 150));
    ed::BeginNode(ed::NodeId(node.id));
    ImGui::PushID(node.id);
    if (m_Canvas.Pending().Apply(node.id))
        m_Canvas.Pending().Erase(node.id);

    ImGui::TextColored(accent, "%s", header);
    ImGui::Dummy(ImVec2(nodeW, 3));
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 cur = ImGui::GetCursorScreenPos();
        dl->AddLine(ImVec2(cur.x - ImGui::GetStyle().FramePadding.x, cur.y),
            ImVec2(cur.x + nodeW - ImGui::GetStyle().FramePadding.x, cur.y),
            UI::Color::Border(), 1.0f);
    }
    ImGui::Dummy(ImVec2(nodeW, 2));

    auto textField = [&](const char* key, const char* def, const char* label) {
        const std::string bkey = std::to_string(node.id) + "|" + key;
        auto& buf = m_StringBufs[bkey];
        if (buf.empty())
        {
            const std::string v = PropValue(node, key, def);
            buf.assign(512, 0);
            std::snprintf(buf.data(), buf.size(), "%s", v.c_str());
        }
        ImGui::TextDisabled("%s", label);
        ImGui::SetNextItemWidth(nodeW - 12.0f);
        if (ImGui::InputText(("##" + bkey).c_str(), buf.data(), buf.size()))
        {
            node.props[key] = buf.data();
            MarkDirty();
        }
    };
    auto intField = [&](const char* key, int def, const char* label) {
        int v = std::atoi(PropValue(node, key, std::to_string(def)).c_str());
        ImGui::TextDisabled("%s", label);
        ImGui::SetNextItemWidth(nodeW - 12.0f);
        if (ImGui::InputInt(("##" + std::to_string(node.id) + key).c_str(), &v, 0, 0))
        {
            node.props[key] = std::to_string(v);
            MarkDirty();
        }
    };

    auto nameField = [&]() {
        const std::string bkey = std::to_string(node.id) + "|name";
        auto& buf = m_StringBufs[bkey];
        if (buf.empty())
        {
            buf.assign(128, 0);
            std::snprintf(buf.data(), buf.size(), "%s", node.name.c_str());
        }
        ImGui::TextDisabled("name");
        ImGui::SetNextItemWidth(nodeW - 12.0f);
        if (ImGui::InputText(("##" + bkey).c_str(), buf.data(), buf.size()))
        {
            node.name = buf.data();
            MarkDirty();
        }
    };

    if (node.type == VideoNodeType::Stream)
    {
        const auto sit = m_Streams.find(node.stream);
        ImGui::TextDisabled("%s", sit == m_Streams.end() ? "source not found" : sit->second.GetUrl().c_str());
    }
    else if (node.type == VideoNodeType::Sink)
    {
        nameField();
        if (node.role == "record")
        {
            textField("path", "recordings", "path");
            intField("split_sec", 0, "split_sec");
        }
        else
        {
            intField("slot", 0, "slot");
        }
    }
    else
    {
        if (node.props.empty())
        {
            ImGui::TextDisabled("no overrides");
        }
        else
        {
            for (const auto& kv : node.props)
                textField(kv.first.c_str(), kv.second.c_str(), kv.first.c_str());
        }
    }

    ImGui::Dummy(ImVec2(nodeW, 4));
    if (node.type != VideoNodeType::Stream)
    {
        ed::BeginPin(InputPin(node.id), ed::PinKind::Input);
        ImGui::TextDisabled("  in");
        ed::EndPin();
    }
    if (node.type != VideoNodeType::Sink)
    {
        ed::BeginPin(OutputPin(node.id), ed::PinKind::Output);
        ImGui::TextDisabled("  out");
        ed::EndPin();
    }
    ImGui::Dummy(ImVec2(nodeW, 6));
    ImGui::PopID();
    ed::EndNode();
    ed::PopStyleColor(4);
}
std::string VideoGraphEditor::SerializeSelection() const
{
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "video_nodes";
    out << YAML::Key << "nodes" << YAML::Value << YAML::BeginSeq;
    for (const auto& n : m_Graph.nodes)
    {
        if (!ed::IsNodeSelected(ed::NodeId(n.id)))
            continue;
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << n.id;
        out << YAML::Key << "kind" << YAML::Value << (int)n.type;
        out << YAML::Key << "stream" << YAML::Value << n.stream;
        out << YAML::Key << "factory" << YAML::Value << n.factory;
        out << YAML::Key << "role" << YAML::Value << n.role;
        out << YAML::Key << "x" << YAML::Value << n.x;
        out << YAML::Key << "y" << YAML::Value << n.y;
        out << YAML::Key << "props" << YAML::Value << YAML::BeginMap;
        for (const auto& kv : n.props) out << YAML::Key << kv.first << YAML::Value << kv.second;
        out << YAML::EndMap << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::Key << "links" << YAML::Value << YAML::BeginSeq;
    for (const auto& l : m_Graph.links)
    {
        const VideoNode* a = m_Graph.FindNode(l.from);
        const VideoNode* b = m_Graph.FindNode(l.to);
        if (!a || !b || !ed::IsNodeSelected(ed::NodeId(a->id)) || !ed::IsNodeSelected(ed::NodeId(b->id)))
            continue;
        out << YAML::BeginMap << YAML::Key << "from" << YAML::Value << l.from
            << YAML::Key << "to" << YAML::Value << l.to << YAML::EndMap;
    }
    out << YAML::EndSeq << YAML::EndMap;
    // 加上 graph/version 包装（与 logic 的剪贴板格式一致）
    return nodecanvas::EncodeClipboard("video", YAML::Load(out.c_str()));
}

void VideoGraphEditor::CutSelection()
{
    if (IsRunning())
        return;
    m_Graph.nodes.erase(std::remove_if(m_Graph.nodes.begin(), m_Graph.nodes.end(),
        [&](const VideoNode& n) { return ed::IsNodeSelected(ed::NodeId(n.id)); }), m_Graph.nodes.end());
    m_Graph.links.erase(std::remove_if(m_Graph.links.begin(), m_Graph.links.end(),
        [&](const VideoLink& l) { return !m_Graph.FindNode(l.from) || !m_Graph.FindNode(l.to); }),
        m_Graph.links.end());
    m_Selected = 0;
    MarkDirty();
}



std::string VideoGraphEditor::CaptureState() const
{
    return m_Graph.ToText();
}

void VideoGraphEditor::RestoreState(const std::string& state)
{
    m_Graph.LoadFromText(state, nullptr);
    m_Selected = 0;
    m_StringBufs.clear();
    QueueNodePositions();
    MarkDirty();
}

ImVec2 VideoGraphEditor::GetNodePosition(int id) const
{
    const VideoNode* n = m_Graph.FindNode(id);
    return n ? ImVec2(n->x, n->y) : ImVec2(0, 0);
}

void VideoGraphEditor::SetNodePosition(int id, ImVec2 pos)
{
    for (auto& n : m_Graph.nodes)
    {
        if (n.id != id) continue;
        n.x = pos.x;
        n.y = pos.y;
        m_Canvas.SetNodePosition(id, pos);
        return;
    }
}

int VideoGraphEditor::CreateNodeFromClipboard(const YAML::Node& yn, int oldId, ImVec2 pos)
{
    if (!yn.IsMap() || !yn["kind"])
        return 0;
    int nextId = 1;
    for (const auto& n : m_Graph.nodes)
        nextId = std::max(nextId, n.id + 1);
    VideoNode n;
    n.id = nextId;
    n.type = (VideoNodeType)yn["kind"].as<int>();
    n.stream = yn["stream"] ? yn["stream"].as<std::string>() : "";
    n.factory = yn["factory"] ? yn["factory"].as<std::string>() : "";
    n.role = yn["role"] ? yn["role"].as<std::string>() : "";
    n.name.clear();
    n.x = pos.x;
    n.y = pos.y;
    if (yn["props"] && yn["props"].IsMap())
        for (auto it : yn["props"])
            n.props[it.first.as<std::string>()] = it.second.as<std::string>();
    m_Graph.nodes.push_back(std::move(n));
    // 创建时就登记坐标（未注册节点会建占位），粘贴第一帧即落在鼠标处
    m_Canvas.SetNodePosition(nextId, pos);
    return nextId;
}

void VideoGraphEditor::CreateLinkFromClipboard(const YAML::Node& yl,
    const std::map<int, int>& remap)
{
    if (!yl.IsMap() || !yl["from"] || !yl["to"])
        return;
    const auto a = remap.find(yl["from"].as<int>());
    const auto b = remap.find(yl["to"].as<int>());
    if (a != remap.end() && b != remap.end())
        m_Graph.links.push_back({ a->second, b->second });
}

bool VideoGraphEditor::PasteSelection(const std::string& yaml)
{
    if (IsRunning() || yaml.empty())
        return false;
    ed::ClearSelection();
    // 与 logic 共用同一条粘贴实现（解码 + PasteNodes + 鼠标位置）
    const bool ok = nodecanvas::PasteFromText(*this, m_Canvas, "video", yaml);
    if (!ok)
        return false;
    QueueNodePositions();
    MarkDirty();
    return true;
}


void VideoGraphEditor::DrawCanvas(){
    if (!m_MoveCapture && ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        BeginMoveCapture();
        m_MoveCapture = true;
    }
    m_Canvas.Begin("video_canvas");
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right))
    {
        m_RightPressNode = (int)ed::GetHoveredNode().Get();
        m_RightPressPos = ImGui::GetMousePos();
        m_RightDragged = false;
    }
    if (ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        const ImVec2 d = ImGui::GetMousePos() - m_RightPressPos;
        if (std::fabs(d.x) > 3.0f || std::fabs(d.y) > 3.0f)
            m_RightDragged = true;
    }
    if (!IsRunning() && !ImGui::GetIO().WantTextInput &&
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D))
        DuplicateSelectedNodes();
    nodecanvas::HandleCommonShortcuts(*this,
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows),
        ImGui::GetIO().WantTextInput);

    for (auto& n : m_Graph.nodes)
    {
        DrawNode(n);
        if (ed::IsNodeSelected(ed::NodeId(n.id)))
            m_Selected = n.id;
    }
    // 节点拖动交给 node editor 原生逻辑：右键拖动，左键选择

    for (const auto& l : m_Graph.links)
        ed::Link(LinkOf(l.from, l.to), OutputPin(l.from), InputPin(l.to), ImVec4(0.55f, 0.70f, 0.95f, 1.0f), 2.0f);


    // 粘贴时节点还没注册到 node editor，等这一帧节点创建后再选中

    // 节点都画完再 fit，否则首帧内容矩形为空
    if (m_NavRequest)
    {
        ed::NavigateToContent(0.2f);
        m_NavRequest = false;
    }


    // 和 logic 一样：左键点一个 pin，再左键点另一个 pin 完成连线；右键取消
    ed::PinId hoveredPin = ed::GetHoveredPin();
    const bool leftReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool rightClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    if (m_LinkSourcePin)
    {
        ImGui::GetWindowDrawList()->AddLine(m_LinkSourceMouse, ImGui::GetMousePos(),
            ImGui::ColorConvertFloat4ToU32(kStreamColor), 2.0f);
        if (leftReleased)
        {
            if (hoveredPin.Get())
            {
                ed::PinId a = ed::PinId(m_LinkSourcePin);
                ed::PinId b = hoveredPin;
                const bool aOut = IsOutputPin(a);
                const bool bOut = IsOutputPin(b);
                if (aOut == bOut)
                {
                    m_Status.Set(TR("Connection failed: must connect one output to one input"), true);
                }
                else
                {
                    const int from = aOut ? NodeOfPin(a) : NodeOfPin(b);
                    const int to = aOut ? NodeOfPin(b) : NodeOfPin(a);
                    std::string why;
                    if (CheckNewLink(from, to, why))
                    {
                        Transact([&] { m_Graph.links.push_back({ from, to }); });
                        MarkDirty();
                    }
                    else
                    {
                        m_Status.Set(TR("Connection failed: ") + why, true);
                    }
                }
            }
            m_LinkSourcePin = 0;
        }
        else if (rightClicked)
        {
            m_LinkSourcePin = 0;
        }
    }
    else if (hoveredPin.Get() && leftReleased)
    {
        m_LinkSourcePin = hoveredPin.Get();
        m_LinkSourceMouse = ImGui::GetMousePos();
    }
    // 删除
    HandleDeletes();
    // 兜底：节点已选中但焦点在节点内空白处时，Delete 也删
    if (m_Selected && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete))
        DeleteNode(m_Selected);

    ed::NodeId ctxNode = 0;
    ed::LinkId ctxLink = 0;
    ImVec2 bgCanvasPos(0.0f, 0.0f);
    bool showNodeCtx = false, showLinkCtx = false, showBgCtx = false;
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !m_RightDragged)
    {
        const ed::NodeId hoverNode = ed::GetHoveredNode();
        const ed::LinkId hoverLink = ed::GetHoveredLink();
        if (m_RightPressNode)
        {
            m_CtxNodeId = m_RightPressNode;
            showNodeCtx = true;
        }
        else if (hoverNode.Get())
        {
            m_CtxNodeId = (int)hoverNode.Get();
            showNodeCtx = true;
        }
        else if (hoverLink.Get())
        {
            m_CtxLinkId = hoverLink.Get();
            showLinkCtx = true;
        }
        else
        {
            m_CtxCanvasPos = ed::ScreenToCanvas(m_RightPressPos);
            bgCanvasPos = m_CtxCanvasPos;
            showBgCtx = true;
        }
        m_RightPressNode = 0;
    }

    m_Canvas.End();
    // 连续编辑（拖拽/改参数）按交互边界成事务
    TickEditScope(ImGui::IsAnyItemActive() ||
        ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseDown(ImGuiMouseButton_Right));


    HandleClipboard(m_Path);

    if (m_MoveCapture && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        m_MoveCapture = false;
        EndMoveCapture();   // 只把坐标写回数据；撤销由 TickEditScope 的快照负责
    }
    m_Canvas.Release();

    // 运行/模拟已移到标题栏工具栏
    // 右键菜单放在编辑器上下文之外，避免 ImGui 窗口栈与 node editor 交错
    if (showNodeCtx)
        ImGui::OpenPopup("##video_node_ctx");
    if (showLinkCtx)
        ImGui::OpenPopup("##video_link_ctx");
    if (showBgCtx)
        ImGui::OpenPopup("##video_bg_ctx");
    if (ImGui::BeginPopup("##video_node_ctx"))
    {
        ImGui::TextDisabled(TR("Node %d"), m_CtxNodeId);
        if (ImGui::MenuItem(TR("Delete Node")))
            DeleteNode(m_CtxNodeId);
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##video_link_ctx"))
    {
        if (ImGui::MenuItem(TR("Delete Link")))
        {
            auto it = std::find_if(m_Graph.links.begin(), m_Graph.links.end(),
                [&](const VideoLink& l) {
                    return (unsigned long long)LinkOf(l.from, l.to).Get() == m_CtxLinkId;
                });
            if (it != m_Graph.links.end())
                RemoveLinkWithCommand(it->from, it->to);
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopup("##video_bg_ctx"))
    {
        // 与 logic 的 AddNode 一致：用点击菜单项时的鼠标位置（画布坐标）
        const ImVec2 addPos = m_Canvas.ScreenToCanvas(ImGui::GetMousePos());
        if (ImGui::MenuItem(TR("Add Preview")))
            AddSinkNode("preview", addPos.x, addPos.y);
        if (ImGui::MenuItem(TR("Add Record")))
            AddSinkNode("record", addPos.x, addPos.y);
        if (!m_StreamNames.empty() && ImGui::BeginMenu(TR("Add Stream")))
        {
            for (const auto& s : m_StreamNames)
                if (ImGui::MenuItem(s.c_str()))
                    AddStreamNode(s, addPos.x, addPos.y);
            ImGui::EndMenu();
        }
        bool hasCompositor = false;
        for (const auto& n : m_Graph.nodes)
            if (n.type == VideoNodeType::Element && n.factory == "compositor")
                hasCompositor = true;
        if (!hasCompositor && ImGui::MenuItem(TR("Add Compositor")))
            AddElementNode("compositor", addPos.x, addPos.y);
        if (ImGui::MenuItem(TR("Add Flip / Rotate")))
        {
            AddElementNode("videoflip", addPos.x, addPos.y);
            if (!m_Graph.nodes.empty())
            {
                m_Graph.nodes.back().props["method"] = "none";
                MarkDirty();
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(TR("Fit to Canvas")))
            m_NavRequest = true;
        ImGui::EndPopup();
    }
}
std::string VideoGraphEditor::PropValue(const VideoNode& node, const char* key, const std::string& def) const
{
    const auto it = node.props.find(key);
    return it == node.props.end() ? def : it->second;
}

// ==========================================================================
//  NodeGraphEditor 钩子
// ==========================================================================
bool VideoGraphEditor::NodeExists(int id) const
{
    return m_Graph.FindNode(id) != nullptr;
}

void VideoGraphEditor::ForEachNodeId(const std::function<void(int)>& fn) const
{
    for (const auto& n : m_Graph.nodes)
        fn(n.id);
}

void VideoGraphEditor::ForEachLinkEditorId(const std::function<void(int)>& fn) const
{
    for (const auto& l : m_Graph.links)
        fn((int)LinkOf(l.from, l.to).Get());
}

void VideoGraphEditor::OnSelectionCleared()
{
    m_Selected = 0;
}
void VideoGraphEditor::OnNodePositionSet(int id, ImVec2 pos)
{
    if (IsRunning()) return;
    for (auto& n : m_Graph.nodes)
    {
        if (n.id != id) continue;
        n.x = pos.x;
        n.y = pos.y;
        return;
    }
}

void VideoGraphEditor::ApplyNodeMoves(const std::vector<nodecanvas::NodeMove>& moves)
{
    if (IsRunning()) return;
    for (const auto& mv : moves)
    {
        for (auto& n : m_Graph.nodes)
        {
            if (n.id != mv.id) continue;
            n.x = mv.after.x;
            n.y = mv.after.y;
            break;
        }
    }
    MarkDirty();
}
void VideoGraphEditor::RemoveNode(int id)
{
    if (IsRunning()) return;
    m_Graph.nodes.erase(std::remove_if(m_Graph.nodes.begin(), m_Graph.nodes.end(),
        [id](const VideoNode& n) { return n.id == id; }), m_Graph.nodes.end());
    m_Graph.links.erase(std::remove_if(m_Graph.links.begin(), m_Graph.links.end(),
        [id](const VideoLink& l) { return l.from == id || l.to == id; }), m_Graph.links.end());
    if (m_Selected == id)
        m_Selected = 0;
    m_StringBufs.clear();
    MarkDirty();
}

void VideoGraphEditor::RemoveLinkById(uint64_t linkId)
{
    if (IsRunning()) return;
    m_Graph.links.erase(std::remove_if(m_Graph.links.begin(), m_Graph.links.end(),
        [linkId](const VideoLink& l) { return (uint64_t)LinkOf(l.from, l.to).Get() == linkId; }),
        m_Graph.links.end());
    MarkDirty();
}
bool VideoGraphEditor::IsReadOnly() const
{
    return IsRunning();
}

