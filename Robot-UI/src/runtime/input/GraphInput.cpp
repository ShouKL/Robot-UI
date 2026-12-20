// ============================================================================
// File   : Robot-UI/src/runtime/input/GraphInput.cpp
// Module : Runtime / Input
// Brief  : 实现输入字段表查表、死区滤波及 GraphInput 编译与快照求值逻辑
// Details:
//   - 定义映射表 kFieldTable，将轴、扳机、手柄按钮及 Key_* 键名绑定到 FieldSlot
//   - 实现 FindKeyCode 与 FieldFitsTemplate，校验输入字段名与手柄或键盘模板的匹配
//   - Compile 校验并编译输入槽位，Apply 从 PadSnapshot 读值并对摇杆轴应用死区
// ============================================================================
#include "runtime/input/GraphInput.h"
#include "core/Core.h"
#include <windows.h>
#include <XInput.h>
#include <GLFW/glfw3.h>
#include <cmath>

namespace input
{
    namespace
    {
        // ----------------------------------------------------------------------------
        // 字段查找表与死区工具
        // ----------------------------------------------------------------------------
        // 描述标准输入字段名与默认槽位模板的静态表项
        struct FieldDef
        {
            const char* name;
            FieldSlot   slot;
        };

        const FieldDef kFieldTable[] =
        {
            { "LT", { FieldSlot::Kind::Trigger, "LT", 0, 4 } },
            { "RT", { FieldSlot::Kind::Trigger, "RT", 0, 5 } },
            { "LSX", { FieldSlot::Kind::Axis, "LSX", 0, 0 } },
            { "LSY", { FieldSlot::Kind::Axis, "LSY", 0, 1 } },
            { "RSX", { FieldSlot::Kind::Axis, "RSX", 0, 2 } },
            { "RSY", { FieldSlot::Kind::Axis, "RSY", 0, 3 } },
            { "LX", { FieldSlot::Kind::Axis, "LX", 0, 0 } },
            { "LY", { FieldSlot::Kind::Axis, "LY", 0, 1 } },
            { "RX", { FieldSlot::Kind::Axis, "RX", 0, 2 } },
            { "RY", { FieldSlot::Kind::Axis, "RY", 0, 3 } },
            { "A",     { FieldSlot::Kind::Button, "A",     XINPUT_GAMEPAD_A } },
            { "B",     { FieldSlot::Kind::Button, "B",     XINPUT_GAMEPAD_B } },
            { "X",     { FieldSlot::Kind::Button, "X",     XINPUT_GAMEPAD_X } },
            { "Y",     { FieldSlot::Kind::Button, "Y",     XINPUT_GAMEPAD_Y } },
            { "LB",    { FieldSlot::Kind::Button, "LB",    XINPUT_GAMEPAD_LEFT_SHOULDER } },
            { "RB",    { FieldSlot::Kind::Button, "RB",    XINPUT_GAMEPAD_RIGHT_SHOULDER } },
            { "LS",    { FieldSlot::Kind::Button, "LS",    XINPUT_GAMEPAD_LEFT_THUMB } },
            { "RS",    { FieldSlot::Kind::Button, "RS",    XINPUT_GAMEPAD_RIGHT_THUMB } },
            { "VIEW",  { FieldSlot::Kind::Button, "VIEW",  XINPUT_GAMEPAD_BACK } },
            { "MENU",  { FieldSlot::Kind::Button, "MENU",  XINPUT_GAMEPAD_START } },
            { "UP",    { FieldSlot::Kind::Button, "UP",    XINPUT_GAMEPAD_DPAD_UP } },
            { "DOWN",  { FieldSlot::Kind::Button, "DOWN",  XINPUT_GAMEPAD_DPAD_DOWN } },
            { "LEFT",  { FieldSlot::Kind::Button, "LEFT",  XINPUT_GAMEPAD_DPAD_LEFT } },
            { "RIGHT", { FieldSlot::Kind::Button, "RIGHT", XINPUT_GAMEPAD_DPAD_RIGHT } },
            { "Button_A", { FieldSlot::Kind::Button, "Button_A", XINPUT_GAMEPAD_A } },
            { "Button_B", { FieldSlot::Kind::Button, "Button_B", XINPUT_GAMEPAD_B } },
            { "Button_X", { FieldSlot::Kind::Button, "Button_X", XINPUT_GAMEPAD_X } },
            { "Button_Y", { FieldSlot::Kind::Button, "Button_Y", XINPUT_GAMEPAD_Y } },
            { "L_Stick_Click", { FieldSlot::Kind::Button, "L_Stick_Click", XINPUT_GAMEPAD_LEFT_THUMB } },
            { "R_Stick_Click", { FieldSlot::Kind::Button, "R_Stick_Click", XINPUT_GAMEPAD_RIGHT_THUMB } },
            { "Button_View",   { FieldSlot::Kind::Button, "Button_View",   XINPUT_GAMEPAD_BACK } },
            { "Button_Menu",   { FieldSlot::Kind::Button, "Button_Menu",   XINPUT_GAMEPAD_START } },
            { "DPad_Up",    { FieldSlot::Kind::Button, "DPad_Up",    XINPUT_GAMEPAD_DPAD_UP } },
            { "DPad_Down",  { FieldSlot::Kind::Button, "DPad_Down",  XINPUT_GAMEPAD_DPAD_DOWN } },
            { "DPad_Left",  { FieldSlot::Kind::Button, "DPad_Left",  XINPUT_GAMEPAD_DPAD_LEFT } },
            { "DPad_Right", { FieldSlot::Kind::Button, "DPad_Right", XINPUT_GAMEPAD_DPAD_RIGHT } },
            { "L_Stick_X", { FieldSlot::Kind::Axis, "L_Stick_X", 0, 0 } },
            { "L_Stick_Y", { FieldSlot::Kind::Axis, "L_Stick_Y", 0, 1 } },
            { "R_Stick_X", { FieldSlot::Kind::Axis, "R_Stick_X", 0, 2 } },
            { "R_Stick_Y", { FieldSlot::Kind::Axis, "R_Stick_Y", 0, 3 } },
            { "Key_A", { FieldSlot::Kind::Key, "Key_A", 0, 0, GLFW_KEY_A } },
            { "Key_B", { FieldSlot::Kind::Key, "Key_B", 0, 0, GLFW_KEY_B } },
            { "Key_C", { FieldSlot::Kind::Key, "Key_C", 0, 0, GLFW_KEY_C } },
            { "Key_D", { FieldSlot::Kind::Key, "Key_D", 0, 0, GLFW_KEY_D } },
            { "Key_E", { FieldSlot::Kind::Key, "Key_E", 0, 0, GLFW_KEY_E } },
            { "Key_F", { FieldSlot::Kind::Key, "Key_F", 0, 0, GLFW_KEY_F } },
            { "Key_G", { FieldSlot::Kind::Key, "Key_G", 0, 0, GLFW_KEY_G } },
            { "Key_H", { FieldSlot::Kind::Key, "Key_H", 0, 0, GLFW_KEY_H } },
            { "Key_I", { FieldSlot::Kind::Key, "Key_I", 0, 0, GLFW_KEY_I } },
            { "Key_J", { FieldSlot::Kind::Key, "Key_J", 0, 0, GLFW_KEY_J } },
            { "Key_K", { FieldSlot::Kind::Key, "Key_K", 0, 0, GLFW_KEY_K } },
            { "Key_L", { FieldSlot::Kind::Key, "Key_L", 0, 0, GLFW_KEY_L } },
            { "Key_M", { FieldSlot::Kind::Key, "Key_M", 0, 0, GLFW_KEY_M } },
            { "Key_N", { FieldSlot::Kind::Key, "Key_N", 0, 0, GLFW_KEY_N } },
            { "Key_O", { FieldSlot::Kind::Key, "Key_O", 0, 0, GLFW_KEY_O } },
            { "Key_P", { FieldSlot::Kind::Key, "Key_P", 0, 0, GLFW_KEY_P } },
            { "Key_Q", { FieldSlot::Kind::Key, "Key_Q", 0, 0, GLFW_KEY_Q } },
            { "Key_R", { FieldSlot::Kind::Key, "Key_R", 0, 0, GLFW_KEY_R } },
            { "Key_S", { FieldSlot::Kind::Key, "Key_S", 0, 0, GLFW_KEY_S } },
            { "Key_T", { FieldSlot::Kind::Key, "Key_T", 0, 0, GLFW_KEY_T } },
            { "Key_U", { FieldSlot::Kind::Key, "Key_U", 0, 0, GLFW_KEY_U } },
            { "Key_V", { FieldSlot::Kind::Key, "Key_V", 0, 0, GLFW_KEY_V } },
            { "Key_W", { FieldSlot::Kind::Key, "Key_W", 0, 0, GLFW_KEY_W } },
            { "Key_X", { FieldSlot::Kind::Key, "Key_X", 0, 0, GLFW_KEY_X } },
            { "Key_Y", { FieldSlot::Kind::Key, "Key_Y", 0, 0, GLFW_KEY_Y } },
            { "Key_Z", { FieldSlot::Kind::Key, "Key_Z", 0, 0, GLFW_KEY_Z } },
            { "Key_0", { FieldSlot::Kind::Key, "Key_0", 0, 0, GLFW_KEY_0 } },
            { "Key_1", { FieldSlot::Kind::Key, "Key_1", 0, 0, GLFW_KEY_1 } },
            { "Key_2", { FieldSlot::Kind::Key, "Key_2", 0, 0, GLFW_KEY_2 } },
            { "Key_3", { FieldSlot::Kind::Key, "Key_3", 0, 0, GLFW_KEY_3 } },
            { "Key_4", { FieldSlot::Kind::Key, "Key_4", 0, 0, GLFW_KEY_4 } },
            { "Key_5", { FieldSlot::Kind::Key, "Key_5", 0, 0, GLFW_KEY_5 } },
            { "Key_6", { FieldSlot::Kind::Key, "Key_6", 0, 0, GLFW_KEY_6 } },
            { "Key_7", { FieldSlot::Kind::Key, "Key_7", 0, 0, GLFW_KEY_7 } },
            { "Key_8", { FieldSlot::Kind::Key, "Key_8", 0, 0, GLFW_KEY_8 } },
            { "Key_9", { FieldSlot::Kind::Key, "Key_9", 0, 0, GLFW_KEY_9 } },
            { "Key_Space", { FieldSlot::Kind::Key, "Key_Space", 0, 0, GLFW_KEY_SPACE } },
            { "Key_Enter", { FieldSlot::Kind::Key, "Key_Enter", 0, 0, GLFW_KEY_ENTER } },
            { "Key_Tab", { FieldSlot::Kind::Key, "Key_Tab", 0, 0, GLFW_KEY_TAB } },
            { "Key_Escape", { FieldSlot::Kind::Key, "Key_Escape", 0, 0, GLFW_KEY_ESCAPE } },
            { "Key_Shift", { FieldSlot::Kind::Key, "Key_Shift", 0, 0, GLFW_KEY_LEFT_SHIFT } },
            { "Key_Ctrl", { FieldSlot::Kind::Key, "Key_Ctrl", 0, 0, GLFW_KEY_LEFT_CONTROL } },
            { "Key_Alt", { FieldSlot::Kind::Key, "Key_Alt", 0, 0, GLFW_KEY_LEFT_ALT } },
            { "Key_Up", { FieldSlot::Kind::Key, "Key_Up", 0, 0, GLFW_KEY_UP } },
            { "Key_Down", { FieldSlot::Kind::Key, "Key_Down", 0, 0, GLFW_KEY_DOWN } },
            { "Key_Left", { FieldSlot::Kind::Key, "Key_Left", 0, 0, GLFW_KEY_LEFT } },
            { "Key_Right", { FieldSlot::Kind::Key, "Key_Right", 0, 0, GLFW_KEY_RIGHT } },
            { "Key_F1", { FieldSlot::Kind::Key, "Key_F1", 0, 0, GLFW_KEY_F1 } },
            { "Key_F2", { FieldSlot::Kind::Key, "Key_F2", 0, 0, GLFW_KEY_F2 } },
            { "Key_F3", { FieldSlot::Kind::Key, "Key_F3", 0, 0, GLFW_KEY_F3 } },
            { "Key_F4", { FieldSlot::Kind::Key, "Key_F4", 0, 0, GLFW_KEY_F4 } },
            { "Key_F5", { FieldSlot::Kind::Key, "Key_F5", 0, 0, GLFW_KEY_F5 } },
            { "Key_F6", { FieldSlot::Kind::Key, "Key_F6", 0, 0, GLFW_KEY_F6 } },
            { "Key_F7", { FieldSlot::Kind::Key, "Key_F7", 0, 0, GLFW_KEY_F7 } },
            { "Key_F8", { FieldSlot::Kind::Key, "Key_F8", 0, 0, GLFW_KEY_F8 } },
            { "Key_F9", { FieldSlot::Kind::Key, "Key_F9", 0, 0, GLFW_KEY_F9 } },
            { "Key_F10", { FieldSlot::Kind::Key, "Key_F10", 0, 0, GLFW_KEY_F10 } },
            { "Key_F11", { FieldSlot::Kind::Key, "Key_F11", 0, 0, GLFW_KEY_F11 } },
            { "Key_F12", { FieldSlot::Kind::Key, "Key_F12", 0, 0, GLFW_KEY_F12 } },
            { "Key_Grave",        { FieldSlot::Kind::Key, "Key_Grave", 0, 0, GLFW_KEY_GRAVE_ACCENT } },
            { "Key_Minus",        { FieldSlot::Kind::Key, "Key_Minus", 0, 0, GLFW_KEY_MINUS } },
            { "Key_Equal",        { FieldSlot::Kind::Key, "Key_Equal", 0, 0, GLFW_KEY_EQUAL } },
            { "Key_LeftBracket",  { FieldSlot::Kind::Key, "Key_LeftBracket", 0, 0, GLFW_KEY_LEFT_BRACKET } },
            { "Key_RightBracket", { FieldSlot::Kind::Key, "Key_RightBracket", 0, 0, GLFW_KEY_RIGHT_BRACKET } },
            { "Key_Backslash",    { FieldSlot::Kind::Key, "Key_Backslash", 0, 0, GLFW_KEY_BACKSLASH } },
            { "Key_Semicolon",    { FieldSlot::Kind::Key, "Key_Semicolon", 0, 0, GLFW_KEY_SEMICOLON } },
            { "Key_Apostrophe",   { FieldSlot::Kind::Key, "Key_Apostrophe", 0, 0, GLFW_KEY_APOSTROPHE } },
            { "Key_Comma",        { FieldSlot::Kind::Key, "Key_Comma", 0, 0, GLFW_KEY_COMMA } },
            { "Key_Period",       { FieldSlot::Kind::Key, "Key_Period", 0, 0, GLFW_KEY_PERIOD } },
            { "Key_Slash",        { FieldSlot::Kind::Key, "Key_Slash", 0, 0, GLFW_KEY_SLASH } },
            { "Key_Backspace",    { FieldSlot::Kind::Key, "Key_Backspace", 0, 0, GLFW_KEY_BACKSPACE } },
            { "Key_CapsLock",     { FieldSlot::Kind::Key, "Key_CapsLock", 0, 0, GLFW_KEY_CAPS_LOCK } },
            { "Key_Insert",       { FieldSlot::Kind::Key, "Key_Insert", 0, 0, GLFW_KEY_INSERT } },
            { "Key_Delete",       { FieldSlot::Kind::Key, "Key_Delete", 0, 0, GLFW_KEY_DELETE } },
            { "Key_Home",         { FieldSlot::Kind::Key, "Key_Home", 0, 0, GLFW_KEY_HOME } },
            { "Key_End",          { FieldSlot::Kind::Key, "Key_End", 0, 0, GLFW_KEY_END } },
            { "Key_PageUp",       { FieldSlot::Kind::Key, "Key_PageUp", 0, 0, GLFW_KEY_PAGE_UP } },
            { "Key_PageDown",     { FieldSlot::Kind::Key, "Key_PageDown", 0, 0, GLFW_KEY_PAGE_DOWN } },
            { "Key_PrintScreen",  { FieldSlot::Kind::Key, "Key_PrintScreen", 0, 0, GLFW_KEY_PRINT_SCREEN } },
            { "Key_ScrollLock",   { FieldSlot::Kind::Key, "Key_ScrollLock", 0, 0, GLFW_KEY_SCROLL_LOCK } },
            { "Key_Pause",        { FieldSlot::Kind::Key, "Key_Pause", 0, 0, GLFW_KEY_PAUSE } },
            { "Key_Menu",         { FieldSlot::Kind::Key, "Key_Menu", 0, 0, GLFW_KEY_MENU } },
            { "Key_Win",          { FieldSlot::Kind::Key, "Key_Win", 0, 0, GLFW_KEY_LEFT_SUPER } },
            { "Key_NumLock",    { FieldSlot::Kind::Key, "Key_NumLock", 0, 0, GLFW_KEY_NUM_LOCK } },
            { "Key_KP_Divide",  { FieldSlot::Kind::Key, "Key_KP_Divide", 0, 0, GLFW_KEY_KP_DIVIDE } },
            { "Key_KP_Multiply",{ FieldSlot::Kind::Key, "Key_KP_Multiply", 0, 0, GLFW_KEY_KP_MULTIPLY } },
            { "Key_KP_Subtract",{ FieldSlot::Kind::Key, "Key_KP_Subtract", 0, 0, GLFW_KEY_KP_SUBTRACT } },
            { "Key_KP_Add",     { FieldSlot::Kind::Key, "Key_KP_Add", 0, 0, GLFW_KEY_KP_ADD } },
            { "Key_KP_Enter",   { FieldSlot::Kind::Key, "Key_KP_Enter", 0, 0, GLFW_KEY_KP_ENTER } },
            { "Key_KP_Decimal", { FieldSlot::Kind::Key, "Key_KP_Decimal", 0, 0, GLFW_KEY_KP_DECIMAL } },
            { "Key_KP_0",       { FieldSlot::Kind::Key, "Key_KP_0", 0, 0, GLFW_KEY_KP_0 } },
            { "Key_KP_1",       { FieldSlot::Kind::Key, "Key_KP_1", 0, 0, GLFW_KEY_KP_1 } },
            { "Key_KP_2",       { FieldSlot::Kind::Key, "Key_KP_2", 0, 0, GLFW_KEY_KP_2 } },
            { "Key_KP_3",       { FieldSlot::Kind::Key, "Key_KP_3", 0, 0, GLFW_KEY_KP_3 } },
            { "Key_KP_4",       { FieldSlot::Kind::Key, "Key_KP_4", 0, 0, GLFW_KEY_KP_4 } },
            { "Key_KP_5",       { FieldSlot::Kind::Key, "Key_KP_5", 0, 0, GLFW_KEY_KP_5 } },
            { "Key_KP_6",       { FieldSlot::Kind::Key, "Key_KP_6", 0, 0, GLFW_KEY_KP_6 } },
            { "Key_KP_7",       { FieldSlot::Kind::Key, "Key_KP_7", 0, 0, GLFW_KEY_KP_7 } },
            { "Key_KP_8",       { FieldSlot::Kind::Key, "Key_KP_8", 0, 0, GLFW_KEY_KP_8 } },
            { "Key_KP_9",       { FieldSlot::Kind::Key, "Key_KP_9", 0, 0, GLFW_KEY_KP_9 } },
            { "Key_LeftWin",    { FieldSlot::Kind::Key, "Key_LeftWin", 0, 0, GLFW_KEY_LEFT_SUPER } },
            { "Key_LeftShift",  { FieldSlot::Kind::Key, "Key_LeftShift", 0, 0, GLFW_KEY_LEFT_SHIFT } },
            { "Key_RightShift", { FieldSlot::Kind::Key, "Key_RightShift", 0, 0, GLFW_KEY_RIGHT_SHIFT } },
            { "Key_LeftCtrl",   { FieldSlot::Kind::Key, "Key_LeftCtrl", 0, 0, GLFW_KEY_LEFT_CONTROL } },
            { "Key_RightCtrl",  { FieldSlot::Kind::Key, "Key_RightCtrl", 0, 0, GLFW_KEY_RIGHT_CONTROL } },
            { "Key_LeftAlt",    { FieldSlot::Kind::Key, "Key_LeftAlt", 0, 0, GLFW_KEY_LEFT_ALT } },
            { "Key_RightAlt",   { FieldSlot::Kind::Key, "Key_RightAlt", 0, 0, GLFW_KEY_RIGHT_ALT } },
            { "Key_RightWin",   { FieldSlot::Kind::Key, "Key_RightWin", 0, 0, GLFW_KEY_RIGHT_SUPER } },
            { "Key_F13", { FieldSlot::Kind::Key, "Key_F13", 0, 0, GLFW_KEY_F13 } },
            { "Key_F14", { FieldSlot::Kind::Key, "Key_F14", 0, 0, GLFW_KEY_F14 } },
            { "Key_F15", { FieldSlot::Kind::Key, "Key_F15", 0, 0, GLFW_KEY_F15 } },
            { "Key_F16", { FieldSlot::Kind::Key, "Key_F16", 0, 0, GLFW_KEY_F16 } },
            { "Key_F17", { FieldSlot::Kind::Key, "Key_F17", 0, 0, GLFW_KEY_F17 } },
            { "Key_F18", { FieldSlot::Kind::Key, "Key_F18", 0, 0, GLFW_KEY_F18 } },
            { "Key_F19", { FieldSlot::Kind::Key, "Key_F19", 0, 0, GLFW_KEY_F19 } },
            { "Key_F20", { FieldSlot::Kind::Key, "Key_F20", 0, 0, GLFW_KEY_F20 } },
            { "Key_F21", { FieldSlot::Kind::Key, "Key_F21", 0, 0, GLFW_KEY_F21 } },
            { "Key_F22", { FieldSlot::Kind::Key, "Key_F22", 0, 0, GLFW_KEY_F22 } },
            { "Key_F23", { FieldSlot::Kind::Key, "Key_F23", 0, 0, GLFW_KEY_F23 } },
            { "Key_F24", { FieldSlot::Kind::Key, "Key_F24", 0, 0, GLFW_KEY_F24 } },
            { "Key_F25", { FieldSlot::Kind::Key, "Key_F25", 0, 0, GLFW_KEY_F25 } },
            { "Key_KP_Equal",   { FieldSlot::Kind::Key, "Key_KP_Equal", 0, 0, GLFW_KEY_KP_EQUAL } },
            { "Key_World1",     { FieldSlot::Kind::Key, "Key_World1", 0, 0, GLFW_KEY_WORLD_1 } },
            { "Key_World2",     { FieldSlot::Kind::Key, "Key_World2", 0, 0, GLFW_KEY_WORLD_2 } },
        };

