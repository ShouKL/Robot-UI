// ============================================================================
// File   : Robot-UI/src/ui/editors/ProtocolEditor.cpp
// Module : UI / Editors
// Brief  : 实现协议编辑器文档加载、类型切换、撤销历史与主窗口绘制
// Details:
//   - ProtocolEditorPanel::Open 按类型区分 raw 模型或插件文档加载
//   - 通过 UpdateUndoHistory、CommitUndoSnapshot 等维护文本快照撤销栈
//   - Draw 整合连接配置、帧/字段剪贴板收发、YAML 预览与外部变更重载
// ============================================================================
#include "ui/editors/ProtocolEditor.h"
#include "ui/editors/ProtocolEditorInternal.h"
#include "core/ClipboardService.h"
#include "core/StringUtil.h"
#include "document/Command.h"
#include "document/EditorRegistry.h"
#include "platform/SaveService.h"
#include "plugin/PluginManager.h"
#include "runtime/bus/RuntimeMode.h"
#include "ui/common/Style.h"
#include "ui/common/UiTargets.h"
#include "ui/common/YamlPreviewView.h"
#include "Walnut/Core/Log.h"

#include <yaml-cpp/yaml.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace protocol_editor_internal;

// ----------------------------------------------------------------------------
// 文档加载与序列化
// ----------------------------------------------------------------------------
// 打开协议文件并按 YAML type 字段区分 raw 与插件模式加载，重置会话及撤销基线
void ProtocolEditorPanel::Open(const std::string& path)
{
    UnsubscribeLive();
    m_Path = path;
    m_Status.Clear();
    m_Window.RequestDock();
    m_Session.Open(path);
    m_UndoSeen.clear();
    m_UndoActiveId = 0;
    m_PendingType.clear();
    m_ProtocolType = "raw";
    m_PluginMode = false;
    m_TypeDoc = YAML::Node();
    ++m_TypeRevision;

    YAML::Node root;
    try
    {
        // 通过 u8path 按 UTF-8 编码路径以二进制模式打开文件
        std::ifstream ifs(std::filesystem::u8path(path), std::ios::binary);
        if (ifs.is_open())
            root = YAML::Load(ifs);
    }
    catch (...)
    {
        root = YAML::Node();
    }
    std::string type = "raw";
    if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
    {
        try
        {
            type = root["type"].as<std::string>();
        }
        catch (...)
        {
            type = "raw";
        }
        const std::string lower = rui::ToLower(type);
        if (lower == "raw")
            type = "raw";
    }
    if (type != "raw")
    {
        m_ProtocolType = type;
        m_PluginMode = true;
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);
        root["type"] = type;
        m_TypeDoc = root;
        m_Model = proto::Model{};
        LoadLinkConfigFromDoc();
        LoadProfileForProtocol();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.Loaded(m_UndoSeen);
        char buf[512];
        std::snprintf(buf, sizeof(buf), TR("Loaded protocol type: %s"), type.c_str());
        // 仅在未产生错误时写入成功状态，避免覆盖 LoadProfileForProtocol 的报错
        if (!m_Status.error)
            m_Status.Set(buf);
        m_FrameIndex = 0;
        m_Selected = -1;
        m_Open = true;
        return;
    }

    m_Model = proto::Model{};
    m_Profile = hostprofile::Profile{};
    if (m_Model.Load(path))
    {
        m_UndoSeen = m_Model.Serialize();
        m_UndoActiveId = 0;
        m_Session.Loaded(m_UndoSeen);
        char buf[512];
        std::snprintf(buf, sizeof(buf), TR("Loaded %d frames"), (int)m_Model.Frames().size());
        m_Status.Set(buf);
    }
    else
    {
        m_Status.Set(m_Model.Errors().empty() ? TR("Load failed") : m_Model.Errors().front());
    }
    m_FrameIndex = 0;
    m_Selected = -1;
    m_Open = true;
}

// 在插件模式下从 m_TypeDoc 反序列化宿主配置到 m_Profile，并重置固定编辑状态
void ProtocolEditorPanel::LoadProfileForProtocol()
{
    m_Profile = hostprofile::Profile{};
    m_FixedEditIndex = -1;
    m_OpenFixedEditor = false;
    if (!m_PluginMode)
        return;
    std::string err;
    if (!hostprofile::Deserialize(YAML::Dump(m_TypeDoc), m_Profile, &err))
        m_Status.Set(err, true);
}

