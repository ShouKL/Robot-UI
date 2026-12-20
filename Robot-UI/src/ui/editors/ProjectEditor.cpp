// ============================================================================
// File   : Robot-UI/src/ui/editors/ProjectEditor.cpp
// Module : UI / Editors
// Brief  : 实现 .rbt 工程工作区文件加载、编辑、序列化与持久化
// Details:
//   - RbtEditorPanel::Load/Deserialize/Serialize 读写 YAML 格式工程配置
//   - 通过 Touch 与 LambdaCommand 接入 DocumentSession 撤销重做及自动保存
//   - Draw 与 DrawList 渲染引用文件列表并支持工作区路径剪贴板粘贴校验
// ============================================================================
#include "ui/editors/ProjectEditor.h"
#include "platform/FileService.h"
#include "core/ClipboardService.h"
#include "document/Command.h"
#include "platform/SaveService.h"
#include "ui/common/Style.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

// ----------------------------------------------------------------------------
// UTF-8 路径辅助函数
// ----------------------------------------------------------------------------
namespace
{
    // 将文件系统路径转为 UTF-8 编码的 std::string，兼容 C++20 的 char8_t
    std::string Utf8Of(const fs::path& p)
    {
        const auto u = p.u8string();
        return std::string(u.begin(), u.end());
    }
}

// ----------------------------------------------------------------------------
// 工程打开、加载与 YAML 序列化
// ----------------------------------------------------------------------------
// 打开指定路径的工程文件，请求停靠聚焦并重置会话历史后加载内容
void RbtEditorPanel::Open(const std::string& path)
{
    m_Path = path;
    m_Dir = Utf8Of(fs::u8path(path).parent_path());
    m_Open = true;
    m_Window.RequestDock();
    m_Window.RequestFocus();
    m_Session.Open(path);
    m_Session.ClearHistory();
    Load();
}

// 读取当前工程文件并反序列化，成功后刷新已提交快照与会话基线
bool RbtEditorPanel::Load()
{
    std::ifstream in(fs::u8path(m_Path));
    if (!in.is_open())
    {
        m_Status.Set(TR("Cannot open workspace file"), true);
        return false;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!Deserialize(text))
        return false;
    m_SelectedList = nullptr;
    m_SelectedRef.clear();
    // 以规范化序列化结果作为撤销与脏状态比对基线，并取消待定自动保存
    m_Committed = Serialize();
    m_Session.Loaded(m_Committed);
    filepanel::CancelAutoSaveFor(this);
    return true;
}

// 解析 YAML 配置文本并更新工程名称、逻辑图、视频图与引用列表
bool RbtEditorPanel::Deserialize(const std::string& text)
{
    try
    {
        YAML::Node root = YAML::Load(text);
        // 兼容 project 根节点封装与顶层平铺结构，logic 缺失时回退至旧键 graph
        const YAML::Node p = root["project"] ? root["project"] : root;
        m_Name = p["name"] ? p["name"].as<std::string>() : FileService::PathToUtf8(fs::u8path(m_Path).stem());
        const YAML::Node logicNode = p["logic"] ? p["logic"] : p["graph"];
        m_Graph = logicNode ? logicNode.as<std::string>() : std::string();
        m_Video = p["video"] ? p["video"].as<std::string>() : std::string();
        m_Protocols.clear();
        m_Inputs.clear();
        m_Streams.clear();
        if (const YAML::Node a = p["protocols"]; a && a.IsSequence())
            for (const auto& x : a) m_Protocols.push_back(x.as<std::string>());
        if (const YAML::Node a = p["inputs"]; a && a.IsSequence())
            for (const auto& x : a) m_Inputs.push_back(x.as<std::string>());
        if (const YAML::Node a = p["streams"]; a && a.IsSequence())
            for (const auto& x : a) m_Streams.push_back(x.as<std::string>());
    }
    catch (const std::exception& e)
    {
        m_Status.Set(std::string(TR("Parse failed: ")) + e.what(), true);
        return false;
    }
    return true;
}