        // 在 kFieldTable 中线性匹配并返回对应的字段定义指针
        const FieldDef* FindField(const std::string& name)
        {
            for (const auto& d : kFieldTable)
                if (name == d.name)
                    return &d;
            return nullptr;
        }

        // 对摇杆轴输入施加 kStickDeadzone 死区并线性重映射到区间外
        float ApplyDeadzone(float v)
        {
            const float a = std::fabs(v);
            if (a <= kStickDeadzone)
                return 0.0f;
            // 扣除死区阈值后按剩余行程归一化，避免跨越死区时输出跳变
            const float scaled = (a - kStickDeadzone) / (1.0f - kStickDeadzone);
            return v < 0 ? -scaled : scaled;
        }
    }

    // ----------------------------------------------------------------------------
    // 模板校验与键值查询
    // ----------------------------------------------------------------------------
    // 遍历静态字段表匹配 Key 类型字段并输出对应的 GLFW 键码
    bool FindKeyCode(const std::string& name, int& code)
    {
        for (const auto& d : kFieldTable)
        {
            if (name == d.name && d.slot.kind == FieldSlot::Kind::Key)
            {
                code = d.slot.key;
                return true;
            }
        }
        return false;
    }

    // 校验字段名是否存在且其控件类别与给定输入模板相匹配
    bool FieldFitsTemplate(const std::string& name, const std::string& tmplName)
    {
        const FieldDef* d = FindField(name);
        if (!d)
            return false;
        const bool isKey = (d->slot.kind == FieldSlot::Kind::Key);
        return (tmplName == "keyboard") ? isKey : !isKey;
    }

