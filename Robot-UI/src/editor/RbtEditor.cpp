// ==========================================================================
// RbtEditor.cpp — .rbt 结构化编辑器
// ==========================================================================
#include "RbtEditor.h"
#include "../core/Clipboard.h"
#include "../core/Command.h"
#include "../io/SaveService.h"
#include "..\ui\Style.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace
{
    std::string Utf8Of(const fs::path& p)
    {
        const auto u = p.u8string();
        return std::string(u.begin(), u.end());
    }
}

void RbtEditorPanel::Open(const std::string& path)
{
    m_Path = path;
    m_Dir = Utf8Of(fs::u8path(path).parent_path());
    m_Open = true;
    m_Focus.Request();
    m_Session.Open(path);
    m_Session.ClearHistory();
    Load();
}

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
    m_Committed = Serialize();
    m_Session.Loaded(m_Committed);
    filepanel::CancelAutoSaveFor(this);
    return true;
}

bool RbtEditorPanel::Deserialize(const std::string& text)
{
    try
    {
        YAML::Node root = YAML::Load(text);
        const YAML::Node p = root["project"] ? root["project"] : root;
        m_Name = p["name"] ? p["name"].as<std::string>() : fs::u8path(m_Path).stem().string();
        // R1：新键 logic:；旧键 graph: 仍可读（保存时统一写 logic:）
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

void RbtEditorPanel::Touch()
{
    const std::string after = Serialize();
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
bool RbtEditorPanel::SaveNow()
{
    // 保存前做一致性检查：图必须存在，引用的小文件必须存在
    std::error_code ec;
    if (m_Graph.empty())
    {
        m_Status.Set(TR("Graph cannot be empty"), true);
        return false;
    }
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

void RbtEditorPanel::Undo()
{
    std::string text;
    bool command = false;
    if (!m_Session.Undo(Serialize(), text, command))
        return;
    if (command || Deserialize(text))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Undone"));
    }
}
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

std::vector<std::string> RbtEditorPanel::Candidates(const char* ext) const
{
    // 递归扫工作区，列出所有该后缀的文件（返回相对路径，子目录用 / 分隔）；
    // 后缀比较不分大小写，跳过隐藏目录。
    std::vector<std::string> out;
    std::error_code ec;
    const fs::path root = fs::u8path(m_Dir);
    std::string want = ext;
    for (auto& ch : want)
        ch = (char)std::tolower((unsigned char)ch);
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec),
            end; it != end; it.increment(ec))
    {
        if (ec)
            break;
        if (!it->is_regular_file(ec))
            continue;
        const fs::path rel = fs::relative(it->path(), root, ec);
        if (ec)
            continue;
        // 跳过隐藏目录（.git/.dsh-tmp 之类）
        bool hidden = false;
        for (const auto& part : rel)
        {
            const std::string name = Utf8Of(part);
            if (!name.empty() && name[0] == '.')
            {
                hidden = true;
                break;
            }
        }
        if (hidden)
            continue;
        std::string e = Utf8Of(it->path().extension());
        for (auto& ch : e)
            ch = (char)std::tolower((unsigned char)ch);
        if (e != want)
            continue;
std::string relStr = Utf8Of(rel);
        std::replace(relStr.begin(), relStr.end(), '\\', '/');   // 统一用 /
        out.push_back(relStr);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

void RbtEditorPanel::DrawList(const char* label, std::vector<std::string>& list, const char* ext)
{
    (void)ext;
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

void RbtEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(420, 320), ImGuiCond_Once);
    m_Focus.Apply();
    if (ImGui::Begin((Utf8Of(fs::u8path(m_Path).filename()) + "###rbt" + m_Path).c_str(), &open))
    {
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
            filepanel::MarkFocused(this);
        // 外部改了 .rbt：没未保存改动就跟随磁盘刷新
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
                        else if (p.is_absolute())
                        {
                            // 工作区内的绝对路径转相对，避免 .rbt 换机器后失效
                            const fs::path rel = fs::relative(p, fs::u8path(m_Dir), ec);
                            if (!ec && !rel.empty() && rel.native().rfind(L"..", 0) != 0)
                                path = rel.generic_string();
                        }
                    }
                    const std::string ext = fs::u8path(path).extension().string();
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