// 将当前工程配置序列化为 format 版本 5 的 YAML 文本，省略空可选字段
std::string RbtEditorPanel::Serialize() const
{
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "project" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "name" << YAML::Value << m_Name;
    out << YAML::Key << "format" << YAML::Value << 5;
    out << YAML::Key << "logic" << YAML::Value << m_Graph;
    if (!m_Video.empty())
        out << YAML::Key << "video" << YAML::Value << m_Video;
    if (!m_Protocols.empty())
    {
        // 引用列表以 YAML::Flow 行内数组格式输出以保持工程文件紧凑
        out << YAML::Key << "protocols" << YAML::Value << YAML::Flow << YAML::BeginSeq;
        for (const auto& x : m_Protocols) out << x;
        out << YAML::EndSeq;
    }
    if (!m_Inputs.empty())
    {
        out << YAML::Key << "inputs" << YAML::Value << YAML::Flow << YAML::BeginSeq;
        for (const auto& x : m_Inputs) out << x;
        out << YAML::EndSeq;
    }
    if (!m_Streams.empty())
    {
        out << YAML::Key << "streams" << YAML::Value << YAML::Flow << YAML::BeginSeq;
        for (const auto& x : m_Streams) out << x;
        out << YAML::EndSeq;
    }
    out << YAML::EndMap << YAML::EndMap;
    return std::string(out.c_str()) + "\n";
}

// ----------------------------------------------------------------------------
// 编辑快照、保存与撤销重做
// ----------------------------------------------------------------------------
// 生成序列化前后快照封装为 LambdaCommand 入栈，并标记脏状态调度自动保存
void RbtEditorPanel::Touch()
{
    const std::string after = Serialize();
    // 以序列化文本快照作为轻量撤销与重做载体，执行回调时同步刷新 m_Committed
    if (m_Committed.empty())
        m_Committed = after;
    const std::string before = m_Committed;
    auto apply = [this](const std::string& text) {
        if (Deserialize(text))
            m_Committed = text;
        };
    m_Session.PushCommand(std::make_unique<LambdaCommand>(
        [apply, before]() { apply(before); },
        [apply, after]() { apply(after); }));
    m_Committed = after;
    m_Session.MarkDirty();
    filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
}

// 弹出文件保存对话框选取新路径，重新绑定会话路径并立即保存
void RbtEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Workspace (*.rbt)|*.rbt||", "rbt");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Dir = Utf8Of(fs::u8path(picked).parent_path());
    m_Session.Open(picked);
    if (SaveNow())
        m_Status.Set(TR("Saved as ") + Utf8Of(fs::u8path(picked).filename()));
    else
        m_Status.Set(TR("Save As failed"), true);
}
// 校验逻辑图与所有引用文件存在性后提交异步保存，并取消自动保存
bool RbtEditorPanel::SaveNow()
{
    std::error_code ec;
    if (m_Graph.empty())
    {
        m_Status.Set(TR("Graph cannot be empty"), true);
        return false;
    }
    // 保存前强校验逻辑图及全部引用路径在磁盘存在，避免写入悬空工程引用
    if (!fs::exists(fs::u8path(m_Dir) / fs::u8path(m_Graph), ec))
    {
        m_Status.Set(TR("Graph file not found: ") + m_Graph, true);
        return false;
    }
    for (const auto* list : { &m_Protocols, &m_Inputs, &m_Streams })
        for (const auto& f : *list)
            if (!fs::exists(fs::u8path(m_Dir) / fs::u8path(f), ec))
            {
                m_Status.Set(TR("Referenced file not found: ") + f, true);
                return false;
            }

    // m_Session.Save 为异步落盘，返回非零代号仅表明写入请求已入队
    const uint64_t gen = m_Session.Save(DocumentKind::Rbt, Serialize());
    if (gen == 0)
    {
        m_Status.Set(TR("Write failed (file read-only?)"), true);
        return false;
    }
    filepanel::CancelAutoSaveFor(this);
    m_Status.Set(TR("Saving..."));
    return true;
}

