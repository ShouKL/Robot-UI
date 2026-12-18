// ==========================================================================
// AssetEditor.cpp — 手柄 / 图传文件编辑器
// ==========================================================================
#include "AssetEditor.h"
#include "../io/AtomicFile.h"
#include "../core/Clipboard.h"
#include "../core/Command.h"
#include "FilePanel.h"
#include "..\model\Input.h"
#include "..\ui\YamlPane.h"
#include "..\ui\Style.h"
#include "..\model\Stream.h"
#include "..\ui\Style.h"
#include "Walnut/Core/Log.h"
#include <yaml-cpp/yaml.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <cstdlib>
#include <cstring>
#include <filesystem>
namespace fs = std::filesystem;
namespace
{
    void SetName(char* dst, size_t size, const std::string& src)
    {
        std::snprintf(dst, size, "%s", src.c_str());
    }
} // namespace (SetName 之外的工具函数都是全局的，工程加载也要用)
// gamepad：name / device / axes / buttons
bool LoadInputFile(const std::string& path, InputMapper& out)
{
    try
    {
        const YAML::Node root = YAML::LoadFile(path);
        const YAML::Node gp = root["input"] ? root["input"] : (root["gamepad"] ? root["gamepad"] : root);
        out = InputMapper{};
        out.id = 1;
        out.isSelected = true;
        SetName(out.name, sizeof(out.name),
            gp["name"] ? gp["name"].as<std::string>() : fs::u8path(path).stem().string());
        const std::string dev = gp["device"] ? gp["device"].as<std::string>() : std::string("xbox");
        out.gamepad_type = (dev == "custom") ? InputType::Custom : InputType::Xbox;
        out.deviceRaw = dev;
        // type: xbox / keyboard / custom；缺省按 device 推断
        out.inputType = gp["type"] ? gp["type"].as<std::string>()
            : (dev == "custom" ? "custom" : "xbox");
        out.baseType = gp["base"] ? gp["base"].as<std::string>() : "xbox";
        if (out.inputType == "keyboard")
            out.gamepad_type = InputType::Keyboard;
        else if (out.inputType == "custom")
            out.gamepad_type = InputType::Custom;
        else
            out.gamepad_type = InputType::Xbox;
        out.deviceName = gp["name"] ? gp["name"].as<std::string>() : fs::u8path(path).stem().string();
        // source: {kind, index} —— 之前完全没读，保存一次就会把设备选择丢掉
        if (const YAML::Node srcN = gp["source"]; srcN && srcN.IsMap())
        {
            if (srcN["kind"])  out.sourceKind = srcN["kind"].as<std::string>();
            if (srcN["index"]) out.sourceIndex = srcN["index"].as<int>();
        }
        // 文件里 type 与 source 可能错配（例如先存成键盘类型再改成 Xbox）：按 type 纠正
        if (out.gamepad_type != InputType::Keyboard && out.sourceKind == "keyboard")
        {
            out.sourceKind = "xinput";
            out.sourceIndex = 0;
        }
        else if (out.gamepad_type == InputType::Keyboard)
        {
            out.sourceKind = "keyboard";
            out.sourceIndex = 0;
        }
        int keyId = 1;
        for (const char* k : { "axes", "buttons" })
        {
            const bool analog = (std::string(k) == "axes");
            if (const YAML::Node seq = gp[k]; seq && seq.IsSequence())
            {
                for (const auto& e : seq)
                {
                    if (!e["key"]) continue;
                    const std::string key = e["key"].as<std::string>();
                                        
                    // 键名已统一为字段名（A / LSX / LT …）：gamepad_key 默认与字段同名
                    KeyMapping m;
                    m.key_id = keyId++;
                    m.key_name = key;
                    // 自定义类型：字段名只是名字，"绑到哪个物理键"完全看 physical:
                    // 固定类型：字段名就是物理键名，天然已绑定
                    if (out.gamepad_type == InputType::Custom)
                    {
                        m.gamepad_key = e["physical"] ? e["physical"].as<std::string>() : std::string();
                        m.is_bound = e["physical"].IsDefined();
                    }
                    else
                    {
                        m.gamepad_key = key;
                        m.is_bound = true;
                    }
                    m.is_analog = analog;
                    out.mappings.push_back(m);
                }
            }
        }
        return true;
    }
    catch (const std::exception& e)
    {
        WL_ERROR_TAG("ASSET", "手柄读取失败 {}: {}", path, e.what());
        return false;
    }
}
std::string InputToText(const InputMapper& m)
{
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "input" << YAML::Value << YAML::BeginMap;
    out << YAML::Key << "name" << YAML::Value << m.name;
    out << YAML::Key << "type" << YAML::Value
        << (m.gamepad_type == InputType::Keyboard ? "keyboard"
            : (m.gamepad_type == InputType::Custom ? "custom" : "xbox"));
    if (m.gamepad_type == InputType::Custom)
        out << YAML::Key << "base" << YAML::Value << (m.baseType.empty() ? "xbox" : m.baseType);
    out << YAML::Key << "device" << YAML::Value
        << (m.deviceRaw.empty()
                ? (m.gamepad_type == InputType::Custom ? "custom" : "xbox")
                : m.deviceRaw);
    if (m.sourceKind != "auto" || m.sourceIndex != 0 || m.gamepad_type == InputType::Keyboard)
    {
        out << YAML::Key << "source" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "kind" << YAML::Value << m.sourceKind;
        out << YAML::Key << "index" << YAML::Value << m.sourceIndex;
        out << YAML::EndMap;
    }
    // 直接遍历 mappings（字段名 + 绑定关系都在这里；顺序 = 加载/新增顺序）
    for (const char* kind : { "axes", "buttons" })
    {
        const bool analog = (std::string(kind) == "axes");
        out << YAML::Key << kind << YAML::Value << YAML::BeginSeq;
        for (const auto& mp : m.mappings)
        {
            if (mp.is_analog != analog)
                continue;
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "key" << YAML::Value << mp.key_name;
            // custom：只要绑定就写 physical（即使同名，否则读回来会当成未绑定）
            // 固定类型：axes/buttons 只是自定义数据备份，偏离同名时才写
            if (mp.is_bound && !mp.gamepad_key.empty() &&
                (m.gamepad_type == InputType::Custom || mp.gamepad_key != mp.key_name))
            {
                out << YAML::Key << "physical" << YAML::Value << mp.gamepad_key;
            }
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
    }
    out << YAML::EndMap << YAML::EndMap;
    return out.good() ? std::string(out.c_str()) : std::string();
}
AssetEditorPanel::AssetEditorPanel()
{
    m_StreamMgr = std::make_unique<LiveStreamManager>();
}
AssetEditorPanel::~AssetEditorPanel()
{
    filepanel::Forget(this);
    filepanel::CancelAutoSaveFor(this);
    m_StreamMgr.reset();
    m_PadMgr.reset();
}
void AssetEditorPanel::OpenInput(const std::string& path)
{
    m_Kind = Kind::Input;
    m_Path = path;
    m_Session.Open(path);
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_DockFrames = 3;
    if (!m_PadMgr)
        m_PadMgr = std::make_unique<InputEditor>();
    if (Load())
        m_Open = true;
}
void AssetEditorPanel::OpenStream(const std::string& path)
{
    m_Kind = Kind::Stream;
    m_Path = path;
    m_Session.Open(path);
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_DockFrames = 3;
    if (Load())
        m_Open = true;
}
void AssetEditorPanel::OnStreamRenamed(const std::string& newPath, const std::string& newName)
{
    if (m_Kind != Kind::Stream)
        return;
    m_Path = newPath;
    if (m_StreamMgr)
        if (LiveStream* s = m_StreamMgr->GetSelectedDevice())
            SetName(s->name, sizeof(s->name), newName);
    m_Session.Open(m_Path);
    m_Status.Set(TR("File name updated"));
}
static std::string ReadAllText(const std::string& path)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in.is_open())
        return std::string();
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
std::string AssetEditorPanel::SerializeCurrent()
{
    if (m_Kind == Kind::Input && m_PadMgr)
    {
        return InputToText(m_PadMgr->Mapper());
    }
    else if (m_Kind == Kind::Stream && m_StreamMgr)
    {
        LiveStream* s = m_StreamMgr->GetSelectedDevice();
        if (s)
            return SerializeStreamText(*s);
    }
    return std::string();
}
bool AssetEditorPanel::Load()
{
    if (m_Path.empty())
        return false;
    if (m_Kind == Kind::Input)
    {
        InputMapper mapper;
        if (!LoadInputFile(m_Path, mapper))
            return false;
        m_PadMgr->Load(mapper);
        // 把"下一个可用 id"推到已加载的最大 id 之后，避免新增字段拿到重复 id（改名会串行）
        m_PadMgr->Mapper().UpdateNextKeyID();
        filepanel::CancelAutoSaveFor(this);
        m_AutoSaveScheduled = false;
        // Load 不重建画布用的「物理键 → 逻辑名」表，这里补一次，否则手柄图上是空框
        if (auto* m = &m_PadMgr->Mapper())
        {
            m->RefreshBoundKeys();
            WL_INFO_TAG("ASSET", "绑定表重建：{} 个物理键有绑定（mappings {} 条）",
                (int)m->GetKeyBoundActions().size(), (int)m->mappings.size());
        }
        WL_INFO_TAG("ASSET", "手柄编辑器 '{}': {} 个 key",
            fs::u8path(m_Path).filename().string(), (int)mapper.mappings.size());
    }
    else if (m_Kind == Kind::Stream)
    {
        LiveStream s;
        if (!LoadStreamFile(m_Path, s))
            return false;
        std::vector<LiveStream> items{ s };
        m_StreamMgr->LoadItems(items);
        m_StreamMgr->SelectItem(0);
        WL_INFO_TAG("ASSET", "图传编辑器 '{}': {}",
            fs::u8path(m_Path).filename().string(), s.GetUrl());
        WL_INFO_TAG("ASSET", "生成的管线: {}", s.BuildPipelineString());
    }
    // 两类资产都必须以“加载后的序列化结果”作为脏检测基线
    const std::string baseline = SerializeCurrent();
    m_Session.Loaded(baseline);
    m_EditSnapshotPushed = false;
    m_EditStateValid = false;
    if (m_PadMgr) m_CommittedPad = m_PadMgr->Mapper();
    if (m_StreamMgr) m_CommittedStreams = m_StreamMgr->GetAllItems();
    filepanel::CancelAutoSaveFor(this);
    m_AutoSaveScheduled = false;
    return true;
}
void AssetEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Input (*.input)|*.input|Stream (*.stream)|*.stream||", "gamepad");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    if (Save())
        m_Status.Set(TR("Saved as ") + fs::u8path(picked).filename().string());
    else
        m_Status.Set(TR("Save As failed"), true);
}


