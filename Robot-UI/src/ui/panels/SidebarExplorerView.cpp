// ============================================================================
// File   : Robot-UI/src/ui/panels/SidebarExplorerView.cpp
// Module : UI / Panels
// Brief  : 实现侧边栏资源管理器视图的工程重载、目录树绘制与文件操作交互
// Details:
//   - ReloadProject 加载 project::Model 并自动修复或清理缺失输入引用
//   - DrawExplorer 与 DrawProjectTree 绘制文件树、运行状态及右键菜单
//   - FileDotColor 映射扩展名配色，支持文件选中、重命名与删除弹窗
// ============================================================================
#include "ui/panels/SidebarInternal.h"
#include "core/StringUtil.h"
#include "core/RenameNotifier.h"
#include "runtime/comm/DriveRuntime.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "platform/FileService.h"
#include "platform/SaveService.h"
#include "model/WorkspaceModel.h"
#include <yaml-cpp/yaml.h>
#include <fstream>
#include <shellapi.h>
#include <algorithm>
#include <cctype>

// ----------------------------------------------------------------------------
// 工程加载与清单自愈
// ----------------------------------------------------------------------------
// 重载工程文件并在加载后自动重绑或清理失效的输入文件引用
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
    project::Model next;
    if (!next.Load(m_Root))
    {
        // 已处于工程模式时加载失败保留旧状态，防止清空当前工作区
        if (!m_ProjectMode)
            m_Model->Clear();
        return;
    }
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
                // 引用输入缺失时扫描目录内未绑定文件，唯一匹配则重绑否则移除引用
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

// ----------------------------------------------------------------------------
// 资源管理器面板渲染
// ----------------------------------------------------------------------------
// 绘制资源管理器标题栏与刷新按钮并按当前模式分发树形视图
void Sidebar::DrawExplorer()
{
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::TextColored(UI::Color::TextMutedV4(), "%s", TR("Explorer"));
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - 48.0f);
    if (IconButton("##refreshTree", m_IconRefresh.get(), UI::Metrics::IconSize(), "Refresh", UI::Color::TextMuted()))
    {
        m_PendingReload = true;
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

// 绘制工程目录树并处理文件新建、内联重命名、右键菜单与清单持久化
void Sidebar::DrawProjectTree()
{
    const fs::path dir = fs::u8path(m_Model->MutableProject().Dir());
    const auto& entries = m_Model->MutableProject().Graphs();
    const project::GraphEntry* e = entries.empty() ? nullptr : &entries.front();

    auto declared = [&](const std::string& rel) {
        if (!e) return false;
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
    // 按类型生成递增编号模板文件，创建协议或输入前会在空工作区补建逻辑图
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
            mut.front().files.graph = rel;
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
        m_RenameAbs = Utf8PathOf(dir / fs::u8path(rel));
        std::snprintf(m_RenameBuf, sizeof(m_RenameBuf), "%s", Utf8PathOf(fs::u8path(rel).stem()).c_str());
        m_RenameFocus = true;
    };
    // 仅从工程清单与流配置中解除文件关联并保存，不删除磁盘物理文件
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
        if (!dname.empty() && dname[0] == '.')
            continue;
        ImGui::PushID(dname.c_str());
        // 借用 ImGui StateStorage 按文件夹 ID 持久化展开状态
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
            if (sub.empty()) ImGui::TextDisabled("%s", TR("(empty)"));
            ImGui::Unindent(14.0f);
        }
        ImGui::PopID();
    }

    for (const auto& f : files)
    {
        const std::string rel = Utf8PathOf(f.filename());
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
            {
                const std::string extLower = Utf8PathOf(f.extension());
                if (extLower == ".logic" || extLower == ".graph")
                    uitargets::SetLastItem("sidebar.file.logic");
                else if (extLower == ".rbt")
                    uitargets::SetLastItem("sidebar.file.rbt");
            }
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float ty = rp.y + (rowH - ImGui::GetTextLineHeight()) * 0.5f;
            dl->AddCircleFilled(ImVec2(rp.x + 12.0f, rp.y + rowH * 0.5f), 2.5f,
                FileDotColor(Utf8PathOf(f.extension())));
            // 未纳入工程清单的文件以禁用灰显区分，但仍保留预览与右键挂载操作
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
                    // 将 UTF-8 路径转为宽字符调用 ShellExecuteW 在系统资源管理器中定位文件
                    const std::wstring wcmd = rui::Utf8ToWide("/select,\"" + abs + "\"");
                    ShellExecuteW(nullptr, L"open", L"explorer.exe", wcmd.c_str(), nullptr, SW_SHOWNORMAL);
                }
                {
                    const std::string low = rui::ToLower(rel);
                    const bool isLogic = (low.size() > 6 && low.compare(low.size() - 6, 6, ".logic") == 0)
                        || (low.size() > 6 && low.compare(low.size() - 6, 6, ".graph") == 0);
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
                    // 禁用当前已打开工程主文件的删除菜单，防止工作区根配置失效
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

    // 由标志位触发删除确认弹窗，确认后移入回收站并同步移除工作区引用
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

    // 延迟到绘制收尾阶段执行重载与变更回调，避免遍历过程中状态失效
    if (m_PendingReload)
    {
        m_PendingReload = false;
        ReloadProject();
        if (m_OnWorkspaceChanged) m_OnWorkspaceChanged();
    }
    if (files.empty() && dirs.empty())
        ImGui::TextDisabled("%s", TR("(empty)"));
}