    // ----------------------------------------------------------------------------
    // GraphInput 编译与求值实现
    // ----------------------------------------------------------------------------
    // 将逻辑轴与按键集合解析为有序槽位列表，收集非法或错配字段错误
    bool GraphInput::Compile(const std::set<std::string>& axes,
        const std::set<std::string>& buttons,
        std::vector<std::string>& errors,
        const std::map<std::string, std::string>& physical,
        const std::string& deviceName,
        const std::string& baseTemplate,
        bool custom)
    {
        m_Slots.clear();
        const bool keyboardTemplate = (baseTemplate == "keyboard");
        // 通过 Key_ 前缀区分键盘键位与手柄控件以校验模板一致性
        auto inTemplate = [&](const std::string& phys) {
            const bool isKey = phys.rfind("Key_", 0) == 0;
            return keyboardTemplate ? isKey : !isKey;
        };
        auto add = [&](const std::string& field, bool analog) {
            std::string phys = field;
            if (custom)
            {
                const auto it = physical.find(field);
                // 自定义设备未绑定物理键时回退为零掩码按钮槽位，保证运行时输出恒为 0
                if (it == physical.end() || it->second.empty())
                {
                    FieldSlot slot;
                    slot.kind = FieldSlot::Kind::Button;
                    slot.mask = 0;
                    slot.field = deviceName.empty() ? field : (deviceName + "." + field);
                    m_Slots.push_back(slot);
                    WL_INFO_TAG("INPUT", "自定义字段 '{}' 未绑定物理键（恒为 0）", field);
                    return;
                }
                phys = it->second;
            }
            const FieldDef* d = FindField(phys);
            if (!d)
            {
                errors.push_back("字段 '" + field + "' 不是已知控件（" +
                    std::string(keyboardTemplate
                        ? "键盘模板用 Key_A / Key_Space / Key_Up …"
                        : "Xbox 模板用 A / B / LB / LT / LSX …") + "）");
                return;
            }
            if (!inTemplate(phys))
            {
                errors.push_back("字段 '" + field + "' 与输入类型不匹配（" +
                    std::string(keyboardTemplate
                        ? "键盘输入应写 Key_*"
                        : "Xbox 输入不应写 Key_*") + "）");
                return;
            }
            FieldSlot slot = d->slot;
            // 指定 deviceName 时为输出字段添加设备名前缀以区分多设备命名空间
            slot.field = deviceName.empty() ? field : (deviceName + "." + field);
            m_Slots.push_back(slot);
            if (custom && phys != field)
                WL_INFO_TAG("INPUT", "绑定生效: {} -> 物理 {}", slot.field, phys);
        };
        for (const auto& a : axes)    add(a, true);
        for (const auto& b : buttons) add(b, false);
        return errors.empty();
    }

