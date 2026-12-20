// ============================================================================
// File   : Robot-UI/src/ui/editors/VideoGraphCanvas.cpp
// Module : UI / Editors
// Brief  : 实现视频处理图画布编辑、流文件关联、撤销重做及运行启停控制
// Details:
//   - 实现 VideoGraphEditor 图文件读写、DocumentSession 撤销重做与自动保存调度
//   - 扫描 .stream 文件并响应流重命名，依托 ax::NodeEditor 绘制节点与引脚连线
//   - 支持节点增删复制、可选 YAML 面板显示、运行态只读锁定及 StartRuntime 启停
// ============================================================================
#include "ui/editors/VideoGraphCanvas.h"
#include "platform/FileService.h"
#include "runtime/bus/RuntimeMode.h"
#include "core/ClipboardService.h"
#include "document/Command.h"
#include "ui/canvas/NodeCanvasCommands.h"
#include "platform/SaveService.h"
#include <yaml-cpp/yaml.h>
#include <tuple>
#include "runtime/video/VideoRuntime.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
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

// ----------------------------------------------------------------------------
// 匿名辅助区：颜色与图元 ID 映射
// ----------------------------------------------------------------------------
namespace
{
    const ImVec4 kStreamColor(0.30f, 0.55f, 0.95f, 1.0f);
    const ImVec4 kElementColor(0.72f, 0.74f, 0.80f, 1.0f);
    const ImVec4 kSinkColor(0.35f, 0.82f, 0.55f, 1.0f);

    constexpr uintptr_t kPinIdBase = 1000000;
    constexpr uintptr_t kLinkIdBase = 20000000;
    // 按偏移基址与奇偶位规则在节点编号和 NodeEditor 引脚 ID 间映射
    ed::PinId  InputPin(int nodeId) { return ed::PinId(kPinIdBase + (uintptr_t)nodeId * 2); }
    ed::PinId  OutputPin(int nodeId) { return ed::PinId(kPinIdBase + (uintptr_t)nodeId * 2 + 1); }
    int        NodeOfPin(ed::PinId pin) { return (pin.Get() >= kPinIdBase) ? (int)((pin.Get() - kPinIdBase) / 2) : 0; }
    bool       IsOutputPin(ed::PinId pin) { return (pin.Get() >= kPinIdBase) && (((pin.Get() - kPinIdBase) % 2) == 1); }
    ed::LinkId LinkOf(int from, int to) { return ed::LinkId(kLinkIdBase + (uintptr_t)from * 10000 + (uintptr_t)to); }
}

// ----------------------------------------------------------------------------
// 生命周期与文档加载
// ----------------------------------------------------------------------------
// 构造编辑器并绑定命令历史回调以同步通知与会话压栈
VideoGraphEditor::VideoGraphEditor()
{
    SetHistorySink([this](std::unique_ptr<ICommand> cmd) {
        NotifyHistoryPushed();
        m_Session.PushCommand(std::move(cmd));
    });
}
// 注销文件面板与自动保存并在存在未保存修改时立即落盘
VideoGraphEditor::~VideoGraphEditor()
{
    filepanel::Forget(m_Owner);
    filepanel::CancelAutoSaveFor(m_Owner);
    if (m_Session.Dirty())
        SaveNow();
}
// 打开视频图文件，初始化目录与环境调试选项并加载流与图数据
void VideoGraphEditor::Open(const std::string& path)
{
    m_Path = path;
    m_Session.Open(path);
    m_Dir = FileService::PathToUtf8(fs::u8path(path).parent_path());
    m_Window.RequestDock();
    // 通过环境变量控制 YAML 面板、自动运行与默认选中节点以支持调试和自动化
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_AutoRun = (std::getenv("ROBOTUI_VIDEO_EDITOR_AUTORUN") != nullptr);
    ScanStreams();
    if (Load())
        m_Open = true;
    if (const char* sel = std::getenv("ROBOTUI_VIDEO_SELECT"))
        m_Selected = std::atoi(sel);
}
// 扫描当前目录下所有 .stream 文件并按名称排序缓存流配置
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
        const std::string name = FileService::PathToUtf8(e.path().stem());
        m_StreamNames.push_back(name);
        LiveStream ls;
        if (LoadStreamFile(FileService::PathToUtf8(e.path()), ls))
            m_Streams[name] = ls;
    }
    std::sort(m_StreamNames.begin(), m_StreamNames.end());
}
// 同步更新图节点引用、流缓存键名及流名称列表并标记文档已修改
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
// 加载视频图文件，迁移旧版布局坐标并重置会话快照与撤销历史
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
    // 缺少内置坐标的节点优先从 .layout 文件恢复，否则按双列网格自动排布
    std::map<int, ImVec2> legacyPos;
    {
        std::ifstream lf(std::filesystem::u8path(m_Path + ".layout"), std::ios::binary);
        int id = 0, x = 0, y = 0;
        while (lf >> id >> x >> y)
            legacyPos[id] = ImVec2((float)x, (float)y);
    }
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

