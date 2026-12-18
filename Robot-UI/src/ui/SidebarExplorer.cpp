// ==========================================================================
#include "SidebarInternal.h"
#include "..\core\ManagerBase.h"
#include "..\runtime\Driver.h"
// SidebarExplorer.cpp — 资源管理器：项目树 / 文件夹树 / 文件节点 / 改名删除
// ==========================================================================
#include "Sidebar.h"
#include "Style.h"
#include "..\core\FileService.h"
#include "..\io\AtomicFile.h"
#include "..\io\FileManager.h"
#include "..\io\SaveService.h"
#include "..\plugin\PluginManager.h"
#include "Icons.h"
#include "..\model\WorkspaceModel.h"
#include "Walnut/Image.h"
#include "..\io\WorkspaceThumbs.h"
#include <yaml-cpp/yaml.h>
#include <shellapi.h>
#include <filesystem>
#include <cfloat>
#include <cctype>
#include <cstdio>
namespace fs = std::filesystem;

// 重新读 .rbt：决定用「工程树」还是「目录树」渲染
void Sidebar::ReloadProject()
{
    if (!m_Model)
        return;
    if (m_Root.empty())
    {
        m_ProjectMode = false;
        m_Model->Clear();
        return;
    }
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(m_Root), ec))
    {
        m_ProjectMode = false;
        m_Model->Clear();
        return;
    }
    // 先解析到临时模型，成功后再替换；避免解析失败/文件正被替换时，
    // 目录树在一帧内退化成空目录，造成左侧闪烁。
    project::Model next;
    if (!next.Load(m_Root))
    {
        if (!m_ProjectMode)
            m_Model->Clear();
        return;
    }
    // 清单引用的 input 被外部改名/删除时，做一次确定性的修复：
    // 只有一个未被引用的 .input 才自动接管；多个候选不猜，保留原清单。
    bool needSave = false;
    {
        auto& graphs = next.GraphsMutable();
        if (!graphs.empty())
        {
            auto& files = graphs.front().files;
            bool changed = false;
            std::vector<std::string> kept;
            for (const auto& rel : files.inputs)
            {
                if (rel.empty())
                    continue;
                if (fs::exists(fs::u8path(next.Dir()) / fs::u8path(rel)))
                {
                    kept.push_back(rel);
                    continue;
                }
                std::vector<std::string> candidates;
                std::error_code dirEc;
                for (const auto& de : fs::directory_iterator(fs::u8path(next.Dir()), dirEc))
                {
                    if (dirEc || !de.is_regular_file() || de.path().extension() != ".input")
                        continue;
                    const std::string cand = Utf8PathOf(de.path().filename());
                    if (std::find(files.inputs.begin(), files.inputs.end(), cand) == files.inputs.end()
                        && std::find(kept.begin(), kept.end(), cand) == kept.end())
                        candidates.push_back(cand);
                }
                if (candidates.size() == 1)
                {
                    kept.push_back(candidates.front());
                    for (auto& x : files.inputs) if (x == rel) x = candidates.front();
                    WL_INFO_TAG("SIDEBAR", "修复缺失输入 {} -> {}", rel, candidates.front());
                }
                else
                {
                    files.inputs.erase(std::remove(files.inputs.begin(), files.inputs.end(), rel), files.inputs.end());
                    WL_INFO_TAG("SIDEBAR", "移除缺失输入引用: {}", rel);
                }
                changed = true;
            }
            if (changed)
            {
                files.inputs = std::move(kept);
                needSave = true;
            }
        }
    }
    m_Model->SetProject(std::move(next));
    m_ProjectMode = true;
    if (needSave)
        SaveWorkspaceManifest();
}

// ==========================================================================
// 资源管理器
// ==========================================================================
static ImU32 FileDotColor(const std::string& ext)
{
    if (ext == ".logic" || ext == ".graph") return IM_COL32(96, 154, 255, 255);
    if (ext == ".video")                    return IM_COL32(176, 126, 255, 255);
    if (ext == ".stream")                   return IM_COL32(86, 196, 206, 255);
    if (ext == ".input" || ext == ".gamepad") return IM_COL32(116, 196, 132, 255);
    if (ext == ".protocol")                 return IM_COL32(220, 166, 96, 255);
    if (ext == ".rbt")                      return IM_COL32(190, 196, 208, 255);
    return IM_COL32(120, 126, 138, 255);
}