// ----------------------------------------------------------------------------
// 工作区清单保存与重命名
// ----------------------------------------------------------------------------
// 将当前项目序列化为工作区清单并通过 SaveService 异步提交保存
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

// 绘制内联重命名输入框，响应回车提交或 Escape 取消编辑
void Sidebar::DrawRenameInput(const char* id)
{
    ImGui::SetNextItemWidth(240.0f);
    // 仅在进入重命名首帧请求键盘焦点，配合全选标志方便直接输入新名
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

// 执行文件物理重命名，并级联同步工程清单及关联配置中的引用
void Sidebar::CommitRename()
{
    if (m_RenameAbs.empty())
        return;
    const fs::path dir = fs::u8path(m_Model->MutableProject().Dir());
    const fs::path oldAbs = fs::u8path(m_RenameAbs);
    const std::string oldRel = Utf8PathOf(oldAbs.filename());
    const std::string ext = Utf8PathOf(oldAbs.extension());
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
        // 输入配置文件改名时需同步重写内部 YAML 的 name 字段
        if (ext == ".input" || ext == ".gamepad")
        {
            try
            {
                const fs::path newAbs = dir / fs::u8path(newRel);
                std::ifstream fin(newAbs, std::ios::binary);
                YAML::Node root = YAML::Load(fin);
                YAML::Node g = root["input"] ? root["input"] : (root["gamepad"] ? root["gamepad"] : root);
                if (g && g.IsMap())
                {
                    g["name"] = Utf8PathOf(fs::u8path(newRel).stem());
                    FileService::WriteText(newAbs, YAML::Dump(root));
                }
            }
            catch (const std::exception& e)
            {
                WL_WARN_TAG("SIDEBAR", "同步输入名称失败 {}: {}", newRel, e.what());
            }
        }
        // 同步更新工程模型中的图、协议、输入、视频流及活动图引用并标记持久化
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
        // 流文件改名需扫描同目录 .video 节点重写引用并广播流改名通知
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
                    std::ifstream fin(de.path(), std::ios::binary);
                    YAML::Node root = YAML::Load(fin);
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
                            Utf8PathOf(de.path().filename()), oldStem, newStem);
                    }
                }
                catch (const std::exception& e)
                {
                    WL_WARN_TAG("SIDEBAR", "更新 {} 失败: {}", Utf8PathOf(de.path().filename()), e.what());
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

// ----------------------------------------------------------------------------
// 目录树视图绘制
// ----------------------------------------------------------------------------
// 遍历工作区根目录及一级子目录中的配置文件并绘制可交互树形列表
void Sidebar::DrawFolderTree()
{
    std::error_code ec;
    // 兼容 m_Root 指向工程文件而非目录的情况，统一回退到其父目录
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
            // 将 UTF-8 路径转为宽字符后调用 ShellExecuteW 在资源管理器中选中文件
            if (ImGui::MenuItem(TR("Reveal in Explorer")))
            {
                const std::wstring wcmd = rui::Utf8ToWide("/select,\"" + path + "\"");
                ShellExecuteW(nullptr, L"open", L"explorer.exe", wcmd.c_str(), nullptr, SW_SHOWNORMAL);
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
    // 仅展开一级子目录并跳过不含配置文件的空目录，避免侧边栏树形层级过深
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
        ImGui::TextDisabled("%s", TR("(empty)"));
    ImGui::TreePop();
}