// ----------------------------------------------------------------------------
// 脏状态、撤销重做与持久化
// ----------------------------------------------------------------------------
// 标记会话为已修改并向文件面板注册自动保存回调
void VideoGraphEditor::MarkDirty()
{
    m_Session.MarkDirty();
    filepanel::ScheduleAutoSaveFor(m_Owner, [this]() { return SaveNow(); });
}
// 执行一步撤销，按命令模式或文本快照恢复图状态与节点位置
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
// 执行一步重做，按命令模式或文本快照前进图状态与节点位置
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
// 取消自动保存、按需停止占用的运行时预览并在脏状态下保存后关闭编辑器
void VideoGraphEditor::Close()
{
    filepanel::CancelAutoSaveFor(m_Owner);
    // 仅当当前编辑器持有预览所有权时停止运行时，防止误停其他实例
    if (m_Runtime && m_Runtime->IsPreviewOwner(this) && m_StopRuntime)
    {
        m_StopRuntime();
        m_Runtime->Stop();
    }
    if (m_Session.Dirty())
        SaveNow();
    m_Open = false;
}
// 弹出另存为路径对话框并切换当前路径、流目录与会话上下文后保存
void VideoGraphEditor::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Video (*.video)|*.video||", "video");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    m_Dir = FileService::PathToUtf8(fs::u8path(picked).parent_path());
    m_StringBufs.clear();
    ScanStreams();
    if (SaveNow())
        m_Status.Set(TR("Saved as ") + FileService::PathToUtf8(fs::u8path(picked).filename()));
}
// 将图序列化为带末尾换行的文本并提交至会话执行保存
bool VideoGraphEditor::SaveNow()
{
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

// ----------------------------------------------------------------------------
// 图节点与连线编辑操作
// ----------------------------------------------------------------------------
// 在非运行状态下通过事务命令删除指定起止节点间的连线
void VideoGraphEditor::RemoveLinkWithCommand(int from, int to)
{
    if (IsRunning())
        return;
    Transact([&] { RemoveLinkById((uint64_t)LinkOf(from, to).Get()); });
}
// 复制选中节点及其内部连线，重映射新 ID 与偏移坐标后通过事务提交
void VideoGraphEditor::DuplicateSelectedNodes()
{
    std::vector<int> selected;
    for (const auto& n : m_Graph.nodes)
        if (ed::IsNodeSelected(ed::NodeId(n.id)))
            selected.push_back(n.id);
    if (selected.empty())
        return;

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
    // 仅复制起止节点均在选区内的连线，避免与原节点产生多余连接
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

// 将图内所有节点坐标刷新至画布待应用位置队列
void VideoGraphEditor::QueueNodePositions()
{
    m_Canvas.Pending().Clear();
    for (const auto& n : m_Graph.nodes)
        m_Canvas.Pending().Set(n.id, ImVec2(n.x, n.y));
}

// 在非运行状态下通过事务向图与画布提交新节点并标记已修改
void VideoGraphEditor::CommitAddNode(const VideoNode& node)
{
    if (IsRunning())
        return;
    const int id = node.id;
    Transact([&] {
        m_Graph.nodes.push_back(node);
        m_Canvas.SetNodePosition(id, ImVec2(node.x, node.y));
    });
    QueueNodePositions();
    MarkDirty();
}
// 分配递增节点 ID 并创建指定工厂类型的 Element 节点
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
// 分配递增节点 ID 并创建绑定指定流名称的 Stream 节点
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
// 分配递增节点 ID 并创建指定角色的 Sink 输出节点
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
// 在非运行状态下通过事务命令删除指定节点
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

// ----------------------------------------------------------------------------
// 主界面绘制与外部变更同步
// ----------------------------------------------------------------------------
// 绘制视频图编辑器窗口、画布与可选 YAML 面板，并处理保存轮询及外部重载
void VideoGraphEditor::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    const fs::path p = fs::u8path(m_Path);
    char title[512];
    std::snprintf(title, sizeof(title), "%s%s###video:%s",
        m_Session.Dirty() ? "* " : "", FileService::PathToUtf8(p.filename()).c_str(), m_Path.c_str());
    // ImGui 窗口折叠或不可见时仍须调用 ImGui::End 保持窗口栈配对
    if (!filepanel::BeginDocumentWindow(m_Owner, title, &m_Open, m_Window, ImVec2(1400, 860)))
    {
        ImGui::End();
        return;
    }

    if (m_AutoRun)
    {
        m_AutoRun = false;
        StartRuntime();
    }

    const float avail = ImGui::GetContentRegionAvail().x;
    const float yamlW = m_ShowYaml ? 380.0f : 0.0f;
    const float canvasW = avail - yamlW - (m_ShowYaml ? 8.0f : 0.0f);
    // 禁用子窗口滚动条与滚轮滚动，避免干扰 NodeEditor 画布平移与缩放
    ImGui::BeginChild("##video_canvas", ImVec2(canvasW, 0), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        const ImVec2 cp = ImGui::GetWindowPos();
        const ImVec2 cs = ImGui::GetWindowSize();
        uitargets::Set("video.canvas", cp, ImVec2(cp.x + cs.x, cp.y + cs.y));
    }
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
        // 使用静态字符串承接只读多行文本框，多实例同帧绘制时会共享该缓冲区
        static std::string yamlBuf;
        yamlBuf = m_Graph.ToText();
        ImGui::InputTextMultiline("##video_yaml_text", yamlBuf.data(), yamlBuf.size() + 1,
            ImVec2(-1, -1), ImGuiInputTextFlags_ReadOnly);
        ImGui::EndChild();
    }

    m_Session.Edited(m_Graph.ToText());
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
    // 检测到磁盘外部修改时仅在无未保存变更时自动重载，避免覆盖当前编辑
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

// ----------------------------------------------------------------------------
// 文件重命名与运行时启停控制
// ----------------------------------------------------------------------------
// 响应外部文件重命名，同步更新文档路径、会话绑定与所在目录
void VideoGraphEditor::OnFileRenamed(const std::string& newPath)
{
    m_Path = newPath;
    m_Session.Open(newPath);
    m_Dir = FileService::PathToUtf8(fs::u8path(newPath).parent_path());
    m_Status.Set(TR("File name updated"));
}
// 根据全局 VideoRuntime 运行状态切换启动或停止视频管线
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
// 重新加载最新流配置文件并启动视频运行时及当前编辑器的预览输出
void VideoGraphEditor::StartRuntime()
{
    std::map<std::string, LiveStream> streams;
    // 启动前从磁盘重新读取各 .stream 文件，确保运行时使用最新流配置参数
    for (const auto& name : m_StreamNames)
    {
        LiveStream ls;
        if (LoadStreamFile(FileService::PathToUtf8(fs::u8path(m_Dir) / fs::u8path(name + ".stream")), ls))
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

// ----------------------------------------------------------------------------
// 节点绘制与属性编辑
// ----------------------------------------------------------------------------
// 绘制单个视频节点卡片，含标题栏、分类属性输入控件、引脚及 uitargets 区域上报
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
    // 必须在 BeginNode 之后应用待生效的节点坐标并清除挂起状态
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

    // 以节点 ID 与属性键缓存定长字符缓冲，供 ImGui::InputText 跨帧复用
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
        ImGui::TextDisabled("%s", TR("name"));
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
        ImGui::TextDisabled("%s", sit == m_Streams.end() ? TR("source not found") : sit->second.GetUrl().c_str());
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
            ImGui::TextDisabled("%s", TR("no overrides"));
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
    // 在 EndNode 后读取有效节点尺寸并转换到屏幕坐标以注册 uitargets 区域
    {
        const ImVec2 nPos = ed::GetNodePosition(ed::NodeId(node.id));
        const ImVec2 nSz = ed::GetNodeSize(ed::NodeId(node.id));
        if (nSz.x > 10.0f && nSz.y > 10.0f)
        {
            const ImVec2 sMin = ed::CanvasToScreen(nPos);
            const ImVec2 sMax = ed::CanvasToScreen(ImVec2(nPos.x + nSz.x, nPos.y + nSz.y));
            if (node.type == VideoNodeType::Stream)
                uitargets::Set("video.node.stream", sMin, sMax);
            else if (node.type == VideoNodeType::Sink)
                uitargets::Set("video.node.preview", sMin, sMax);
        }
    }
}

// ----------------------------------------------------------------------------
// 剪贴板序列化与状态快照
// ----------------------------------------------------------------------------
// 将选中节点及两端均被选中的连线序列化为 video 剪贴板 YAML 文本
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
    return nodecanvas::EncodeClipboard("video", YAML::Load(out.c_str()));
}

// 非运行态下删除所有选中节点及其关联断链并标记文档为脏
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

// 导出当前 VideoGraph 的文本快照供状态历史记录使用
std::string VideoGraphEditor::CaptureState() const
{
    return m_Graph.ToText();
}

// 从文本快照恢复 VideoGraph 并重置选中态、输入缓冲与节点位置队列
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

// 同步更新指定节点在 VideoGraph 模型与 NodeCanvasView 中的位置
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

// 依据剪贴板 YAML 节点数据分配新 ID 并创建 VideoNode，同步至画布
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
    m_Canvas.SetNodePosition(nextId, pos);
    return nextId;
}