// 将当前协议状态序列化为 YAML 文本，插件模式下合并 m_Profile 的读写配置
std::string ProtocolEditorPanel::SerializeCurrent() const
{
    if (!m_PluginMode)
        return m_Model.Serialize();
    // 因 YAML::Node 为引用语义，克隆后再写入以免污染 m_TypeDoc
    YAML::Node root = (m_TypeDoc && m_TypeDoc.IsMap())
        ? YAML::Clone(m_TypeDoc)
        : YAML::Node(YAML::NodeType::Map);
    root["type"] = m_ProtocolType;
    const YAML::Node profileNode = YAML::Load(hostprofile::Serialize(m_Profile));
    root["read"] = profileNode["read"];
    root["writable"] = profileNode["writable"];
    return YAML::Dump(root);
}

// 从 m_TypeDoc 的 comm 节点解析链路配置并同步到 m_Model.Link()
void ProtocolEditorPanel::LoadLinkConfigFromDoc()
{
    proto::Model tmp;
    try
    {
        if (m_TypeDoc && m_TypeDoc.IsMap() && m_TypeDoc["comm"])
            tmp.Deserialize(YAML::Dump(m_TypeDoc));
    }
    catch (...)
    {
    }
    m_Model.Link() = tmp.Link();
}

// 仅在插件模式下将 m_Model.Link() 写回 m_TypeDoc 的 comm 链路与串口配置
void ProtocolEditorPanel::PersistLinkConfigToDoc()
{
    if (!m_PluginMode)
        return;
    YAML::Node& root = m_TypeDoc;
    if (!root || root.IsNull())
        root = YAML::Node(YAML::NodeType::Map);
    if (!root.IsMap())
        return;
    if (!root["comm"] || root["comm"].IsNull())
        root["comm"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"].IsMap())
        return;
    if (!root["comm"]["link"] || root["comm"]["link"].IsNull())
        root["comm"]["link"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"]["serial"] || root["comm"]["serial"].IsNull())
        root["comm"]["serial"] = YAML::Node(YAML::NodeType::Map);
    if (!root["comm"]["link"].IsMap() || !root["comm"]["serial"].IsMap())
        return;

    const proto::LinkConfig& link = m_Model.Link();
    root["comm"]["link"]["transport"] = link.transport;
    root["comm"]["link"]["host"] = link.host;
    root["comm"]["link"]["remote_port"] = link.remotePort;
    root["comm"]["link"]["local_port"] = link.localPort;
    root["comm"]["link"]["send_freq_hz"] = link.sendFreqHz;
    // 同时将 connectRetry 写入 retry_count 与 connect_retry 两个键
    root["comm"]["link"]["retry_count"] = link.connectRetry;
    root["comm"]["link"]["connect_retry"] = link.connectRetry;
    root["comm"]["link"]["send_retry"] = link.sendRetry;
    root["comm"]["serial"]["com_port"] = link.comPort;
    root["comm"]["serial"]["baud_rate"] = link.baudRate;
    root["comm"]["serial"]["data_bits"] = link.dataBits;
    root["comm"]["serial"]["stop_bits"] = link.stopBits;
    root["comm"]["serial"]["parity"] = link.parity;
}

// ----------------------------------------------------------------------------
// 协议类型切换与控件绘制
// ----------------------------------------------------------------------------
// 在编辑模式下执行待切换的协议类型转换，迁移通用配置并触发自动保存
void ProtocolEditorPanel::ApplyPendingType()
{
    if (m_PendingType.empty() || m_PendingType == m_ProtocolType)
    {
        m_PendingType.clear();
        return;
    }
    const std::string newType = m_PendingType;
    m_PendingType.clear();
    // GlobalMode 非零时处于只读运行态，禁止切换协议类型
    if (RuntimeManager::GlobalMode() != 0)
        return;

    if (newType == "raw")
    {
        proto::Model raw;
        if (m_TypeDoc && m_TypeDoc.IsMap() && m_TypeDoc["comm"])
        {
            try
            {
                raw.Deserialize(YAML::Dump(m_TypeDoc));
            }
            catch (...)
            {
            }
        }
        m_Model = std::move(raw);
        m_PluginMode = false;
        m_TypeDoc = YAML::Node();
        m_ProtocolType = "raw";
        m_Profile = hostprofile::Profile{};
        m_FrameIndex = 0;
        m_Selected = -1;
        UnsubscribeLive();
        ++m_TypeRevision;
        m_Status.Set(TR("Protocol type: raw"));
    }
    else
    {
        YAML::Node root;
        if (m_PluginMode)
        {
            root = m_TypeDoc;
        }
        else
        {
            const std::string text = m_Model.Serialize();
            if (!text.empty())
            {
                try
                {
                    root = YAML::Load(text);
                }
                catch (...)
                {
                }
            }
        }
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);
        // 切换到插件模式时保留链路配置，移除 raw 模式的 send、recv 与 frames 节点
        if (root["comm"] && root["comm"].IsMap())
        {
            root["comm"].remove("send");
            root["comm"].remove("recv");
        }
        if (root["frames"])
            root.remove("frames");
        root["type"] = newType;
        m_TypeDoc = root;
        m_PluginMode = true;
        m_ProtocolType = newType;
        m_Model = proto::Model{};
        LoadLinkConfigFromDoc();
        LoadProfileForProtocol();
        UnsubscribeLive();
        ++m_TypeRevision;
        m_Status.Set((std::string(TR("Protocol type: ")) + newType).c_str());
    }
    if (m_Session.Edited(SerializeCurrent()))
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
}

// 绘制协议类型下拉框，汇总 raw 与插件提供者并处理只读禁用及变更请求
void ProtocolEditorPanel::DrawProtocolTypeCombo()
{
    std::vector<std::pair<std::string, std::string>> options;
    options.emplace_back("raw", "自定义帧 (raw)");
    if (m_PluginMgr)
    {
        for (const auto& provider : m_PluginMgr->GetProtocolProviders())
        {
            const bool exists = std::any_of(options.begin(), options.end(),
                [&](const auto& o) { return o.first == provider.first; });
            if (!exists)
                options.emplace_back(provider.first, provider.second);
        }
    }

    std::string currentLabel;
    for (const auto& option : options)
    {
        if (option.first == m_ProtocolType)
        {
            currentLabel = (option.first == "raw")
                ? option.second
                : option.second + " (" + option.first + ")";
            break;
        }
    }
    // 当前类型未在插件列表找到时追加不可用占位项，保留原类型标识
    if (currentLabel.empty())
    {
        currentLabel = m_ProtocolType + " (插件不可用)";
        options.emplace_back(m_ProtocolType, currentLabel);
    }

    ImGui::TextUnformatted("协议类型");
    ImGui::SameLine();
    const bool readOnly = RuntimeManager::GlobalMode() != 0;
    ImGui::BeginDisabled(readOnly);
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::BeginCombo("##protocol_type", currentLabel.c_str()))
    {
        for (const auto& option : options)
        {
            const bool selected = option.first == m_ProtocolType;
            std::string label = option.second;
            if (option.first == "raw")
                label = "自定义帧 (raw)";
            else if (label.find("(" + option.first + ")") == std::string::npos)
                label += " (" + option.first + ")";
            if (ImGui::Selectable(label.c_str(), selected))
            {
                if (!selected)
                    RequestTypeChange(option.first);
            }
            if (selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    uitargets::SetLastItem("proto.type");
    ImGui::EndDisabled();
}

// ----------------------------------------------------------------------------
// 撤销重做与编辑历史
// ----------------------------------------------------------------------------
// 判断是否可执行撤销，涵盖会话历史栈及尚未提交的当前编辑差异
bool ProtocolEditorPanel::CanUndo() const
{
    if (m_Session.CanUndoHistory())
        return true;
    if (m_UndoSeen.empty())
        return false;
    return SerializeCurrent() != m_UndoSeen;
}
// 判断是否可执行重做，要求会话可重做且当前不存在未提交的编辑变更
bool ProtocolEditorPanel::CanRedo() const
{
    if (!m_Session.CanRedoHistory())
        return false;
    return m_UndoSeen.empty() || SerializeCurrent() == m_UndoSeen;
}

// 将 m_UndoSeen 到 state 的快照命令压入会话历史栈并更新基线
void ProtocolEditorPanel::CommitUndoSnapshot(const std::string& state)
{
    if (state.empty() || state == m_UndoSeen)
        return;
    if (m_UndoSeen.empty())
    {
        m_UndoSeen = state;
        return;
    }
    m_Session.PushCommand(std::make_unique<SnapshotCommand>(m_UndoSeen, state,
        [this](const std::string& text) { RestoreHistoryState(text); }));
    m_UndoSeen = state;
}

// 在可编辑状态下立即将当前序列化状态提交为一次撤销快照
void ProtocolEditorPanel::PushUndo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    CommitUndoSnapshot(SerializeCurrent());
}

// 在 ImGui 控件编辑结束失活时提交撤销快照
void ProtocolEditorPanel::TrackEditEnd()
{
    if (ImGui::IsItemDeactivatedAfterEdit() && RuntimeManager::GlobalMode() == 0)
        CommitUndoSnapshot(SerializeCurrent());
}

// 每帧轮询当前状态与 ImGui 激活控件，在安全时机自动归档撤销快照
void ProtocolEditorPanel::UpdateUndoHistory()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    const std::string now = SerializeCurrent();
    if (now.empty())
        return;
    if (m_UndoSeen.empty())
    {
        m_UndoSeen = now;
        m_UndoActiveId = 0;
        return;
    }
    const ImGuiID active = GImGui ? GImGui->ActiveId : 0;
    if (now == m_UndoSeen)
    {
        m_UndoActiveId = active;
        return;
    }
    // 仅当控件失焦或焦点切换至新控件时提交快照，防止连续编辑生成过多记录
    if (active == 0 || (m_UndoActiveId != 0 && active != m_UndoActiveId))
        CommitUndoSnapshot(now);
    m_UndoActiveId = active;
}

// 从历史快照 YAML 文本恢复 raw 模型或插件文档状态并刷新类型版本
void ProtocolEditorPanel::RestoreHistoryState(const std::string& text)
{
    try
    {
        const YAML::Node root = YAML::Load(text);
        std::string type = "raw";
        if (root && root.IsMap() && root["type"] && root["type"].IsScalar())
            type = root["type"].as<std::string>();
        const std::string lower = rui::ToLower(type);

        UnsubscribeLive();
        m_PendingType.clear();
        m_FixedEditIndex = -1;
        m_OpenFixedEditor = false;
        if (lower == "raw" || lower.empty())
        {
            proto::Model model;
            if (!model.Deserialize(text))
            {
                m_Status.Set(TR("Undo state is not a valid protocol"), true);
                return;
            }
            m_Model = std::move(model);
            m_PluginMode = false;
            m_ProtocolType = "raw";
            m_TypeDoc = YAML::Node();
            m_Profile = hostprofile::Profile{};
            // 恢复 raw 状态后将 m_FrameIndex 钳位到现有帧索引范围
            m_FrameIndex = m_Model.Frames().empty() ? 0
                : std::clamp(m_FrameIndex, 0, (int)m_Model.Frames().size() - 1);
            m_Selected = -1;
        }
        else
        {
            m_Model = proto::Model{};
            m_PluginMode = true;
            m_ProtocolType = type;
            m_TypeDoc = root;
            LoadLinkConfigFromDoc();
            LoadProfileForProtocol();
            m_FrameIndex = 0;
            m_Selected = -1;
        }
        ++m_TypeRevision;
    }
    catch (...)
    {
        m_Status.Set(TR("Undo state is not valid YAML"), true);
    }
}

// 提交当前变更后执行撤销，成功时重置 ImGui 焦点状态并触发自动保存
void ProtocolEditorPanel::Undo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    CommitUndoSnapshot(SerializeCurrent());
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(SerializeCurrent(), snap, command))
    {
        m_Status.Set(TR("Nothing to undo"));
        return;
    }
    if (command)
    {
        // 调用 ClearActiveID 清除当前输入焦点，避免控件缓冲覆盖撤销后的值
        ImGui::ClearActiveID();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Undone"));
    }
}
// 提交当前变更后执行重做，成功时重置 ImGui 焦点状态并触发自动保存
void ProtocolEditorPanel::Redo()
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    CommitUndoSnapshot(SerializeCurrent());
    std::string snap;
    bool command = false;
    if (!m_Session.Redo(SerializeCurrent(), snap, command))
    {
        m_Status.Set(TR("Nothing to redo"));
        return;
    }
    if (command)
    {
        ImGui::ClearActiveID();
        m_UndoSeen = SerializeCurrent();
        m_UndoActiveId = 0;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
        m_Status.Set(TR("Redone"));
    }
}

