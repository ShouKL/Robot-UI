// ============================================================================
// File   : Robot-UI/src/ui/editors/AssetEditor.cpp
// Module : UI / Editors
// Brief  : 实现输入映射与视频流资产文件的 YAML 读写、编辑器绘制及撤销重做
// Details:
//   - LoadInputFile 与 InputToText 负责 .input/手柄配置的 YAML 反序列化与序列化
//   - AssetEditorPanel::Draw 管理可视化编辑区、剪贴板复制粘贴及右侧 DrawYamlPane 预览
//   - 结合 m_Session 与 filepanel 自动保存调度，实现基于快照与命令的 Undo/Redo
// ============================================================================
#include "ui/editors/AssetEditor.h"
#include "platform/FileService.h"
#include "platform/AtomicFile.h"
#include "core/ClipboardService.h"
#include "document/Command.h"
#include "document/EditorRegistry.h"
#include "model/InputModel.h"
#include "ui/common/YamlPreviewView.h"
#include "ui/common/Style.h"
#include "model/StreamModel.h"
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

// ----------------------------------------------------------------------------
// 内部工具与输入映射序列化
// ----------------------------------------------------------------------------
namespace
{
    // 将字符串安全格式化写入定长字符缓冲区并自动截断
    void SetName(char* dst, size_t size, const std::string& src)
    {
        std::snprintf(dst, size, "%s", src.c_str());
    }
}
// 从 YAML 文件加载手柄或键盘输入配置并构建 InputMapper 映射表
bool LoadInputFile(const std::string& path, InputMapper& out)
{
    try
    {
        const YAML::Node root = YAML::Load(FileService::ReadTextOrThrow(path));
        // 兼容旧版 gamepad 根节点与无外层包裹的扁平配置格式
        const YAML::Node gp = root["input"] ? root["input"] : (root["gamepad"] ? root["gamepad"] : root);
        out = InputMapper{};
        out.id = 1;
        out.isSelected = true;
        SetName(out.name, sizeof(out.name),
            gp["name"] ? gp["name"].as<std::string>() : FileService::PathToUtf8(fs::u8path(path).stem()));
        const std::string dev = gp["device"] ? gp["device"].as<std::string>() : std::string("xbox");
        out.gamepad_type = (dev == "custom") ? InputType::Custom : InputType::Xbox;
        out.deviceRaw = dev;
        out.inputType = gp["type"] ? gp["type"].as<std::string>()
            : (dev == "custom" ? "custom" : "xbox");
        out.baseType = gp["base"] ? gp["base"].as<std::string>() : "xbox";
        if (out.inputType == "keyboard")
            out.gamepad_type = InputType::Keyboard;
        else if (out.inputType == "custom")
            out.gamepad_type = InputType::Custom;
        else
            out.gamepad_type = InputType::Xbox;
        out.deviceName = gp["name"] ? gp["name"].as<std::string>() : FileService::PathToUtf8(fs::u8path(path).stem());
        if (const YAML::Node srcN = gp["source"]; srcN && srcN.IsMap())
        {
            if (srcN["kind"])  out.sourceKind = srcN["kind"].as<std::string>();
            if (srcN["index"]) out.sourceIndex = srcN["index"].as<int>();
        }
        // 非键盘设备回退为 xinput 源，键盘模式强制固定为 keyboard 源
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

                    KeyMapping m;
                    m.key_id = keyId++;
                    m.key_name = key;
                    // 仅 Custom 模式读取 physical 绑定字段，其余模式默认按键名自绑定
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
// 将 InputMapper 配置序列化为规范格式的 YAML 文本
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
    // 仅在数据源偏离默认值或为键盘模式时输出 source 节点以保持精简
    if (m.sourceKind != "auto" || m.sourceIndex != 0 || m.gamepad_type == InputType::Keyboard)
    {
        out << YAML::Key << "source" << YAML::Value << YAML::BeginMap;
        out << YAML::Key << "kind" << YAML::Value << m.sourceKind;
        out << YAML::Key << "index" << YAML::Value << m.sourceIndex;
        out << YAML::EndMap;
    }
    for (const char* kind : { "axes", "buttons" })
    {
        const bool analog = (std::string(kind) == "axes");
        out << YAML::Key << kind << YAML::Value << YAML::BeginSeq;
        for (const auto& mp : m.mappings)
        {
            if (mp.is_analog != analog)
                continue;
            // 使用行内流式映射写出按键条目，仅在自定义或重映射时附带 physical
            out << YAML::Flow << YAML::BeginMap;
            out << YAML::Key << "key" << YAML::Value << mp.key_name;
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

// ----------------------------------------------------------------------------
// 面板生命周期与文档打开
// ----------------------------------------------------------------------------
AssetEditorPanel::AssetEditorPanel()
{
    m_StreamMgr = std::make_unique<LiveStreamManager>();
}
// 销毁实例前注销文件面板监听与自动保存任务，再释放管理器资源
AssetEditorPanel::~AssetEditorPanel()
{
    // 必须在销毁成员管理器前清理回调登记，防止悬空指针触发异步保存
    filepanel::Forget(this);
    filepanel::CancelAutoSaveFor(this);
    m_StreamMgr.reset();
    m_PadMgr.reset();
}
// 打开输入映射文件并初始化会话、YAML 预览开关及停靠请求
void AssetEditorPanel::OpenInput(const std::string& path)
{
    m_Kind = Kind::Input;
    m_Path = path;
    m_Session.Open(path);
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_Window.RequestDock();
    if (!m_PadMgr)
        m_PadMgr = std::make_unique<InputEditor>();
    if (Load())
        m_Open = true;
}
// 打开图传配置文件并加载流列表，加载成功后显示编辑面板
void AssetEditorPanel::OpenStream(const std::string& path)
{
    m_Kind = Kind::Stream;
    m_Path = path;
    m_Session.Open(path);
    m_ShowYaml = (std::getenv("ROBOTUI_YAML_PANE") != nullptr);
    m_Window.RequestDock();
    if (Load())
        m_Open = true;
}
// 响应流文件外部重命名，同步更新路径、选中设备名称及会话目标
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

// ----------------------------------------------------------------------------
// 序列化、加载与持久化保存
// ----------------------------------------------------------------------------
// 根据当前资产类型将内存中的编辑状态序列化为 YAML 文本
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
// 从磁盘加载当前资产并刷新撤销基线、提交快照与自动保存状态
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
        m_PadMgr->Mapper().UpdateNextKeyID();
        filepanel::CancelAutoSaveFor(this);
        m_AutoSaveScheduled = false;
        // 加载手柄配置后需重建物理键绑定索引并刷新自增键 ID
        if (auto* m = &m_PadMgr->Mapper())
        {
            m->RefreshBoundKeys();
            WL_INFO_TAG("ASSET", "绑定表重建：{} 个物理键有绑定（mappings {} 条）",
                (int)m->GetKeyBoundActions().size(), (int)m->mappings.size());
        }
        WL_INFO_TAG("ASSET", "手柄编辑器 '{}': {} 个 key",
            FileService::PathToUtf8(fs::u8path(m_Path).filename()), (int)mapper.mappings.size());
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
            FileService::PathToUtf8(fs::u8path(m_Path).filename()), s.GetUrl());
        WL_INFO_TAG("ASSET", "生成的管线: {}", s.BuildPipelineString());
    }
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
// 弹出另存为对话框并切换会话目标路径后立即执行保存
void AssetEditorPanel::SaveAs()
{
    const std::string picked = filepanel::PickSavePath("Input (*.input)|*.input|Stream (*.stream)|*.stream||", "gamepad");
    if (picked.empty())
        return;
    m_Path = picked;
    m_Session.Open(picked);
    if (Save())
        m_Status.Set(TR("Saved as ") + FileService::PathToUtf8(fs::u8path(picked).filename()));
    else
        m_Status.Set(TR("Save As failed"), true);
}

bool AssetEditorPanel::SaveNow()
{
    return Save();
}
// 序列化当前资产并向文档会话提交带末尾换行的异步保存请求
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
    WL_TRACE_TAG("ASSET", "submit '{}'", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
    return true;
}

// ----------------------------------------------------------------------------
// 主界面绘制与编辑交互
// ----------------------------------------------------------------------------
// 渲染资产编辑主窗口，统筹剪贴板、撤销压栈、自动保存与热重载
void AssetEditorPanel::Draw(bool* pOpen)
{
    if (!m_Open)
        return;
    char title[512];
    // 使用 ###assetfile 前缀保持 ImGui 窗口 ID 稳定，脏标记不重置布局
    std::snprintf(title, sizeof(title), "%s%s###assetfile:%s",
        m_Session.Dirty() ? "* " : "", FileService::PathToUtf8(fs::u8path(m_Path).filename()).c_str(), m_Path.c_str());
    if (!filepanel::BeginDocumentWindow(this, title, &m_Open, m_Window, ImVec2(1000, 700)))
    {
        ImGui::End();
        return;
    }
    // 在任意控件激活或鼠标按下首帧捕获编辑前状态，用于生成撤销快照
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
    // 图传模式剪贴板：将选中流配置包装为 stream 节点复制、剪切或去重粘贴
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
                        const std::string nameSeed = FileService::PathToUtf8(fs::u8path(m_Path).stem()) + "_copy";
                        const bool loaded = LoadStreamText(clip, nameSeed, ls);
                        if (loaded)
                        {
                            m_StreamMgr->AddItem();
                            const int idx = m_StreamMgr->GetItemCount() - 1;
                            if (LiveStream* dst = m_StreamMgr->GetDeviceByIndex(idx))
                            {
                                *dst = ls;
                                std::string base = FileService::PathToUtf8(fs::u8path(m_Path).stem()) + "_copy";
                                std::string name = base;
                                int n = 1;
                                bool dup = true;
                                // 粘贴流配置时循环检测重名并追加递增数字后缀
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
    // 输入模式剪贴板：支持单个按键映射的序列化复制、剪切及防重名粘贴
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
            if (!pasted)
                filepanel::SetClipboardResult(false, "Clipboard does not contain a gamepad mapping");
        }
    }
    if (m_ShowYaml)
        filewin::DrawYamlPane(m_Path, std::string());
    {
    const std::string now = SerializeCurrent();
    const bool changed = !now.empty() && now != m_Session.Baseline();
    // 比对序列化基线检测实质改动，以 LambdaCommand 封装状态压入撤销栈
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
    // 文本发生实质变更时调度自动保存，已保存且无待存任务时取消调度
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
            filepanel::CancelAutoSaveFor(this);
            m_AutoSaveScheduled = false;
        }
    }
    {
        bool ok = false;
        std::string err;
        // 轮询异步保存结果，成功后清理状态栏并更新已提交快照基准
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
    // 关闭窗口时若仍存在未保存修改则触发兜底保存
    if (!m_Open && m_Session.Dirty())
        Save();
    // 检测到外部修改时，未脏状态自动重载，已脏状态保留本地编辑并提示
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

// ----------------------------------------------------------------------------
// 快照恢复与撤销重做
// ----------------------------------------------------------------------------
// 按 UTF-8 路径以二进制模式读取文件全文用于撤销快照比对
static std::string ReadTextFile(const std::string& path)
{
    std::ifstream in(fs::u8path(path), std::ios::binary);
    if (!in.is_open())
        return std::string();
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
// 通过原子写入临时文件并复用 Load 流程将文本快照应用到编辑器
bool AssetEditorPanel::ApplySnapshot(const std::string& snapshot)
{
    // 临时切换 m_Path 指向 .undo.tmp 后调用 Load，结束即还原并删临时文件
    const std::string tmpPath = m_Path + ".undo.tmp";
    if (!atomicfile::WriteText(fs::u8path(tmpPath), snapshot))
        return false;
    const std::string realPath = m_Path;
    m_Path = tmpPath;
    const bool ok = Load();
    m_Path = realPath;
    std::error_code ec;
    fs::remove(fs::u8path(tmpPath), ec);
    return ok;
}
// 执行一步撤销操作，支持内存命令或文本快照回退并调度自动保存
void AssetEditorPanel::Undo()
{
    std::string snap;
    bool command = false;
    if (!m_Session.Undo(ReadTextFile(m_Path), snap, command))
        return;
    // 命令型撤销直接回调内存快照，无需写临时文件解析，重置编辑态后调度保存
    if (command)
    {
        m_EditStateValid = false;
        m_EditSnapshotPushed = false;
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "撤销 -> {}", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
        return;
    }
    if (ApplySnapshot(snap))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "撤销 -> {}", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
    }
}
// 执行一步重做操作，按内存命令或文本快照恢复状态并调度自动保存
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
        WL_INFO_TAG("ASSET", "重做 -> {}", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
        return;
    }
    if (ApplySnapshot(snap))
    {
        m_Session.MarkDirty();
        filepanel::ScheduleAutoSaveFor(this, [this]() { return Save(); });
        WL_INFO_TAG("ASSET", "重做 -> {}", FileService::PathToUtf8(fs::u8path(m_Path).filename()));
    }
}