    // 清空并重填 out，按槽位类型从 PadSnapshot 提取按钮、扳机、键盘或摇杆值
    void GraphInput::Apply(const PadSnapshot& snap, std::map<std::string, float>& out) const
    {
        out.clear();
        for (const auto& s : m_Slots)
        {
            switch (s.kind)
            {
            case FieldSlot::Kind::Button:
                out[s.field] = (snap.buttons & s.mask) ? 1.0f : 0.0f;
                break;
            case FieldSlot::Kind::Trigger:
            {
                // 槽位约定 axis 为 4 对应左扳机 LT，其余情况取右扳机 RT
                const float v = (s.axis == 4) ? snap.lt : snap.rt;
                out[s.field] = v;
                break;
            }
            case FieldSlot::Kind::Key:
                out[s.field] = snap.KeyDown(s.key) ? 1.0f : 0.0f;
                break;
            case FieldSlot::Kind::Axis:
            {
                float v = 0.0f;
                switch (s.axis)
                {
                case 0: v = snap.lx; break;
                case 1: v = snap.ly; break;
                case 2: v = snap.rx; break;
                case 3: v = snap.ry; break;
                default: break;
                }
                // 仅摇杆轴应用死区平滑，扳机轴保持原始行程值不裁切
                out[s.field] = ApplyDeadzone(v);
                break;
            }
            }
        }
    }
}
