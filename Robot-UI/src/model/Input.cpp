// ==========================================================================
// Input.cpp — 手柄映射与其管理器
// ==========================================================================
#include "Input.h"
#include <GLFW/glfw3.h>
#include "Walnut/Image.h"
#include "Project.h"
#include "..\io\FileManager.h"
#include <cstring>
#include <windows.h>
#include <XInput.h>
#include <mutex>
// ==========================================================================
// ==========================================================================
// 构造 / 析构 / 拷贝
// ==========================================================================
InputMapper::InputMapper()
{
    m_Keys = std::vector<KeyInfo>{
        {ImVec2(938, 340), ImVec2(1250, 351), 17, "A",      "A",    GLFW_GAMEPAD_BUTTON_A,              false},
        {ImVec2(987, 300), ImVec2(1250, 283), 17, "B",      "B",    GLFW_GAMEPAD_BUTTON_B,              false},
        {ImVec2(898, 310), ImVec2(1250, 418), 17, "X",      "X",    GLFW_GAMEPAD_BUTTON_X,              false},
        {ImVec2(945, 265), ImVec2(1250, 218), 17, "Y",      "Y",    GLFW_GAMEPAD_BUTTON_Y,              false},
        {ImVec2(550, 205), ImVec2(312,  154), 17, "LB",            "LB",   GLFW_GAMEPAD_BUTTON_LEFT_BUMPER,   false},
        {ImVec2(995, 205), ImVec2(1250, 154), 17, "RB",            "RB",   GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER,  false},
        {ImVec2(595, 327), ImVec2(312,  314), 15, "LS", "L3",   GLFW_GAMEPAD_BUTTON_LEFT_THUMB,     false},
        {ImVec2(857, 416), ImVec2(1250, 556), 15, "RS", "R3",   GLFW_GAMEPAD_BUTTON_RIGHT_THUMB,    false},
        {ImVec2(723, 309), ImVec2(655,  548), 15, "VIEW",   "View", GLFW_GAMEPAD_BUTTON_BACK,            false},
        {ImVec2(818, 309), ImVec2(879,  548), 15, "MENU",   "Menu", GLFW_GAMEPAD_BUTTON_START,           false},
        {ImVec2(685, 370), ImVec2(312,  350), 13, "UP",       "U",    GLFW_GAMEPAD_BUTTON_DPAD_UP,         false},
        {ImVec2(685, 420), ImVec2(312,  485), 13, "DOWN",     "D",    GLFW_GAMEPAD_BUTTON_DPAD_DOWN,       false},
        {ImVec2(655, 395), ImVec2(312,  439), 13, "LEFT",     "L",    GLFW_GAMEPAD_BUTTON_DPAD_LEFT,       false},
        {ImVec2(715, 395), ImVec2(312,  396), 13, "RIGHT",    "R",    GLFW_GAMEPAD_BUTTON_DPAD_RIGHT,      false},
        {ImVec2(575, 160), ImVec2(312,   80), 20, "LT",            "LT",   GLFW_GAMEPAD_AXIS_LEFT_TRIGGER,      true},
        {ImVec2(960, 160), ImVec2(1250,  80), 20, "RT",            "RT",   GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER,     true},
        {ImVec2(595, 327), ImVec2(312,  205), 30, "LSX",     "LS X", GLFW_GAMEPAD_AXIS_LEFT_X,           true},
        {ImVec2(595, 327), ImVec2(312,  265), 30, "LSY",     "LS Y", GLFW_GAMEPAD_AXIS_LEFT_Y,           true},
        {ImVec2(857, 416), ImVec2(1250, 455), 30, "RSX",     "RS X", GLFW_GAMEPAD_AXIS_RIGHT_X,          true},
        {ImVec2(857, 416), ImVec2(1250, 515), 30, "RSY",     "RS Y", GLFW_GAMEPAD_AXIS_RIGHT_Y,          true}
    };
}
InputMapper::~InputMapper() {}
InputMapper::InputMapper(const InputMapper& other)
    : id(other.id)
    , isSelected(other.isSelected)
    , gamepad_type(other.gamepad_type)
    , deviceName(other.deviceName)
    , deviceRaw(other.deviceRaw)
    , inputType(other.inputType)
    , baseType(other.baseType)
    , sourceKind(other.sourceKind)
    , sourceIndex(other.sourceIndex)
    , mappings(other.mappings)
    , m_KeyBoundActions(other.m_KeyBoundActions)
    , m_SelectedKey(other.m_SelectedKey)
    , m_NextKeyID(other.m_NextKeyID)
    , m_Renaming(other.m_Renaming)
    , m_RenamingKeyId(other.m_RenamingKeyId)
    , m_PendingDeleteKeyId(other.m_PendingDeleteKeyId)
    , m_Keys(other.m_Keys)
    , m_RawKeyValues(other.m_RawKeyValues)
{
    strncpy_s(name, other.name, sizeof(name) - 1);
    strncpy_s(m_RenameBuffer, other.m_RenameBuffer, sizeof(m_RenameBuffer) - 1);
}
InputMapper& InputMapper::operator=(const InputMapper& other)
{
    if (this == &other)
        return *this;
    id = other.id;
    isSelected = other.isSelected;
    strncpy_s(name, other.name, sizeof(name) - 1);
    gamepad_type = other.gamepad_type;
    deviceName = other.deviceName;
    deviceRaw = other.deviceRaw;
    inputType = other.inputType;
    baseType = other.baseType;
    sourceKind = other.sourceKind;
    sourceIndex = other.sourceIndex;
    mappings = other.mappings;
    m_KeyBoundActions = other.m_KeyBoundActions;
    m_SelectedKey = other.m_SelectedKey;
    m_NextKeyID = other.m_NextKeyID;
    m_Renaming = other.m_Renaming;
    m_RenamingKeyId = other.m_RenamingKeyId;
    strncpy_s(m_RenameBuffer, other.m_RenameBuffer, sizeof(m_RenameBuffer) - 1);
    m_PendingDeleteKeyId = other.m_PendingDeleteKeyId;
    m_Keys = other.m_Keys;
    m_RawKeyValues = other.m_RawKeyValues;
    return *this;
}
// 显式移动：因 std::mutex 不可移动，实现为拷贝 + 默认构造 mutex
InputMapper::InputMapper(InputMapper&& other)
    : InputMapper()
{
    *this = static_cast<const InputMapper&>(other);
}
InputMapper& InputMapper::operator=(InputMapper&& other)
{
    if (this == &other) return *this;
    return operator=(static_cast<const InputMapper&>(other));
}
// ==========================================================================
// 按键管理
// ==========================================================================
// ==========================================================================
// 按键绑定 / 状态查询
// ==========================================================================
// 由 InputRuntime（DeviceRegistry 采样 + GraphInput 编译）喂入：
// 一次写入两种键——字段名（图/编辑器用）与面板键名（Button_A / L_Stick_X …）。
// mapper 自己不再轮询硬件。
// 自定义布局：按实际轴的个数生成画布上的按键/轴
// 键盘模板的物理键：Key_A … Key_Z / Key_0 … Key_9 / Key_Space … / Key_Up … / Key_F1 … F12
// ==========================================================================
// InputManager 实现
// ==========================================================================
#include "..\io\FileManager.h"
InputEditor::InputEditor()
{
    ResetToDefault();
}
void InputEditor::ResetToDefault()
{
    m_Mapper = InputMapper{};
    m_Mapper.id = 1;
    strncpy_s(m_Mapper.name, "Default", sizeof(m_Mapper.name) - 1);
    m_Mapper.isSelected = true;
}