// 执行会话撤销操作，按需反序列化文本快照并重新调度自动保存
void RbtEditorPanel::Undo()
{
    std::string text;
    bool command = false;
    if (!m_Session.Undo(Serialize(), text, command))
        return;
    // 命令型撤销已在 Undo 内通过回调恢复状态，仅纯文本快照撤销需在此反序列化
    if (command || Deserialize(text))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Undone"));
    }
}
// 执行会话重做操作，恢复目标工程状态并重新调度自动保存
void RbtEditorPanel::Redo()
{
    std::string text;
    bool command = false;
    if (!m_Session.Redo(Serialize(), text, command))
        return;
    if (command || Deserialize(text))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Redone"));
    }
}

// ----------------------------------------------------------------------------
// 界面渲染与剪贴板交互
// ----------------------------------------------------------------------------
// 绘制单类引用文件列表并维护选中列表指针与选中条目路径
void RbtEditorPanel::DrawList(const char* label, std::vector<std::string>& list, const char* ext)
{
    (void)ext;
    // 按分类标题压入 ImGui ID 栈，防止不同列表存在同名文件时产生控件 ID 冲突
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGui::Indent(14.0f);
    if (list.empty())
        ImGui::TextDisabled("—");
    for (const auto& item : list)
    {
        const bool selected = (m_SelectedList == &list && m_SelectedRef == item);
        if (ImGui::Selectable(item.c_str(), selected))
        {
            m_SelectedList = &list;
            m_SelectedRef = item;
        }
    }
    ImGui::Unindent(14.0f);
    ImGui::Dummy(ImVec2(0, 8));
    ImGui::PopID();
}

