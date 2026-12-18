#pragma once
// ==========================================================================
// Input.h — 手柄映射与其管理器
// ==========================================================================
#include <cstring>
#include "..\core\Core.h"

enum class InputType { Xbox, Keyboard, Custom };
struct InputKey
{
    int id = 0;
    std::string name;
    bool is_analog = false;
};
struct KeyMapping
{
    int key_id = 0;
    std::string key_name;
    std::string gamepad_key;
    ImVec2 key_pos;
    bool is_bound = false;
    bool is_analog = false;
};
struct KeyInfo
{
    ImVec2 pos;
    ImVec2 textPos;
    float radius;
    std::string name;
    std::string label;
    int glfw_id;
    bool is_axis;
    bool axis_positive = true;
};
class InputMapper
{
public:
    int id = 0;
    bool isSelected = false;
    char name[64] = "Default";
    InputType gamepad_type = InputType::Xbox;
    // 这份 .input 的设备命名空间（= 文件里的 name:）；字段在 InputRuntime 里是 "设备.字段"
    std::string deviceName;
    // 原样保留的两项，避免编辑器保存时丢信息
std::string deviceRaw = "xbox";   // .input 的 device:
    std::string inputType = "xbox";   // .input 的 type:（xbox / keyboard / custom）
    std::string baseType = "xbox";    // custom 的模板（xbox / keyboard）
    std::string sourceKind = "xinput";  // source: {kind, index}
    int         sourceIndex = 0;
    std::vector<KeyMapping> mappings;
    InputMapper();
    ~InputMapper();
    // 显式拷贝/移动：mutex 不可拷贝/移动，需手动实现
    InputMapper(const InputMapper& other);
    InputMapper& operator=(const InputMapper& other);
    InputMapper(InputMapper&& other);
    InputMapper& operator=(InputMapper&& other);
    // 外部数据源写入实时值（例如 .logic 编辑器里的 shim mapper 由 App 用真实手柄回填）
    void  SetRawKeyValue(const std::string& keyName, float value);
    // 由 InputRuntime 每帧喂入字段值（同时写字段名与面板键名）
    void  ApplyFields(const std::map<std::string, float>& fields);
    // 每帧调用：处理"已选中某个键，等待用户按手柄完成绑定"（BindKey 是私有实现）
    void  TickBinding();
    float GetRawKeyValue(const std::string& keyName) const;
    float CalcActivation(const KeyInfo&, float) const;
    int AddKey(const std::string&, bool);
    void RemoveKey(int);
    void RenameKey(int, const std::string&);
    void UnbindKey(const std::string&);
    void UpdateNextKeyID();
    int GetSelectedIndex() const { return 0; }
    void SetSelectedIndex(int) {}
    // ---- accessors (used by InputEditor) ----
    // 键盘模板的物理键（Key_A … Key_F12），custom+keyboard 也用它
    void RebuildKeyboardKeys();
    const std::vector<KeyInfo>& GetKeyboardPhysicalKeys() const { return m_KeyboardKeys; }
    const std::vector<KeyInfo>& GetActivePhysicalKeys() const;   // 当前模板的物理键
    const std::map<std::string, std::vector<std::string>>& GetKeyBoundActions() const { return m_KeyBoundActions; }
    const std::string& GetSelectedKey() const { return m_SelectedKey; }
    void SetSelectedKey(const std::string& k) { m_SelectedKey = k; }
    bool IsRenaming(int keyId) const { return m_Renaming && m_RenamingKeyId == keyId; }
    char* GetRenameBuffer() { return m_RenameBuffer; }
    void BeginRename(int id, const std::string& name) { m_Renaming = true; m_RenamingKeyId = id; strncpy_s(m_RenameBuffer, name.c_str(), sizeof(m_RenameBuffer) - 1); }
    void EndRename(bool confirmed) { if (confirmed && m_RenameBuffer[0]) { RenameKey(m_RenamingKeyId, m_RenameBuffer); } m_Renaming = false; }
    void SetPendingDeleteKeyId(int id) { m_PendingDeleteKeyId = id; }
    void ProcessPendingDeletes();
    void RefreshBoundKeys();
private:
    void BindKey();
    std::map<std::string, std::vector<std::string>> m_KeyBoundActions;
    std::string m_SelectedKey;
    int m_NextKeyID = 1;
    static constexpr float k_BindThreshold = 0.5f;
    std::vector<KeyInfo> m_KeyboardKeys;
    bool m_Renaming = false;
    int m_RenamingKeyId = 0;
    char m_RenameBuffer[128] = {};
    int m_PendingDeleteKeyId = 0;
    std::vector<KeyInfo> m_Keys;
    std::map<std::string, float> m_RawKeyValues;
    mutable std::mutex m_RawKeyValuesMutex;
};
// ==========================================================================
// InputManager
// ==========================================================================
#include "..\core\Core.h"
// 一个 .input 文件 = 一份布局。类只负责"持有 + 绘制"，不再有列表/选中概念。
class InputEditor
{
public:
    InputEditor();
    void Load(InputMapper m) { m_Mapper = std::move(m); }
    InputMapper& Mapper() { return m_Mapper; }
    const InputMapper& Mapper() const { return m_Mapper; }
    void DrawContent();
    // ---- 画布绘制 ----
    void DrawInputMapper(InputMapper& mapper);
    void DrawXboxCanvas(InputMapper& mapper);
    void DrawKeyboardCanvas(InputMapper& mapper);
    void DrawKeyGrid(InputMapper& mapper, bool analog, float height);
    void ResetToDefault();
private:
    InputMapper m_Mapper;
};