// 根据旧新节点 ID 映射表将剪贴板连线重建到当前图中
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

// 非运行态下清空现有选择并从 YAML 文本粘贴节点与连线
bool VideoGraphEditor::PasteSelection(const std::string& yaml)
{
    if (IsRunning() || yaml.empty())
        return false;
    ed::ClearSelection();
    const bool ok = nodecanvas::PasteFromText(*this, m_Canvas, "video", yaml);
    if (!ok)
        return false;
    QueueNodePositions();
    MarkDirty();
    return true;
}

// ----------------------------------------------------------------------------
// 画布主渲染与交互循环
// ----------------------------------------------------------------------------
// 绘制节点画布并处理快捷键、引脚连线、节点删除及三类右键上下文菜单
void VideoGraphEditor::DrawCanvas(){
    if (!m_MoveCapture && ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        BeginMoveCapture();
        m_MoveCapture = true;
    }
    m_Canvas.Begin("video_canvas");
    // 按下右键时锁定悬停节点与起点坐标，移动超过 3 像素则视为拖拽并抑制右键菜单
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

    for (const auto& l : m_Graph.links)
        ed::Link(LinkOf(l.from, l.to), OutputPin(l.from), InputPin(l.to), ImVec4(0.55f, 0.70f, 0.95f, 1.0f), 2.0f);

    if (m_NavRequest)
    {
        ed::NavigateToContent(0.2f);
        m_NavRequest = false;
    }

    ed::PinId hoveredPin = ed::GetHoveredPin();
    const bool leftReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool rightClicked = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    // 通过两次左键释放完成引脚连线，右键可取消，松开时校验方向及 CheckNewLink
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
    HandleDeletes();
    if (m_Selected && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete))
        DeleteNode(m_Selected);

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
            showBgCtx = true;
        }
        m_RightPressNode = 0;
    }

    m_Canvas.End();
    TickEditScope(ImGui::IsAnyItemActive() ||
        ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
        ImGui::IsMouseDown(ImGuiMouseButton_Right));

    HandleClipboard(m_Path);

    if (m_MoveCapture && !ImGui::IsMouseDown(ImGuiMouseButton_Right))
    {
        m_MoveCapture = false;
        EndMoveCapture();
    }
    m_Canvas.Release();

    // 右键弹窗需在 m_Canvas.End 与 Release 之后打开并绘制，避免落入画布作用域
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
        // 图中已存在 compositor 节点时隐藏添加入口，防止重复添加合成器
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

// ----------------------------------------------------------------------------
// 图查询、回调与修改辅助
// ----------------------------------------------------------------------------
std::string VideoGraphEditor::PropValue(const VideoNode& node, const char* key, const std::string& def) const
{
    const auto it = node.props.find(key);
    return it == node.props.end() ? def : it->second;
}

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
// 响应画布位置回调更新模型节点坐标，运行期忽略修改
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

// 批量将 NodeMove 变更写回模型节点坐标并标脏，运行期禁止修改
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
// 非运行态下移除指定节点及关联连线，重置选中态并清空字符输入缓冲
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

// 非运行态下按编辑器连线 ID 删除匹配连线并标记文档为脏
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
