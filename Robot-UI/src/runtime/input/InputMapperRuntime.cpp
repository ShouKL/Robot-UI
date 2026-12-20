// ============================================================================
// File   : Robot-UI/src/runtime/input/InputMapperRuntime.cpp
// Module : Runtime / Input
// Brief  : 实现 InputMapper 的按键映射管理、动态阈值绑定与原始键值读写
// Details:
//   - 实现 AddKey、RemoveKey、RenameKey 与 ProcessPendingDeletes，管理键映射及 ID
//   - 实现 BindKey、UnbindKey 与 CalcActivation，依据 k_BindThreshold 绑定动作
//   - 实现 RebuildKeyboardKeys、GetActivePhysicalKeys 及加锁的 ApplyFields 与键值读写
// ============================================================================
#include "model/InputModel.h"

#include <GLFW/glfw3.h>
#include "Walnut/Image.h"
#include "model/ProjectModel.h"
#include "platform/RecentFileService.h"
#include "runtime/input/InputRuntime.h"

#include <cstring>
#include <windows.h>
#include <XInput.h>
#include <mutex>

// ----------------------------------------------------------------------------
// 逻辑按键增删与标识管理
// ----------------------------------------------------------------------------
// 创建并追加逻辑按键映射项，自动推进 m_NextKeyID 避免主键冲突
int InputMapper::AddKey(const std::string& keyName, bool isAnalog)
{
    // 遍历现有映射确保新分配的 key_id 严格大于已有最大标识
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
// 按 keyId 从 mappings 中移除匹配的逻辑按键映射项
void InputMapper::RemoveKey(int keyId)
{
    mappings.erase(
        std::remove_if(mappings.begin(), mappings.end(),
            [keyId](const KeyMapping& m) { return m.key_id == keyId; }),
        mappings.end());
}
// 查找指定 keyId 的映射项并将其逻辑名称更新为 newName
void InputMapper::RenameKey(int keyId, const std::string& newName)
{
    for (auto& m : mappings)
    {
        if (m.key_id == keyId) { m.key_name = newName; break; }
    }
}
// 扫描当前映射列表重新计算 m_NextKeyID 为最大 key_id 加一
void InputMapper::UpdateNextKeyID()
{
    int maxId = 0;
    for (const auto& mp : mappings)
        if (mp.key_id > maxId) maxId = mp.key_id;
    m_NextKeyID = maxId + 1;
}
void InputMapper::TickBinding() { BindKey(); }

// ----------------------------------------------------------------------------
// 物理输入绑定与解绑
// ----------------------------------------------------------------------------
// 轮询活跃物理键位并将首个达到触发阈值的同类型输入绑定到选中项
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
            // 强制逻辑按键类型（数字或模拟）与物理输入是否为轴严格一致
            if (mapping.is_analog != key.is_axis)
                continue;
            float rawVal;
            float val;
            {
                // 加锁读取实时原始键位值，避免与输入采集线程写入发生数据竞争
                std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
                rawVal = m_RawKeyValues[key.name];
            }
            val = CalcActivation(key, rawVal);
            if (val < k_BindThreshold)
                continue;
            auto& boundList = m_KeyBoundActions[key.name];
            // 单个物理控件最多允许绑定两个逻辑动作，达到上限后跳过绑定
            if (boundList.size() >= 2)
                break;
            // 写入新绑定前先清除旧映射与反向索引表，并退出本轮绑定状态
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
// 解除指定逻辑按键的物理绑定并同步清理 m_KeyBoundActions 索引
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
// 根据当前 mappings 全量重建物理键名到逻辑动作列表的反向映射表
void InputMapper::RefreshBoundKeys()
{
    m_KeyBoundActions.clear();
    for (auto& m : mappings)
    {
        if (m.is_bound && !m.gamepad_key.empty())
            m_KeyBoundActions[m.gamepad_key].push_back(m.key_name);
    }
}

// ----------------------------------------------------------------------------
// 运行时求值与延迟删除
// ----------------------------------------------------------------------------
// 计算物理输入的归一化激活强度，用于判定是否触发按键绑定
float InputMapper::CalcActivation(const KeyInfo& key, float rawVal) const
{
    if (!key.is_axis)
        return rawVal;
    // 扳机轴仅取正向行程并钳位至 0 到 1，摇杆轴取绝对值以支持双向触发
    if (key.glfw_id == GLFW_GAMEPAD_AXIS_LEFT_TRIGGER ||
        key.glfw_id == GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER)
        return rawVal < 0.0f ? 0.0f : (rawVal > 1.0f ? 1.0f : rawVal);
    return std::abs(rawVal);
}
// 批量将字段求值结果写入原始键值缓存供运行时状态查询
void InputMapper::ApplyFields(const std::map<std::string, float>& fields)
{
    for (const auto& kv : fields)
        SetRawKeyValue(kv.first, kv.second);
}
// 执行延迟删除标记 m_PendingDeleteKeyId 对应的按键移除操作
void InputMapper::ProcessPendingDeletes()
{
    // 延迟到安全时机删除按键项，避免 UI 迭代期间修改容器导致失效
    if (m_PendingDeleteKeyId != 0)
    {
        RemoveKey(m_PendingDeleteKeyId);
        m_PendingDeleteKeyId = 0;
    }
}

// ----------------------------------------------------------------------------
// 物理键位表与原始值读写
// ----------------------------------------------------------------------------
// 首次调用时惰性构建标准键盘物理键位列表及 8 列网格预览布局坐标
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
        // 跳过固定前缀 Key_（4 字节）截取短标签用于界面节点文本显示
        k.label = d.name + 4;
        k.glfw_id = d.code;
        k.is_axis = false;
        k.pos = ImVec2(40.0f + (col % 8) * 52.0f, y + (col / 8) * 34.0f);
        k.textPos = ImVec2(k.pos.x + 6.0f, k.pos.y - 18.0f);
        k.radius = 8.0f;
        m_KeyboardKeys.push_back(k);
        ++col;
    }
}
// 根据当前输入模式与自定义模板类型返回对应的活跃物理控件列表
const std::vector<KeyInfo>& InputMapper::GetActivePhysicalKeys() const
{
        if (gamepad_type == InputType::Custom)
        {
            // 自定义非键盘模板惰性缓存标准 Xbox 控件集合，复用静态容器避免重复构建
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
// 线程安全读取指定键位的最新原始输入值，缺省返回 0
float InputMapper::GetRawKeyValue(const std::string& keyName) const
{
    std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
    // 优先查找带 deviceName 前缀的设备限定键名，未命中时回退到裸键名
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
// 线程安全更新 m_RawKeyValues 中指定键名的最新原始输入值
void InputMapper::SetRawKeyValue(const std::string& keyName, float value)
{
    std::lock_guard<std::mutex> lock(m_RawKeyValuesMutex);
    m_RawKeyValues[keyName] = value;
}