void Sidebar::DrawExplorer()
{
    // ---- 标题行：左标题，右刷新 ----
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextColored(UI::Color::TextMutedV4(), "%s", TR("Explorer"));
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 48.0f);
    if (IconButton("##refreshTree", m_IconRefresh.get(), UI::Metrics::IconSize(), "Refresh", UI::Color::TextMuted()))
    {
        m_PendingReload = true;   // 磁盘可能被外部修改，直接重载
    }
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::Separator();
    if (m_Root.empty())
    {
        ImGui::Dummy(ImVec2(0, 8));
        ImGui::TextDisabled("%s", TR("No workspace open."));
        ImGui::Spacing();
        ImGui::TextDisabled("%s", TR("File > Open Workspace..."));
        return;
    }
    ImGui::Dummy(ImVec2(0, 6));

    // 和 VS Code 接近的树排版：行距紧、缩进小、选中用低饱和强调色
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 3));
    ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6, 3));
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.28f, 0.58f, 0.95f, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.28f, 0.58f, 0.95f, 0.24f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.28f, 0.58f, 0.95f, 0.30f));
    if (m_ProjectMode)
        DrawProjectTree();
    else
        DrawFolderTree();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);
}

// ----------------------------------------------------------------------------
// 新工程结构：.rbt 声明包含关系，按「链路 → logic/protocol/input」渲染
//   ROV3
//     motion.logic
//       motion.protocol
//       motion.input
//     beyond-cam.stream
// ----------------------------------------------------------------------------
void Sidebar::DrawProjectTree()
{
    // ---- 目录视图：工作区就是一个文件夹，文件直接平铺 ----
    const fs::path dir = fs::u8path(m_Model->MutableProject().Dir());
    const auto& entries = m_Model->MutableProject().Graphs();
    const project::GraphEntry* e = entries.empty() ? nullptr : &entries.front();

    // 工作区声明过的文件（相对路径）
    auto declared = [&](const std::string& rel) {
        if (!e) return false;
        // 当前工程入口 .rbt 本身也是“已使用”的文件
        if (rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".rbt") == 0 &&
            Utf8PathOf(dir / fs::u8path(rel)) == m_Root)
            return true;
        if (rel == e->files.graph) return true;
        if (rel == m_Model->MutableProject().VideoFile()) return true;
        for (const auto& x : e->files.protocols) if (x == rel) return true;
        if (rel == e->files.protocol) return true;
        for (const auto& x : e->files.inputs) if (x == rel) return true;
        for (const auto& s : m_Model->MutableProject().Streams()) if (s.streamFile == rel) return true;
        return false;
    };
    auto makeNew = [&](int kind) {
        auto freeName = [&](const char* stem, const char* ext) {
            for (int i = 1; i < 100; ++i)
            {
                const std::string cand = std::string(stem) + std::to_string(i) + ext;
                std::error_code ec;
                if (!fs::exists(dir / fs::u8path(cand), ec)) return cand;
            }
            return std::string(stem) + ext;
        };
        std::string rel, text;
        if (kind == 0)
        {
            rel = freeName("Logic", ".logic");
            // 最小可加载的图：空节点、空连线（Graph.cpp 对空序列是容忍的）
            text = "nodes: []\nlinks: []\n";
        }
        else if (kind == 1)
        {
            rel = freeName("Protocol", ".protocol");
            const std::string nm = Utf8PathOf(fs::u8path(rel).stem());
            text = "comm:\n  name: " + nm + "\n  link:\n    transport: udp\n    host: 127.0.0.1\n"
                   "    remote_port: 2200\n    local_port: 0\n    send_freq_hz: 100\n"
                   "    retry_count: 3\n    connect_retry: 3\n    send_retry: 1\n"
                   "      header: [250, 175]\n      tail: [251, 191]\n      fields:\n"
                   "        - {name: value, encoding: 0}\n";
        }
        else if (kind == 2)
        {
            rel = freeName("Input", ".input");
            const std::string nm = Utf8PathOf(fs::u8path(rel).stem());
            text = "input:\n  name: " + nm + "\n  device: xbox\n  type: xbox\n  base: xbox\n  axes: []\n  buttons: []\n";
        }
        else if (kind == 3)
        {
            rel = freeName("Stream", ".stream");
            const std::string nm = Utf8PathOf(fs::u8path(rel).stem());
            text = "stream:\n  name: " + nm + "\n  link:\n    url: rtsp://127.0.0.1:8554/main.264\n"
                   "    transport: rtsp\n  codec: h264\n  ip: 127.0.0.1\n  port: 8554\n"
                   "  custom_path: /main.264\n";
        }
        else
        {
            rel = freeName("Video", ".video");
            text = "video:\n  nodes: []\n  links: []\n";
        }
        {
            if (!FileService::CreateText(dir / fs::u8path(rel), text))
                return;
        }
        // .rbt 的 inputs/protocols 必须挂在一条 logic 上；空工作区先建默认图
        if (kind == 1 || kind == 2)
        {
            auto& gs = m_Model->MutableProject().GraphsMutable();
            if (gs.empty())
            {
                const std::string graphRel = freeName("Logic", ".logic");
                if (!FileService::CreateText(dir / fs::u8path(graphRel), "nodes: []\nlinks: []\n"))
                    return;
                project::GraphEntry e;
                e.name = m_Model->MutableProject().Name().empty() ? "Workspace" : m_Model->MutableProject().Name();
                e.files.graph = graphRel;
                gs.push_back(std::move(e));
                WL_INFO_TAG("SIDEBAR", "空工作区自动创建逻辑图 {} 以挂载 {}", graphRel, rel);
            }
        }
        auto& mut = m_Model->MutableProject().GraphsMutable();
        if (!mut.empty())
        {
            auto& files = mut.front().files;
                    files.inputs.erase(std::remove(files.inputs.begin(), files.inputs.end(), rel), files.inputs.end());
            if (files.protocol == rel) files.protocol.clear();
            if (kind == 1 && std::find(files.protocols.begin(), files.protocols.end(), rel) == files.protocols.end())
                files.protocols.push_back(rel);
            if (kind == 2 && std::find(files.inputs.begin(), files.inputs.end(), rel) == files.inputs.end())
                files.inputs.push_back(rel);
        }
        if (kind == 3)
            m_Model->MutableProject().StreamsMutable().push_back(project::StreamEntry{ Utf8PathOf(fs::u8path(rel).stem()), rel });
        if (kind == 4)
        {
            m_Model->MutableProject().SetVideoFile(rel);
            SaveWorkspaceManifest();
            WL_INFO_TAG("SIDEBAR", "新建视频图 {} 并设为工程 video", rel);
            return;
        }
        if (kind == 0 && !mut.empty())
        {
            mut.front().files.graph = rel;      // 新建的图直接设为当前图
            SaveWorkspaceManifest();
            WL_INFO_TAG("SIDEBAR", "新建逻辑图 {} 并设为当前图", rel);
            return;
        }
        if (kind == 0 && mut.empty())
        {
            project::GraphEntry e;
            e.name = m_Model->MutableProject().Name().empty() ? "Workspace" : m_Model->MutableProject().Name();
            e.files.graph = rel;
            mut.push_back(std::move(e));
            SaveWorkspaceManifest();
            WL_INFO_TAG("SIDEBAR", "空工作区新建第一张逻辑图 {}", rel);
            return;
        }
        SaveWorkspaceManifest();
        // 新建后直接进入改名
        m_RenameAbs = Utf8PathOf(dir / fs::u8path(rel));
        std::snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", Utf8PathOf(fs::u8path(rel).stem()).c_str());
        m_RenameFocus = true;
    };
    auto removeFromWorkspace = [&](const std::string& rel) {
        auto& mut = m_Model->MutableProject().GraphsMutable();
        if (!mut.empty())
        {
            auto& files = mut.front().files;
            if (files.graph == rel) files.graph.clear();
            for (auto& x : files.protocols) if (x == rel) { x.clear(); }
            files.protocols.erase(std::remove(files.protocols.begin(), files.protocols.end(), std::string()),
                files.protocols.end());
            for (auto& x : files.inputs) if (x == rel) { x.clear(); }
            files.inputs.erase(std::remove(files.inputs.begin(), files.inputs.end(), std::string()),
                files.inputs.end());
        }
        auto& ss = m_Model->MutableProject().StreamsMutable();
        ss.erase(std::remove_if(ss.begin(), ss.end(),
            [&](const project::StreamEntry& s) { return s.streamFile == rel; }), ss.end());
        if (m_Model->MutableProject().VideoFile() == rel)
            m_Model->MutableProject().SetVideoFile("");
        SaveWorkspaceManifest();
    };

    // ---- 标题：工作区 + 运行状态；空白处右键 = 新建 ----
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(m_Model->MutableProject().Name().c_str());
    {
        const auto running = drive::RunningNames();
        if (!running.empty())
        {
            const char* label = TR("Running");
            const float textW = ImGui::CalcTextSize(label).x;
            const float startX = ImGui::GetWindowContentRegionMax().x - textW - 12.0f;
            ImGui::SameLine(startX);
            const ImVec2 dotPos = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(
                ImVec2(dotPos.x + 3.0f, dotPos.y + ImGui::GetTextLineHeight() * 0.5f),
                3.0f, UI::Color::Success());
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 12.0f);
            ImGui::TextColored(UI::Color::SuccessV4(), "%s", label);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(TR("%d links connected"), (int)running.size());
        }
    }
    // 在整块空白区域右键都能新建
    if (ImGui::BeginPopupContextWindow("##newfile", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        if (ImGui::MenuItem(TR("New Logic Graph"))) makeNew(0);
        if (ImGui::MenuItem(TR("New Protocol"))) makeNew(1);
        if (ImGui::MenuItem(TR("New Input"))) makeNew(2);
        if (ImGui::MenuItem(TR("New Stream"))) makeNew(3);
        if (ImGui::MenuItem(TR("New Video Graph"))) makeNew(4);
        ImGui::EndPopup();
    }
    ImGui::Dummy(ImVec2(0, 6));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 6));

    // ---- 目录项：子目录在前，文件按名字排序 ----
    std::error_code ec;
    std::vector<fs::path> dirs, files;
    for (const auto& it : fs::directory_iterator(dir, ec))
    {
        if (it.is_directory(ec)) dirs.push_back(it.path());
        else if (it.is_regular_file(ec)) files.push_back(it.path());
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());

    for (const auto& d : dirs)
    {
        const std::string dname = Utf8PathOf(d.filename());
        if (!dname.empty() && dname[0] == '.')   // .cache / .git 等内部目录不展示
            continue;
        ImGui::PushID(dname.c_str());
        // 文件夹和文件使用同一套自绘行：箭头/圆点、文字共用一条基线
        ImGuiStorage* storage = ImGui::GetStateStorage();
        int* open = storage->GetIntRef(ImGui::GetID("##folder_open"), 0);
        const ImVec2 folderPos = ImGui::GetCursorScreenPos();
        const float folderH = ImGui::GetTextLineHeight() + 6.0f;
        if (ImGui::Selectable("##folder", false, 0, ImVec2(0, folderH)))
            *open = *open ? 0 : 1;
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float cx = folderPos.x + 12.0f;
            const float cy = folderPos.y + folderH * 0.5f;
            const ImU32 tri = ImGui::GetColorU32(ImGuiCol_TextDisabled);
            if (*open)
                dl->AddTriangleFilled(ImVec2(cx - 4.0f, cy - 3.0f),
                    ImVec2(cx + 4.0f, cy - 3.0f), ImVec2(cx, cy + 4.0f), tri);
            else
                dl->AddTriangleFilled(ImVec2(cx - 3.0f, cy - 4.0f),
                    ImVec2(cx - 3.0f, cy + 4.0f), ImVec2(cx + 4.0f, cy), tri);
            dl->AddText(ImVec2(folderPos.x + 30.0f,
                folderPos.y + (folderH - ImGui::GetTextLineHeight()) * 0.5f),
                ImGui::GetColorU32(ImGuiCol_Text), dname.c_str());
        }
        if (*open)
        {
            std::vector<fs::path> sub;
            for (const auto& it : fs::directory_iterator(d, ec))
                if (it.is_regular_file(ec)) sub.push_back(it.path());
            std::sort(sub.begin(), sub.end());
            ImGui::Indent(14.0f);
            for (const auto& f : sub)
            {
                const std::string srel = Utf8PathOf(f.filename());
                if (!srel.empty() && srel[0] == '.') continue;
                ImGui::PushID(srel.c_str());
                const ImVec2 rp = ImGui::GetCursorScreenPos();
                const float rowH = ImGui::GetTextLineHeight() + 6.0f;
                const bool sel = m_SelectedFile == Utf8PathOf(f);
                if (ImGui::Selectable("##subfile", sel, 0, ImVec2(0, rowH)))
                {
                    m_SelectedFile = Utf8PathOf(f);
                    m_FileOpenPending = true;
                }
                ImDrawList* dl = ImGui::GetWindowDrawList();
                const float ty = rp.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
                dl->AddCircleFilled(ImVec2(rp.x + 12.0f, rp.y + rowH * 0.5f), 2.5f,
                    FileDotColor(Utf8PathOf(f.extension())));
                dl->AddText(ImVec2(rp.x + 30.0f, ty),
                    ImGui::GetColorU32(ImGuiCol_Text), srel.c_str());
                FileHoverTooltip(Utf8PathOf(f));
                ImGui::PopID();
            }
            if (sub.empty()) ImGui::TextDisabled("(empty)");
            ImGui::Unindent(14.0f);
        }
        ImGui::PopID();
    }

    for (const auto& f : files)
    {
        const std::string rel = Utf8PathOf(f.filename());   // UTF-8（中文文件名不能走 .string()）
        if (!rel.empty() && rel[0] == '.') continue;
        const std::string abs = Utf8PathOf(f);
        const bool inWs = declared(rel);
        ImGui::PushID(rel.c_str());

        if (m_RenameAbs == abs)
            DrawRenameInput("##rename");
        else
        {
            const ImVec2 rp = ImGui::GetCursorScreenPos();
            const float rowH = ImGui::GetTextLineHeight() + 6.0f;
            const bool dbl = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            if (ImGui::Selectable("##file", m_SelectedFile == abs,
                ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0, rowH)))
            {
                if (dbl)
                {
                    m_RenameAbs = abs;
                    std::snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", Utf8PathOf(f.stem()).c_str());
                    m_RenameFocus = true;
                }
                else
                {
                    m_SelectedFile = abs;
                    m_FileOpenPending = true;
                }
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float ty = rp.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
            dl->AddCircleFilled(ImVec2(rp.x + 12.0f, rp.y + rowH * 0.5f), 2.5f,
                FileDotColor(Utf8PathOf(f.extension())));
            dl->AddText(ImVec2(rp.x + 30.0f, ty),
                inWs ? ImGui::GetColorU32(ImGuiCol_Text)
                     : ImGui::GetColorU32(ImGuiCol_TextDisabled), rel.c_str());
            FileHoverTooltip(abs);
            if (ImGui::BeginPopupContextItem("##filectx"))
            {
                if (ImGui::MenuItem(TR("Open")))
                {
                    m_SelectedFile = abs;
                    m_FileOpenPending = true;
                }
                if (ImGui::MenuItem(TR("Rename")))
                {
                    m_RenameAbs = abs;
                    std::snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", Utf8PathOf(f.stem()).c_str());
                    m_RenameFocus = true;
                }
                if (ImGui::MenuItem(TR("Reveal in Explorer")))
                {
                    std::string cmd = "/select,\"" + abs + "\"";
                    ShellExecuteA(nullptr, "open", "explorer.exe", cmd.c_str(), nullptr, SW_SHOWNORMAL);
                }
                {
                    const std::string low = [&] { std::string x = rel; for (auto& ch : x) ch = (char)std::tolower((unsigned char)ch); return x; }();
                    const bool isLogic = (low.size() > 6 && low.compare(low.size() - 6, 6, ".logic") == 0)
                        || (low.size() > 6 && low.compare(low.size() - 6, 6, ".graph") == 0);  // 旧名
                    const auto& gs = m_Model->MutableProject().Graphs();
                    const bool isCurrent = !gs.empty() && gs.front().files.graph == rel;
                    if (isLogic && !isCurrent && ImGui::MenuItem(TR("Set as Current Graph")))
                    {
                        auto& mut = m_Model->MutableProject().GraphsMutable();
                        if (!mut.empty())
                        {
                            mut.front().files.graph = rel;
                            SaveWorkspaceManifest();
                            WL_INFO_TAG("SIDEBAR", "当前图 -> {}", rel);
                            ImGui::CloseCurrentPopup();
                            (void)0;   // 占位，保持结构
                        }
                    }
                    const bool isVideo = (low.size() > 6 && low.compare(low.size() - 6, 6, ".video") == 0);
                    if (isVideo && m_Model->MutableProject().VideoFile() != rel && ImGui::MenuItem(TR("Set as Current Graph")))
                    {
                        m_Model->MutableProject().SetVideoFile(rel);
                        SaveWorkspaceManifest();
                        WL_INFO_TAG("SIDEBAR", "当前视频图 -> {}", rel);
                        ImGui::CloseCurrentPopup();
                    }
                    const bool isProtocol = (low.size() > 9 && low.compare(low.size() - 9, 9, ".protocol") == 0);
                    const bool isInput = (low.size() > 6 && low.compare(low.size() - 6, 6, ".input") == 0)
                        || (low.size() > 8 && low.compare(low.size() - 8, 8, ".gamepad") == 0);
                    const bool isStream = (low.size() > 7 && low.compare(low.size() - 7, 7, ".stream") == 0);
                    if (!inWs && (isProtocol || isInput || isStream) && ImGui::MenuItem(TR("Add to Project")))
                    {
                        auto& mut = m_Model->MutableProject().GraphsMutable();
                        if (!mut.empty())
                        {
                            if (isProtocol)
                            {
                                auto& v = mut.front().files.protocols;
                                if (std::find(v.begin(), v.end(), rel) == v.end())
                                    v.push_back(rel);
                            }
                            else if (isInput)
                            {
                                auto& v = mut.front().files.inputs;
                                if (std::find(v.begin(), v.end(), rel) == v.end())
                                    v.push_back(rel);
                            }
                            else
                            {
                                const std::string streamName = Utf8PathOf(fs::u8path(rel).stem());
                                auto& streams = m_Model->MutableProject().StreamsMutable();
                                const bool exists = std::any_of(streams.begin(), streams.end(),
                                    [&](const project::StreamEntry& s) { return s.streamFile == rel; });
                                if (!exists)
                                    streams.push_back(project::StreamEntry{ streamName, rel });
                            }
                            SaveWorkspaceManifest();
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }
                if (inWs && ImGui::MenuItem(TR("Remove from Workspace")))
                    removeFromWorkspace(rel);
                {
                    const bool isCurrentRbt = (abs == m_Root);
                    if (isCurrentRbt)
                        ImGui::MenuItem(TR("Delete File..."), nullptr, false, false);
                    else if (ImGui::MenuItem(TR("Delete File...")))
                    {
                        m_DeleteAbs = abs;
                        m_DeleteConfirm = true;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
        }
        ImGui::PopID();
    }

    if (m_DeleteConfirm)
    {
        ImGui::OpenPopup(TR("Delete File"));
        m_DeleteConfirm = false;
    }
    if (ImGui::BeginPopupModal(TR("Delete File"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        const std::string name = Utf8PathOf(fs::u8path(m_DeleteAbs).filename());
        ImGui::Text(TR("Delete \"%s\"?"), name.c_str());
        ImGui::TextDisabled(TR("The file will be moved to the Recycle Bin and removed from the project."));
        ImGui::Dummy(ImVec2(0, 6));
        if (ImGui::Button(TR("Cancel"), ImVec2(90, 0)))
        {
            m_DeleteAbs.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, UI::Color::DangerV4());
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, UI::Color::DangerV4());
        if (ImGui::Button(TR("Delete"), ImVec2(90, 0)))
        {
            const fs::path absPath = fs::u8path(m_DeleteAbs);
            const std::string rel = Utf8PathOf(absPath.lexically_relative(fs::u8path(m_Model->MutableProject().Dir())));
            if (FileService::Recycle(absPath))
            {
                removeFromWorkspace(rel);
                m_SelectedFile.clear();
                WL_INFO_TAG("SIDEBAR", "已删除文件: {}", m_DeleteAbs);
            }
            else
                WL_ERROR_TAG("SIDEBAR", "删除文件失败: {}", m_DeleteAbs);
            m_DeleteAbs.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(2);
        ImGui::EndPopup();
    }

    if (m_PendingReload)
    {
        m_PendingReload = false;
        ReloadProject();
        if (m_OnWorkspaceChanged) m_OnWorkspaceChanged();
    }
    if (files.empty() && dirs.empty())
        ImGui::TextDisabled("(empty)");
}

// 原地改名输入框：回车提交，Esc 取消
void Sidebar::SaveWorkspaceManifest()
{
    if (m_Root.empty())
        return;
    const std::string text = m_Model->MutableProject().SerializeManifest(m_Root);
    if (text.empty())
        return;
    const uint64_t gen = SaveService::Get().Submit(DocumentKind::Rbt, m_Root, text);
    if (gen == 0)
        WL_ERROR_TAG("SIDEBAR", "提交工作区清单保存失败: {}", m_Root);
}

void Sidebar::DrawRenameInput(const char* id)
{
    ImGui::SetNextItemWidth(240.0f);
    if (m_RenameFocus)
    {
        ImGui::SetKeyboardFocusHere();
        m_RenameFocus = false;
    }
    const bool enter = ImGui::InputText(id, m_RenameBuf, sizeof(m_RenameBuf),
        ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (enter)
        CommitRename();
    else if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        m_RenameAbs.clear();
}

// 提交改名：改磁盘文件名；若该文件被工作区引用，同步改 .rbt
void Sidebar::CommitRename()
{
    if (m_RenameAbs.empty())
        return;
    const fs::path dir = fs::u8path(m_Model->MutableProject().Dir());
    const fs::path oldAbs = fs::u8path(m_RenameAbs);
    const std::string oldRel = Utf8PathOf(oldAbs.filename());
    const std::string ext = oldAbs.extension().string();
    const std::string newRel = std::string(m_RenameBuf) + ext;
    if (newRel.empty() || newRel == oldRel)
    {
        m_RenameAbs.clear();
        return;
    }
    std::error_code ec;
    if (!FileService::Rename(oldAbs, dir / fs::u8path(newRel))) ec = std::make_error_code(std::errc::io_error);
    if (!ec)
    {
        // .input/.gamepad 改名：同步文件内部的 name，否则 logic 仍显示旧输入名
        if (ext == ".input" || ext == ".gamepad")
        {
            try
            {
                const fs::path newAbs = dir / fs::u8path(newRel);
                YAML::Node root = YAML::LoadFile(newAbs.string());
                YAML::Node g = root["input"] ? root["input"] : (root["gamepad"] ? root["gamepad"] : root);
                if (g && g.IsMap())
                {
                    g["name"] = Utf8PathOf(fs::u8path(newRel).stem());
                    FileService::WriteText(newAbs, YAML::Dump(root));
                }
            }
            catch (...) {}
        }
        auto& mut = m_Model->MutableProject().GraphsMutable();
        bool changed = false;
        if (!mut.empty())
        {
            auto& files = mut.front().files;
            if (files.graph == oldRel) { files.graph = newRel; changed = true; }
            for (auto& x : files.protocols) if (x == oldRel) { x = newRel; changed = true; }
            if (files.protocol == oldRel) { files.protocol = newRel; changed = true; }
            for (auto& x : files.inputs) if (x == oldRel) { x = newRel; changed = true; }
        }
        for (auto& s : m_Model->MutableProject().StreamsMutable())
            if (s.streamFile == oldRel)
            {
                s.streamFile = newRel;
                s.name = Utf8PathOf(fs::u8path(newRel).stem());
                changed = true;
            }
        if (m_Model->MutableProject().VideoFile() == oldRel)
        {
            m_Model->MutableProject().SetVideoFile(newRel);
            changed = true;
        }
        // 当前图按名字记录，改 .logic 文件名时同步，否则会指向不存在的图
        if (ext == ".logic" || ext == ".graph")
        {
            const std::string oldStem = Utf8PathOf(fs::u8path(oldRel).stem());
            const std::string newStem = Utf8PathOf(fs::u8path(newRel).stem());
            if (m_Model->MutableProject().ActiveGraph() == oldStem)
            {
                m_Model->MutableProject().SetActiveGraph(newStem);
                changed = true;
            }
        }
        // .stream 改名：同步所有 .video 里的 stream 引用，避免变成“新的源”
        if (ext == ".stream")
        {
            const std::string oldStem = Utf8PathOf(fs::u8path(oldRel).stem());
            const std::string newStem = Utf8PathOf(fs::u8path(newRel).stem());
            std::error_code vec;
            for (const auto& de : fs::directory_iterator(dir, vec))
            {
                if (vec || !de.is_regular_file() || de.path().extension() != ".video")
                    continue;
                try
                {
                    YAML::Node root = YAML::LoadFile(de.path().string());
                    YAML::Node nodes = root["video"]["nodes"];
                    bool mod = false;
                    if (nodes && nodes.IsSequence())
                        for (auto n : nodes)
                        {
                            if (!n["type"] || !n["stream"])
                                continue;
                            if (n["type"].as<std::string>() == "stream" &&
                                n["stream"].as<std::string>() == oldStem)
                            {
                                n["stream"] = newStem;
                                mod = true;
                            }
                        }
                    if (mod)
                    {
                        YAML::Emitter out;
                        out << root;
                        FileService::WriteText(de.path(), std::string(out.c_str()) + "\n");
                        WL_INFO_TAG("SIDEBAR", "更新视频图引用 {}: {} -> {}",
                            de.path().filename().string(), oldStem, newStem);
                    }
                }
                catch (const std::exception& e)
                {
                    WL_WARN_TAG("SIDEBAR", "更新 {} 失败: {}", de.path().filename().string(), e.what());
                }
            }
            ManagerBase::NotifyRenamed("stream", oldStem, newStem);
        }
        if (ext == ".video")
        {
            const std::string oldStem = Utf8PathOf(fs::u8path(oldRel).stem());
            const std::string newStem = Utf8PathOf(fs::u8path(newRel).stem());
            ManagerBase::NotifyRenamed("video", oldStem, newStem);
        }
        if (changed) SaveWorkspaceManifest();
        WL_INFO_TAG("SIDEBAR", "已重命名 {} -> {}", oldRel, newRel);
    }
    else
        WL_ERROR_TAG("SIDEBAR", "重命名失败: {} -> {}", oldRel, newRel);
    m_RenameAbs.clear();
}

void Sidebar::DrawFileNode(const fs::path& f)
{
    const std::string path = Utf8PathOf(f);
    if (ImGui::Selectable(Utf8PathOf(f.filename()).c_str(), m_SelectedFile == path))
    {
        m_SelectedFile = path;
        m_FileOpenPending = true;
    }
    FileHoverTooltip(path);
}

// ----------------------------------------------------------------------------
// 旧结构 / 普通文件夹：直接按目录扫描（没有新版 .rbt 时走这条）
// ----------------------------------------------------------------------------
void Sidebar::DrawFolderTree()
{
    std::error_code ec;
    fs::path root = fs::u8path(m_Root);
    if (fs::is_regular_file(root, ec))
        root = root.parent_path();
    if (!fs::is_directory(root, ec))
    {
        ImGui::TextDisabled("%s", TR("(empty)"));
        return;
    }
    const fs::path folder = root;
    if (!ImGui::TreeNodeEx(Utf8PathOf(folder.filename()).c_str(),
        ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
        return;
    // 入口文件（工作区文件本身）不再单独画一遍：下面的 rootFiles 会列出它，
    // 否则会出现两个同名 C2.rbt（一个不可点、一个可选）。
    auto isConfigExt = [](const fs::path& p) {
        const auto e = p.extension();
        return e == ".rrobot" || e == ".rgamepad" || e == ".rstream" || e == ".rproto" ||
            e == ".rgraph" || e == ".rbt" || e == ".yaml" || e == ".yml";
        };
    auto drawFile = [&](const fs::path& f) {
        const std::string path = Utf8PathOf(f);
        ImGui::PushID(path.c_str());
        if (ImGui::Selectable(Utf8PathOf(f.filename()).c_str(), m_SelectedFile == path))
        {
            m_SelectedFile = path;
            m_FileOpenPending = true;
        }
        FileHoverTooltip(path);
        if (ImGui::BeginPopupContextItem("##filectx"))
        {
            if (ImGui::MenuItem(TR("Open")))
            {
                m_SelectedFile = path;
                m_FileOpenPending = true;
            }
            if (ImGui::MenuItem(TR("Reveal in Explorer")))
            {
                std::string cmd = "/select,\"" + path + "\"";
                ShellExecuteA(nullptr, "open", "explorer.exe", cmd.c_str(), nullptr, SW_SHOWNORMAL);
            }
            ImGui::EndPopup();
        }
        ImGui::PopID();
        };
    std::vector<fs::path> rootFiles;
    std::vector<fs::path> dirs;
    for (const auto& item : fs::directory_iterator(folder, ec))
    {
        if (ec) break;
        if (item.is_directory(ec))
            dirs.push_back(item.path());
        else if (item.is_regular_file(ec) && isConfigExt(item.path()))
            rootFiles.push_back(item.path());
    }
    std::sort(rootFiles.begin(), rootFiles.end());
    std::sort(dirs.begin(), dirs.end());
    for (const auto& f : rootFiles)
        drawFile(f);
    // 每个子目录一组
    for (const auto& d : dirs)
    {
        std::vector<fs::path> inner;
        for (const auto& item : fs::directory_iterator(d, ec))
        {
            if (ec) break;
            if (item.is_regular_file(ec) && isConfigExt(item.path()))
                inner.push_back(item.path());
        }
        if (inner.empty()) continue;
        std::sort(inner.begin(), inner.end());
        if (ImGui::TreeNodeEx(Utf8PathOf(d.filename()).c_str(),
            ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
        {
            for (const auto& f : inner)
                drawFile(f);
            ImGui::TreePop();
        }
    }
    if (rootFiles.empty() && dirs.empty())
        ImGui::TextDisabled("(empty)");
    ImGui::TreePop();
}