// ----------------------------------------------------------------------------
// 帧字段行操作
// ----------------------------------------------------------------------------
// 删除当前帧指定索引的字段并在删除前记录撤销快照，同步修正选中索引
void ProtocolEditorPanel::DeleteRow(int index)
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
        return;
    auto& fields = m_Model.Frames()[m_FrameIndex].fields;
    if (index < 0 || index >= (int)fields.size())
        return;
    PushUndo();
    fields.erase(fields.begin() + index);
    if (m_Selected >= (int)fields.size())
        m_Selected = (int)fields.size() - 1;
    m_Status.Set(TR("Field deleted"));
}
// 在当前协议帧指定位置插入唯一命名的空字段并记录撤销点
void ProtocolEditorPanel::InsertEmptyRow(int at)
{
    if (RuntimeManager::GlobalMode() != 0)
        return;
    if (m_FrameIndex < 0 || m_FrameIndex >= (int)m_Model.Frames().size())
        return;
    auto& fields = m_Model.Frames()[m_FrameIndex].fields;
    if (at < 0 || at >(int)fields.size())
        at = (int)fields.size();
    proto::FieldRow row;
    char name[64];
    int n = 1;
    do
    {
        std::snprintf(name, sizeof(name), "field%d", n++);
    } while (m_Model.HasName(m_Model.Frames()[m_FrameIndex], name));
    row.name = name;
    PushUndo();
    fields.insert(fields.begin() + at, row);
    m_Selected = at;
    m_Status.Set(TR("Empty field inserted"));
}

