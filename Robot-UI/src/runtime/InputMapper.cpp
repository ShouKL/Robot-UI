// ==========================================================================
// InputMapper.cpp — 手柄映射引擎（XInput / GLFW / 按键绑定）
// --------------------------------------------------------------------------
// 从 model/Input.cpp 迁出：InputMapper 的绑定、激活计算、物理键读取。
// 数据与序列化留在 model/Input；绘制在 ui/panel/InputPanel。
// ==========================================================================
#include "..\model\Input.h"

#include <GLFW/glfw3.h>
#include "Walnut/Image.h"
#include "..\model\Project.h"
#include "..\io\FileManager.h"
#include "InputRuntime.h"

#include <cstring>
#include <windows.h>
#include <XInput.h>
#include <mutex>

int InputMapper::AddKey(const std::string& keyName, bool isAnalog)
{
    // 保证 id 唯一（历史上出现过重复 id → 改名串行）
    for (const auto& mp : mappings)
        if (mp.key_id >= m_NextKeyID)
            m_NextKeyID = mp.key_id + 1;
    KeyMapping km;
    km.key_id = m_NextKeyID++;
    km.key_name = keyName;
    km.is_bound = false;
    km.is_analog = isAnalog;
    mappings.push_back(km);
    return km.key_id;
}
void InputMapper::RemoveKey(int keyId)
{
    mappings.erase(
        std::remove_if(mappings.begin(), mappings.end(),
            [keyId](const KeyMapping& m) { return m.key_id == keyId; }),
        mappings.end());
}
void InputMapper::RenameKey(int keyId, const std::string& newName)
{
    for (auto& m : mappings)
    {
        if (m.key_id == keyId) { m.key_name = newName; break; }
    }
}
void InputMapper::UpdateNextKeyID()
{
    int maxId = 0;
    for (const auto& mp : mappings)
        if (mp.key_id > maxId) maxId = mp.key_id;
    m_NextKeyID = maxId + 1;
}
void InputMapper::TickBinding() { BindKey(); }
void InputMapper::BindKey()
{
    if (m_SelectedKey.empty())
        return;
    const auto& activeKeys = GetActivePhysicalKeys();
    for (auto& mapping : mappings)
    {
        if (mapping.key_name != m_SelectedKey)
            continue;
        for (const auto& key : activeKeys)
        {
            if (mapping.is_analog != key.is_axis)
                continue;
            float rawVal;
            float val;
            {
                std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
                rawVal = m_RawKeyValues[key.name];
            }
            val = CalcActivation(key, rawVal);
            if (val < k_BindThreshold)
                continue;
            auto& boundList = m_KeyBoundActions[key.name];
            if (boundList.size() >= 2)
                break;
            UnbindKey(m_SelectedKey);
            mapping.is_bound = true;
            mapping.gamepad_key = key.name;
            mapping.key_pos = key.pos;
            boundList.push_back(m_SelectedKey);
            WL_INFO_TAG("GAMEPAD", "Key bound: {} -> {}", m_SelectedKey, key.name);
            m_SelectedKey.clear();
            break;
        }
        if (m_SelectedKey.empty())
            break;
    }
    RefreshBoundKeys();
}
void InputMapper::UnbindKey(const std::string& keyName)
{
    for (auto& mapping : mappings)
    {
        if (mapping.key_name == keyName && mapping.is_bound)
        {
            if (!mapping.gamepad_key.empty())
            {
                auto& bl = m_KeyBoundActions[mapping.gamepad_key];
                auto it = std::find(bl.begin(), bl.end(), keyName);
                if (it != bl.end())
                    bl.erase(it);
            }
            mapping.is_bound = false;
            mapping.gamepad_key.clear();
            mapping.key_pos = ImVec2();
            break;
        }
    }
}
void InputMapper::RefreshBoundKeys()
{
    m_KeyBoundActions.clear();
    for (auto& m : mappings)
    {
        if (m.is_bound && !m.gamepad_key.empty())
            m_KeyBoundActions[m.gamepad_key].push_back(m.key_name);
    }
}
float InputMapper::CalcActivation(const KeyInfo& key, float rawVal) const
{
    if (!key.is_axis)
        return rawVal;
    if (key.glfw_id == GLFW_GAMEPAD_AXIS_LEFT_TRIGGER ||
        key.glfw_id == GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER)
        return rawVal < 0.0f ? 0.0f : (rawVal > 1.0f ? 1.0f : rawVal);   // 扳机字段已是 0..1
    return std::abs(rawVal);
}
void InputMapper::ApplyFields(const std::map<std::string, float>& fields)
{
    // 键名已统一为字段名（A / LSX / LT …）：直接写入，不再需要任何映射表或换算。
    // 统一走 SetRawKeyValue（唯一的写入口，便于以后加变更通知）
    for (const auto& kv : fields)
        SetRawKeyValue(kv.first, kv.second);
}
void InputMapper::ProcessPendingDeletes()
{
    if (m_PendingDeleteKeyId != 0)
    {
        RemoveKey(m_PendingDeleteKeyId);
        m_PendingDeleteKeyId = 0;
    }
}
void InputMapper::RebuildKeyboardKeys()
{
    if (!m_KeyboardKeys.empty())
        return;
    struct Def { const char* name; int code; };
    static const Def kDefs[] = {
        {"Key_A",GLFW_KEY_A},{"Key_B",GLFW_KEY_B},{"Key_C",GLFW_KEY_C},{"Key_D",GLFW_KEY_D},
        {"Key_E",GLFW_KEY_E},{"Key_F",GLFW_KEY_F},{"Key_G",GLFW_KEY_G},{"Key_H",GLFW_KEY_H},
        {"Key_I",GLFW_KEY_I},{"Key_J",GLFW_KEY_J},{"Key_K",GLFW_KEY_K},{"Key_L",GLFW_KEY_L},
        {"Key_M",GLFW_KEY_M},{"Key_N",GLFW_KEY_N},{"Key_O",GLFW_KEY_O},{"Key_P",GLFW_KEY_P},
        {"Key_Q",GLFW_KEY_Q},{"Key_R",GLFW_KEY_R},{"Key_S",GLFW_KEY_S},{"Key_T",GLFW_KEY_T},
        {"Key_U",GLFW_KEY_U},{"Key_V",GLFW_KEY_V},{"Key_W",GLFW_KEY_W},{"Key_X",GLFW_KEY_X},
        {"Key_Y",GLFW_KEY_Y},{"Key_Z",GLFW_KEY_Z},
        {"Key_0",GLFW_KEY_0},{"Key_1",GLFW_KEY_1},{"Key_2",GLFW_KEY_2},{"Key_3",GLFW_KEY_3},
        {"Key_4",GLFW_KEY_4},{"Key_5",GLFW_KEY_5},{"Key_6",GLFW_KEY_6},{"Key_7",GLFW_KEY_7},
        {"Key_8",GLFW_KEY_8},{"Key_9",GLFW_KEY_9},
        {"Key_Space",GLFW_KEY_SPACE},{"Key_Enter",GLFW_KEY_ENTER},{"Key_Tab",GLFW_KEY_TAB},
        {"Key_Escape",GLFW_KEY_ESCAPE},{"Key_Shift",GLFW_KEY_LEFT_SHIFT},
        {"Key_Ctrl",GLFW_KEY_LEFT_CONTROL},{"Key_Alt",GLFW_KEY_LEFT_ALT},
        {"Key_Up",GLFW_KEY_UP},{"Key_Down",GLFW_KEY_DOWN},
        {"Key_Left",GLFW_KEY_LEFT},{"Key_Right",GLFW_KEY_RIGHT},
        {"Key_F1",GLFW_KEY_F1},{"Key_F2",GLFW_KEY_F2},{"Key_F3",GLFW_KEY_F3},{"Key_F4",GLFW_KEY_F4},
        {"Key_F5",GLFW_KEY_F5},{"Key_F6",GLFW_KEY_F6},{"Key_F7",GLFW_KEY_F7},{"Key_F8",GLFW_KEY_F8},
        {"Key_F9",GLFW_KEY_F9},{"Key_F10",GLFW_KEY_F10},{"Key_F11",GLFW_KEY_F11},{"Key_F12",GLFW_KEY_F12},
    };
    float y = 20.0f;
    int col = 0;
    for (const auto& d : kDefs)
    {
        KeyInfo k;
        k.name = d.name;
        k.label = d.name + 4;                 // 去掉 "Key_" 前缀
        k.glfw_id = d.code;
        k.is_axis = false;
        k.pos = ImVec2(40.0f + (col % 8) * 52.0f, y + (col / 8) * 34.0f);
        k.textPos = ImVec2(k.pos.x + 6.0f, k.pos.y - 18.0f);
        k.radius = 8.0f;
        m_KeyboardKeys.push_back(k);
        ++col;
    }
}
const std::vector<KeyInfo>& InputMapper::GetActivePhysicalKeys() const
{
        if (gamepad_type == InputType::Custom)
        {
            static std::vector<KeyInfo> s_xbox;
            if (s_xbox.empty())
            {
                auto add = [](const char* n, bool axis) {
                    KeyInfo k; k.name = n; k.label = n; k.glfw_id = 0; k.is_axis = axis; k.radius = 10.0f;
                    s_xbox.push_back(k);
                };
                for (const char* n : { "A","B","X","Y","LB","RB","LS","RS","VIEW","MENU","UP","DOWN","LEFT","RIGHT" }) add(n, false);
                for (const char* n : { "LT","RT","LSX","LSY","RSX","RSY" }) add(n, true);
            }
            return (baseType == "keyboard") ? m_KeyboardKeys : s_xbox;
        }
    return m_Keys;
}
float InputMapper::GetRawKeyValue(const std::string& keyName) const
{
    std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
    // 多输入之后字段名带设备前缀（"XBOX.A"）：先按前缀查，查不到再退回裸名
    if (!deviceName.empty())
    {
        auto it = m_RawKeyValues.find(deviceName + "." + keyName);
        if (it != m_RawKeyValues.end())
            return it->second;
    }
    auto it = m_RawKeyValues.find(keyName);
    if (it != m_RawKeyValues.end())
        return it->second;
    return 0.0f;
}
void InputMapper::SetRawKeyValue(const std::string& keyName, float value)
{
    std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
    m_RawKeyValues[keyName] = value;
}