// 渲染工程编辑器窗口，处理外部变更重载、引用列表展示、剪贴板与保存轮询
void RbtEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    bool open = true;
    // 窗口标题附带 ###rbt 后缀固定 ImGui 内部标识，防止路径变化丢失停靠布局
    if (filepanel::BeginDocumentWindow(this,
        (Utf8Of(fs::u8path(m_Path).filename()) + "###rbt" + m_Path).c_str(),
        &open, m_Window, ImVec2(420, 320)))
    {
        // 仅当不存在未保存修改时自动重载外部磁盘变更，避免覆盖当前编辑状态
        if (!m_Session.Dirty() && m_Session.ExternalChanged())
        {
            if (Load())
            {
                m_Session.ExternalLoaded(Serialize());
                m_Status.Set(TR("Reloaded from disk"));
            }
        }

        ImGui::Dummy(ImVec2(0, 2));
        ImGui::TextUnformatted(m_Name.empty() ? Utf8Of(fs::u8path(m_Path).filename()).c_str() : m_Name.c_str());
        ImGui::Dummy(ImVec2(0, 8));

        auto ref = [&](const char* label, const std::string& file) {
            ImGui::TextDisabled("%s", label);
            ImGui::SameLine(64.0f);
            if (file.empty())
                ImGui::TextDisabled("—");
            else
            {
                std::error_code ec;
                // 实时检查引用文件在磁盘上的存在性，缺失路径以红色高亮警示
                const bool exists = fs::exists(fs::u8path(m_Dir) / fs::u8path(file), ec);
                if (exists)
                    ImGui::TextUnformatted(file.c_str());
                else
                    ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.5f, 1.0f), "%s", file.c_str());
            }
        };
        ref("逻辑图", m_Graph);
        ref("视频图", m_Video);

        ImGui::Dummy(ImVec2(0, 6));
        DrawList("协议", m_Protocols, ".protocol");
        DrawList("输入", m_Inputs, ".input");
        DrawList("图传", m_Streams, ".stream");

        {
            // 处理当前窗口剪贴板指令，工程引用以 type 为 rbt_ref 的 YAML 格式封装传递
            filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None; std::string reqText; filepanel::TakeClipboard(m_Path, req, reqText); const bool copy = req == filepanel::ClipboardRequest::Copy || req == filepanel::ClipboardRequest::Cut; const bool cut = req == filepanel::ClipboardRequest::Cut; const bool paste = req == filepanel::ClipboardRequest::Paste;
            if ((copy || cut) && m_SelectedList && !m_SelectedRef.empty())
            {
                YAML::Emitter out;
                out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "rbt_ref";
                out << YAML::Key << "path" << YAML::Value << m_SelectedRef << YAML::EndMap;
                clipboard::Set(out.c_str());
                filepanel::SetClipboardResult(true, cut ? "Cut workspace reference" : "Copied workspace reference");
                if (cut)
                {
                    auto& list = *m_SelectedList;
                    list.erase(std::remove(list.begin(), list.end(), m_SelectedRef), list.end());
                    m_SelectedRef.clear();
                    m_SelectedList = nullptr;
                    Touch();
                }
            }
            if (paste)
            {
                const std::string clip = reqText; if (!clip.empty())
                {
                    std::string path = clip;
                    // 优先解析 rbt_ref 结构化载荷，失败时回退为纯文本路径并去除尾部空白符
                    try
                    {
                        YAML::Node n = YAML::Load(clip);
                        if (clipboard::IsType(clip, "rbt_ref") && n["path"])
                            path = n["path"].as<std::string>();
                    }
                    catch (...) {}
                    while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' '))
                        path.pop_back();
                    if (!path.empty())
                    {
                        std::error_code ec;
                        const fs::path p = fs::u8path(path);
                        const fs::path abs = p.is_absolute() ? p : (fs::u8path(m_Dir) / p);
                        if (!fs::exists(abs, ec))
                        {
                            m_Status.Set(TR("Pasted reference does not exist"), true);
                            filepanel::SetClipboardResult(false, "Pasted reference does not exist");
                            path.clear();
                        }
                        // 绝对路径若位于工程目录下则转为 POSIX 风格相对路径，否则保留原路径
                        else if (p.is_absolute())
                        {
                            const fs::path rel = fs::relative(p, fs::u8path(m_Dir), ec);
                            if (!ec && !rel.empty() && rel.native().rfind(L"..", 0) != 0)
                            {
                                const auto u8 = rel.generic_u8string();
                                path.assign(u8.begin(), u8.end());
                            }
                        }
                    }
                    const std::string ext = FileService::PathToUtf8(fs::u8path(path).extension());
                    // 未选中列表时依扩展名自动归类，已选中列表时校验扩展名与当前分类匹配
                    if (!m_SelectedList && !path.empty())
                    {
                        if (ext == ".protocol") m_SelectedList = &m_Protocols;
                        else if (ext == ".input") m_SelectedList = &m_Inputs;
                        else if (ext == ".stream") m_SelectedList = &m_Streams;
                    }
                    if (!path.empty() && m_SelectedList)
                    {
                        const char* expected = m_SelectedList == &m_Protocols ? ".protocol"
                            : m_SelectedList == &m_Inputs ? ".input"
                            : m_SelectedList == &m_Streams ? ".stream" : "";
                        if (*expected && ext != expected)
                        {
                            m_Status.Set(TR("Pasted file type does not match the selected list"), true);
                            filepanel::SetClipboardResult(false,
                                "Pasted file type does not match the selected list");
                            path.clear();
                        }
                    }
                    if (!path.empty() && m_SelectedList &&
                        std::find(m_SelectedList->begin(), m_SelectedList->end(), path) == m_SelectedList->end())
                    {
                        m_SelectedList->push_back(path);
                        m_SelectedRef = path;
                        filepanel::SetClipboardResult(true, "Pasted workspace reference");
                        Touch();
                    }
                }
            }
        }
    }
    {
        bool ok = false;
        std::string err;
        // 在 End 前始终轮询异步保存结果，即使窗口折叠也能及时清理状态并刷新基线
        if (m_Session.Poll(ok, err))
        {
            if (ok)
                m_Status.Clear();
            else
                m_Status.Set(TR("Save failed: ") + err, true);
            if (ok)
                m_Committed = Serialize();
        }
    }
    ImGui::End();

    if (!open)
        m_Open = false;
    if (pOpen)
        *pOpen = m_Open;
}