// ----------------------------------------------------------------------------
// 文件持久化与保存
// ----------------------------------------------------------------------------
// 弹出另存为对话框并在切换会话路径后重置撤销基线并保存
void ProtocolEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Protocol (*.protocol)|*.protocol||", "protocol");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    m_UndoSeen = SerializeCurrent();
    m_UndoActiveId = 0;
    if (SaveNow())
    {
        m_Status.Set(TR("Saved as ") + picked);
    }
    else
        m_Status.Set(TR("Save As failed"), true);
}
// 序列化当前协议内容并提交文档会话保存，返回是否成功入队
bool ProtocolEditorPanel::SaveNow()
{
    const std::string text = SerializeCurrent();
    if (text.empty())
        return false;
    const uint64_t gen = m_Session.Save(DocumentKind::Protocol, text + "\n");
    if (gen == 0)
        return false;
    m_Status.Set(TR("Saving..."));
    return true;
}

// ----------------------------------------------------------------------------
// 主界面绘制与剪贴板交互
// ----------------------------------------------------------------------------
// 绘制协议编辑器窗口、剪贴板操作并同步自动保存与外部变更
void ProtocolEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    if (pOpen)
        m_Open = *pOpen;
    const size_t slash = m_Path.find_last_of("\\/");
    const std::string fileName = (slash == std::string::npos) ? m_Path : m_Path.substr(slash + 1);
    const std::string title = (fileName.empty() ? std::string(TR("Protocol (Field-level)")) : fileName) +
        "###protoeditor:" + m_Path;
    // BeginDocumentWindow 返回 false 时仍需配对调用 ImGui::End
    if (!filepanel::BeginDocumentWindow(this, title.c_str(), &m_Open, m_Window, ImVec2(980, 620), 0, true))
    {
        ImGui::End();
        return;
    }
    ApplyPendingType();
    const int globalMode = RuntimeManager::GlobalMode();
    if (globalMode != 0)
        ImGui::TextDisabled("%s", TR("Read-only: running"));
    // 切回编辑态时若仍存在活跃订阅则立即退订实时数据流
    else if (!m_SubscribedFrame.empty())
        UnsubscribeLive();
    if (m_PluginMode)
    {
        DrawPluginDocument();
        ImGui::End();
        return;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::BeginChild("##visual", ImVec2(m_ShowYaml ? avail.x - yamlW - 8.0f : 0.0f, 0),
        true);
    const ImVec2 linkMin = ImGui::GetCursorScreenPos();
    DrawCommConfig(true, false);
    ImGui::Separator();
    DrawProtocolTypeCombo();
    {
        const ImVec2 linkMax(linkMin.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y);
        // 合并连接配置与协议类型选择区坐标并注册为 proto.link 区域
        uitargets::Set("proto.link", linkMin, linkMax);
    }
    ImGui::Separator();
    DrawCommConfig(false, true);
    ImGui::Separator();
    DrawTable();
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        // 运行态切换选中协议帧时自动切换实时通道订阅目标
        if (RuntimeManager::GlobalMode() != 0 && m_SubscribedFrame != m_Model.Frames()[m_FrameIndex].name)
            SubscribeLive(m_Model.Frames()[m_FrameIndex]);
        DrawLiveFrame(m_Model.Frames()[m_FrameIndex]);
    }
    DrawInsertPopup();
    if (m_FrameIndex >= 0 && m_FrameIndex < (int)m_Model.Frames().size())
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None; std::string reqText; filepanel::TakeClipboard(m_Path, req, reqText); const bool copy = req == filepanel::ClipboardRequest::Copy || req == filepanel::ClipboardRequest::Cut; const bool cut = req == filepanel::ClipboardRequest::Cut; const bool paste = req == filepanel::ClipboardRequest::Paste;
        auto& frame = m_Model.Frames()[m_FrameIndex];
        auto& fields = frame.fields;
        // 未选中有效字段行时复制或剪切整帧，且剪切至少保留一帧
        if ((copy || cut) && (m_Selected < 0 || m_Selected >= (int)fields.size()))
        {
            const std::string yaml = m_Model.SerializeFrame(frame);
            if (!yaml.empty())
            {
                clipboard::Set(yaml);
                filepanel::SetClipboardResult(true, "Copied protocol frame");
                if (cut && m_Model.Frames().size() > 1)
                {
                    PushUndo();
                    m_Model.Frames().erase(m_Model.Frames().begin() + m_FrameIndex);
                    if (m_FrameIndex >= (int)m_Model.Frames().size())
                        m_FrameIndex = (int)m_Model.Frames().size() - 1;
                    m_Selected = -1;
                }
            }
        }
        if ((copy || cut) && m_Selected >= 0 && m_Selected < (int)fields.size())
        {
            const auto& f = fields[m_Selected];
            YAML::Emitter out;
            out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "protocol_field";
            out << YAML::Key << "field" << YAML::Value << YAML::BeginMap;
            out << YAML::Key << "name" << YAML::Value << f.name;
            out << YAML::Key << "group" << YAML::Value << f.group;
            out << YAML::Key << "visible" << YAML::Value << f.visible;
            out << YAML::Key << "type" << YAML::Value << proto::ScalarName(f.scalar);
            out << YAML::Key << "source" << YAML::Value << proto::FieldSourceName(f.source);
            if (f.source == proto::FieldSource::Computed)
            {
                out << YAML::Key << "compute" << YAML::Value << proto::FieldComputeName(f.compute);
                out << YAML::Key << "cover" << YAML::Value << proto::FieldCoverName(f.cover);
            }
            if (f.source == proto::FieldSource::Fixed)
            {
                if (!f.rawData.empty())
                {
                    out << YAML::Key << "value" << YAML::Value << YAML::BeginSeq;
                    for (int b : f.rawData) out << b;
                    out << YAML::EndSeq;
                }
                else
                    out << YAML::Key << "value" << YAML::Value << f.fixValue;
            }
            if (f.source == proto::FieldSource::Writable)
                out << YAML::Key << "default" << YAML::Value << f.defaultValue;
            out << YAML::Key << "unit" << YAML::Value << f.unit;
            if (f.hasRange)
            {
                out << YAML::Key << "range" << YAML::Value
                    << YAML::BeginSeq << f.rangeMin << f.rangeMax << YAML::EndSeq;
            }
            out << YAML::Key << "step" << YAML::Value << f.step;
            out << YAML::Key << "decimals" << YAML::Value << f.decimals;
            out << YAML::Key << "true_label" << YAML::Value << f.trueLabel;
            out << YAML::Key << "false_label" << YAML::Value << f.falseLabel;
            if (!f.enums.empty())
            {
                out << YAML::Key << "enum" << YAML::Value << YAML::BeginMap;
                for (const auto& e : f.enums)
                    out << YAML::Key << e.value << YAML::Value << e.label;
                out << YAML::EndMap;
            }
            out << YAML::Key << "scale" << YAML::Value << f.scale;
            out << YAML::Key << "offset" << YAML::Value << f.offset;
            out << YAML::Key << "bit" << YAML::Value << f.bit;
            out << YAML::EndMap << YAML::EndMap;
            clipboard::Set(out.c_str());
            filepanel::SetClipboardResult(true, "Copied protocol field");
            if (cut)
            {
                PushUndo();
                fields.erase(fields.begin() + m_Selected);
                m_Selected = -1;
            }
        }
        if (paste)
        {
            bool pasted = false;
            const std::string clip = reqText; if (!clip.empty())
            {
                // 容错解析剪贴板 YAML 内容并为粘贴的帧或字段自动编号消重
                try
                {
                    YAML::Node root = YAML::Load(clip);
                    const std::string clipType = clipboard::TypeOf(clip);
                    if (clipType == "protocol_frame")
                    {
                        proto::Frame nf;
                        if (m_Model.DeserializeFrame(clip, nf))
                        {
                            std::string base = nf.name.empty() ? "Frame" : nf.name;
                            int k = 1;
                            auto frameUsed = [&](const std::string& name) {
                                for (const auto& f : m_Model.Frames())
                                    if (f.name == name) return true;
                                return false;
                                };
                            while (frameUsed(nf.name))
                                nf.name = base + "_" + std::to_string(k++);
                            PushUndo();
                            const int at = m_FrameIndex + 1;
                            m_Model.Frames().insert(m_Model.Frames().begin() + at, std::move(nf));
                            m_FrameIndex = at;
                            filepanel::SetClipboardResult(true, "Pasted protocol frame");
                            pasted = true;
                            m_Selected = -1;
                        }
                    }
                    else if (root["type"] && root["type"].as<std::string>() == "protocol_field" && root["field"])
                    {
                        YAML::Node wrap(YAML::NodeType::Map);
                        wrap["fields"].push_back(root["field"]);
                        std::vector<proto::FieldRow> rows;
                        std::string err;
                        if (proto::Model::ParseFragment(YAML::Dump(wrap), rows, err) &&
                            rows.size() == 1)
                        {
                            proto::FieldRow f = std::move(rows.front());
                            std::string base = f.name;
                            int k = 1;
                            while (m_Model.HasName(frame, f.name))
                                f.name = base + "_" + std::to_string(k++);
                            PushUndo();
                            const int at = (m_Selected >= 0 && m_Selected < (int)fields.size())
                                ? m_Selected + 1 : (int)fields.size();
                            fields.insert(fields.begin() + at, std::move(f));
                            m_Selected = at;
                            filepanel::SetClipboardResult(true, "Pasted protocol field");
                            pasted = true;
                        }
                    }
                }
                catch (...) {}
                if (!pasted)
                    filepanel::SetClipboardResult(false,
                        "Clipboard does not contain a protocol field or frame");
            }
        }
    }
    {
        // 通过全量序列化文本比对检测内容变更并调度自动保存
        const std::string now = m_Model.Serialize();
        if (!now.empty() && m_Session.Edited(now))
            filepanel::ScheduleAutoSaveFor(this, [this]() { return SaveNow(); });
    }
    bool ok = false;
    std::string err;
    if (m_Session.Poll(ok, err))
    {
        if (ok)
            m_Status.Clear();
        else
            m_Status.Set(TR("Save failed: ") + err, true);
    }
    // 关闭窗口时若仍有未保存修改则立即触发一次保存
    if (!m_Open && m_Session.Dirty())
        SaveNow();
    ImGui::EndChild();
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, m_Model.Serialize());
    // 磁盘文件变更时仅在本地无脏数据前提下重载，否则保留编辑
    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            if (m_Model.Load(m_Path))
            {
                m_UndoSeen = m_Model.Serialize();
                m_UndoActiveId = 0;
                m_Session.ExternalLoaded(m_UndoSeen);
                m_Status.Set(TR("File changed on disk, reloaded"));
            }
        }
        else
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
    }
    UpdateUndoHistory();
    if (m_Status.error)
        m_Status.Draw();
    ImGui::End();
}