bool AssetEditorPanel::SaveNow()
{
    return Save();
}
bool AssetEditorPanel::Save()

{
    const std::string text = SerializeCurrent();
    if (text.empty())
        return false;
    filepanel::CancelAutoSaveFor(this);
    m_AutoSaveScheduled = false;
    const DocumentKind kind = m_Kind == Kind::Stream ? DocumentKind::Stream : DocumentKind::Input;
    const uint64_t gen = m_Session.Save(kind, text + "\n");
    if (gen == 0)
        return false;
    WL_TRACE_TAG("ASSET", "submit '{}'", fs::u8path(m_Path).filename().string());
    return true;
}
void AssetEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    char title[512];
    std::snprintf(title, sizeof(title), "%s%s###assetfile:%s",
        m_Session.Dirty() ? "* " : "", fs::u8path(m_Path).filename().string().c_str(), m_Path.c_str());
    if (m_DockFrames > 0)
    {
        --m_DockFrames;
        if (ImGuiContext* ctx = ImGui::GetCurrentContext())
            if (ctx->CurrentWindow)
                ImGui::SetNextWindowDockID(ImGui::GetID("MyDockspace"), ImGuiCond_Always);
    }
    else
    {
        ImGui::SetNextWindowSize(ImVec2(1000, 700), ImGuiCond_FirstUseEver);
    }
    m_Focus.Apply();
    if (!ImGui::Begin(title, &m_Open))
    {
        ImGui::End();
        return;
    }
    // 顶部一行：路径 + YAML 开关（旧文件窗口的样子）
    // 统一的保存契约：窗口获得焦点时登记，Ctrl+S 才能存到"你正在看的文件"
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows))
        filepanel::MarkFocused(this);
    if (!m_EditStateValid &&
        (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left)))
    {
        if (m_Kind == Kind::Input && m_PadMgr)
            m_BeforePad = m_PadMgr->Mapper();
        else if (m_Kind == Kind::Stream && m_StreamMgr)
            m_BeforeStreams = m_StreamMgr->GetAllItems();
        m_EditStateValid = true;
    }
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float  yamlW = m_ShowYaml ? (avail.x * 0.42f) : 0.0f;
    ImGui::BeginChild("##visual", ImVec2(m_ShowYaml ? avail.x - yamlW - 8.0f : 0.0f, 0),
        true, ImGuiWindowFlags_NoScrollbar);
    if (m_Kind == Kind::Input && m_PadMgr)
        m_PadMgr->DrawContent();
    else if (m_Kind == Kind::Stream && m_StreamMgr)
        m_StreamMgr->DrawContent();
    ImGui::EndChild();
    // 图传配置复制 / 剪切 / 粘贴
    if (m_Kind == Kind::Stream && m_StreamMgr)
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None; std::string reqText; filepanel::TakeClipboard(m_Path, req, reqText); const bool copy = req == filepanel::ClipboardRequest::Copy || req == filepanel::ClipboardRequest::Cut; const bool cut = req == filepanel::ClipboardRequest::Cut; const bool paste = req == filepanel::ClipboardRequest::Paste;
        if (copy || cut)
        {
            const LiveStream* selected = m_StreamMgr->GetSelectedDevice();
            const std::string raw = selected ? SerializeStreamText(*selected) : std::string();
            std::string yaml;
            if (!raw.empty())
            {
                try
                {
                    YAML::Emitter out;
                    out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "stream";
                    out << YAML::Key << "stream" << YAML::Value << YAML::Load(raw)["stream"];
                    out << YAML::EndMap;
                    yaml = out.c_str();
                }
                catch (...) { yaml = raw; }
            }
            if (!yaml.empty())
            {
                clipboard::Set(yaml);
                filepanel::SetClipboardResult(true, cut ? "Cut stream configuration" : "Copied stream configuration");
                if (cut)
                {
                    const int idx = m_StreamMgr->GetSelectedIndex();
                    if (idx >= 0)
                        m_StreamMgr->RemoveItem(m_StreamMgr->GetItemId(idx));
                }
            }
            else
                filepanel::SetClipboardResult(false, "Nothing selected");
        }
        if (paste)
        {
            const std::string clip = reqText; if (!clip.empty())
            {
                bool pasted = false;
                try
                {
                    YAML::Node root = YAML::Load(clip);
                    if (root["stream"])
                    {
                        LiveStream ls;
                        const std::string nameSeed = fs::u8path(m_Path).stem().string() + "_copy";
                        const bool loaded = LoadStreamText(clip, nameSeed, ls);
                        if (loaded)
                        {
                            m_StreamMgr->AddItem();
                            const int idx = m_StreamMgr->GetItemCount() - 1;
                            if (LiveStream* dst = m_StreamMgr->GetDeviceByIndex(idx))
                            {
                                *dst = ls;
                                std::string base = fs::u8path(m_Path).stem().string() + "_copy";
                                std::string name = base;
                                int n = 1;
                                bool dup = true;
                                while (dup)
                                {
                                    dup = false;
                                    for (int i = 0; i < m_StreamMgr->GetItemCount(); ++i)
                                        if (i != idx && std::strcmp(m_StreamMgr->GetDeviceByIndex(i)->name, name.c_str()) == 0)
                                        {
                                            dup = true;
                                            name = base + "_" + std::to_string(n++);
                                            break;
                                        }
                                }
                                SetName(dst->name, sizeof(dst->name), name);
                                m_StreamMgr->SelectItem(idx);
                                pasted = true;
                            }
                        }
                    }
                }
                catch (...) {}
                filepanel::SetClipboardResult(pasted, pasted ? "Pasted stream configuration"
                    : "Clipboard does not contain a stream");
            }
        }
    }
    // 手柄映射复制 / 剪切 / 粘贴
    if (m_Kind == Kind::Input && m_PadMgr)
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None; std::string reqText; filepanel::TakeClipboard(m_Path, req, reqText); const bool copy = req == filepanel::ClipboardRequest::Copy || req == filepanel::ClipboardRequest::Cut; const bool cut = req == filepanel::ClipboardRequest::Cut; const bool paste = req == filepanel::ClipboardRequest::Paste;
        InputMapper& mapper = m_PadMgr->Mapper();
        const std::string selected = mapper.GetSelectedKey();
        auto findSelected = [&]() -> KeyMapping* {
            for (auto& m : mapper.mappings)
                if (m.key_name == selected) return &m;
            return nullptr;
            };
        if ((copy || cut) && !selected.empty())
        {
            if (KeyMapping* m = findSelected())
            {
                YAML::Emitter out;
                out << YAML::BeginMap << YAML::Key << "type" << YAML::Value << "gamepad_mapping";
                out << YAML::Key << "key_name" << YAML::Value << m->key_name;
                out << YAML::Key << "gamepad_key" << YAML::Value << m->gamepad_key;
                out << YAML::Key << "is_analog" << YAML::Value << m->is_analog;
                out << YAML::Key << "x" << YAML::Value << m->key_pos.x;
                out << YAML::Key << "y" << YAML::Value << m->key_pos.y;
                out << YAML::EndMap;
                clipboard::Set(out.c_str());
                filepanel::SetClipboardResult(true, cut ? "Cut gamepad mapping" : "Copied gamepad mapping");
                if (cut)
                {
                    for (auto it = mapper.mappings.begin(); it != mapper.mappings.end(); ++it)
                        if (it->key_name == selected)
                        {
                            mapper.mappings.erase(it);
                            mapper.SetSelectedKey("");
                            break;
                        }
                }
            }
        }
        if (paste)
        {
            bool pasted = false;
            const std::string clip = reqText; if (!clip.empty())
            {
                try
                {
                    YAML::Node n = YAML::Load(clip);
                    if (clipboard::IsType(clip, "gamepad_mapping"))
                    {
                        KeyMapping m;
                        m.key_name = n["key_name"] ? n["key_name"].as<std::string>() : "Key";
                        m.gamepad_key = n["gamepad_key"] ? n["gamepad_key"].as<std::string>() : "";
                        m.is_analog = n["is_analog"] ? n["is_analog"].as<bool>() : false;
                        m.key_pos = ImVec2(n["x"] ? n["x"].as<float>() : 0.0f,
                            n["y"] ? n["y"].as<float>() : 0.0f);
                        m.is_bound = !m.gamepad_key.empty();
                        int nextId = 1;
                        for (const auto& old : mapper.mappings)
                            nextId = std::max(nextId, old.key_id + 1);
                        m.key_id = nextId;
                        std::string base = m.key_name;
                        int k = 1;
                        auto nameUsed = [&](const std::string& name) {
                            for (const auto& old : mapper.mappings)
                                if (old.key_name == name) return true;
                            return false;
                            };
                        while (nameUsed(m.key_name))
                            m.key_name = base + "_" + std::to_string(k++);
                        mapper.mappings.push_back(m);
                        mapper.SetSelectedKey(m.key_name);
                        filepanel::SetClipboardResult(true, "Pasted gamepad mapping");
                        pasted = true;
                    }
                }
                catch (...) {}
            }
            if (paste && !pasted)
                filepanel::SetClipboardResult(false, "Clipboard does not contain a gamepad mapping");
        }
    }
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, std::string());
    // ---- 统一自动保存：内容变了就停手 0.6s 写盘 ----
    {
    const std::string now = SerializeCurrent();
    // 字段编辑：第一次偏离 baseline 时把 baseline 压入文档历史，
    // 这样未保存的字段修改也能被 Ctrl+Z 撤销。
    const bool changed = !now.empty() && now != m_Session.Baseline();
    if (changed && !m_EditSnapshotPushed)
    {
        if (m_Kind == Kind::Input && m_PadMgr)
        {
            const InputMapper before = m_EditStateValid ? m_BeforePad : m_CommittedPad;
            auto after = std::make_shared<InputMapper>();
            auto apply = [this](const InputMapper& m) {
                m_PadMgr->Mapper() = m;
                m_CommittedPad = m;
                };
            m_Session.PushCommand(std::make_unique<LambdaCommand>(
                [this, apply, before, after]() {
                    *after = m_PadMgr->Mapper();
                    apply(before);
                },
                [apply, after]() { apply(*after); }));
            m_CommittedPad = m_PadMgr->Mapper();
        }
        else if (m_Kind == Kind::Stream && m_StreamMgr)
        {
            const std::vector<LiveStream> before = m_EditStateValid ? m_BeforeStreams : m_CommittedStreams;
            auto after = std::make_shared<std::vector<LiveStream>>();
            auto apply = [this](const std::vector<LiveStream>& v) {
                m_StreamMgr->LoadItems(v);
                m_CommittedStreams = v;
                };
            m_Session.PushCommand(std::make_unique<LambdaCommand>(
                [this, apply, before, after]() {
                    *after = m_StreamMgr->GetAllItems();
                    apply(before);
                },
                [apply, after]() { apply(*after); }));
            m_CommittedStreams = m_StreamMgr->GetAllItems();
        }
        m_EditSnapshotPushed = true;
        m_EditStateValid = false;
    }
    const bool becameDirty = !now.empty() && m_Session.Edited(now);
        if (becameDirty && !m_AutoSaveScheduled)
        {
            m_AutoSaveScheduled = true;
            filepanel::ScheduleAutoSaveFor(this, [this]() {
                m_AutoSaveScheduled = false;
                return Save();
            });
        }
        else if (m_AutoSaveScheduled && !m_Session.Dirty() && !m_Session.Saving())
        {
            // 改回原值：取消还没到期的自动保存
            filepanel::CancelAutoSaveFor(this);
            m_AutoSaveScheduled = false;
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
            {
                m_EditSnapshotPushed = false;
                m_EditStateValid = false;
                if (m_PadMgr) m_CommittedPad = m_PadMgr->Mapper();
                if (m_StreamMgr) m_CommittedStreams = m_StreamMgr->GetAllItems();
            }
        }
    }
    // 点 X 关窗时补一次保存，避免关掉就丢改动（与 .logic 面板一致）
    if (!m_Open && m_Session.Dirty())
        Save();
    // 外部修改检测（别的程序改了它）
    if (m_Session.ExternalChanged())
    {
        if (!m_Session.Dirty())
        {
            if (Load())
            {
                m_Session.ExternalLoaded(SerializeCurrent());
                m_Status.Set(TR("File changed on disk, reloaded"));
            }
        }
        else
            m_Status.Set(TR("File changed on disk (your edits kept)"), true);
    }
    m_Status.Draw();
    ImGui::End();
}
static std::string ReadTextFile(const std::string& path)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in.is_open())
        return std::string();
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
bool AssetEditorPanel::ApplySnapshot(const std::string& snapshot)
{
    const std::string tmpPath = m_Path + ".undo.tmp";
    if (!atomicfile::WriteText(fs::u8path(tmpPath), snapshot))
        return false;
    // 用临时文件让现有 Load 解析快照，再恢复到真实路径；真实文件由 SaveService 异步写。
    const std::string realPath = m_Path;
    m_Path = tmpPath;
    const bool ok = Load();
    m_Path = realPath;
    std::error_code ec;
    fs::remove(fs::u8path(tmpPath), ec);
    return ok;
}
void AssetEditorPanel::Undo()
{
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(ReadTextFile(m_Path), snap, command))
        return;
    if (command)
    {
        m_EditStateValid = false;
        m_EditSnapshotPushed = false;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "撤销 -> {}", fs::u8path(m_Path).filename().string());
        return;
    }
    if (ApplySnapshot(snap))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "撤销 -> {}", fs::u8path(m_Path).filename().string());
    }
}
void AssetEditorPanel::Redo()
{
    std::string snap;
    bool command = false;
    if (!m_Session.Redo(ReadTextFile(m_Path), snap, command))
        return;
    if (command)
    {
        m_EditStateValid = false;
        m_EditSnapshotPushed = false;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "重做 -> {}", fs::u8path(m_Path).filename().string());
        return;
    }
    if (ApplySnapshot(snap))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "重做 -> {}", fs::u8path(m_Path).filename().string());
    }
}

