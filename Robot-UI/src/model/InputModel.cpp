// ============================================================================
// File   : Robot-UI/src/model/InputModel.cpp
// Module : Model / Input
// Brief  : 实现 InputMapper 键位预设、拷贝移动及 InputEditor 默认重置
// Details:
//   - InputMapper 构造函数预置 20 个 Xbox 按键与摇杆轴 KeyInfo 及 GLFW 映射
//   - 实现 InputMapper 析构、拷贝与移动构造/赋值，复制映射与重命名缓冲区
//   - InputEditor::ResetToDefault 将 m_Mapper 重置为默认选中配置
// ============================================================================
#include "model/InputModel.h"
#include <GLFW/glfw3.h>
#include <cstring>
#include <mutex>

// ----------------------------------------------------------------------------
// InputMapper 构造与拷贝控制
// ----------------------------------------------------------------------------
// 初始化默认 Xbox 手柄物理按键与摇杆轴布局表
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
// 复制映射器配置与运行状态并跳过不可拷贝的互斥锁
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
// 拷贝赋值所有映射字段并保持互斥锁成员独立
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
// 移动构造先默认初始化再转发至拷贝赋值运算符
InputMapper::InputMapper(InputMapper&& other)
    : InputMapper()
{
    // 强转为常左值引用以复用拷贝赋值并避开互斥锁成员
    *this = static_cast<const InputMapper&>(other);
}
// 移动赋值委托拷贝赋值运算符完成状态复制
InputMapper& InputMapper::operator=(InputMapper&& other)
{
    if (this == &other) return *this;
    return operator=(static_cast<const InputMapper&>(other));
}

// ----------------------------------------------------------------------------
// InputEditor 初始化与重置
// ----------------------------------------------------------------------------
// 构造输入编辑器并加载默认映射器配置
InputEditor::InputEditor()
{
    ResetToDefault();
}
// 重建默认 InputMapper 实例并设为 ID 1 的选中项
void InputEditor::ResetToDefault()
{
    m_Mapper = InputMapper{};
    m_Mapper.id = 1;
    strncpy_s(m_Mapper.name, "Default", sizeof(m_Mapper.name) - 1);
    m_Mapper.isSelected = true;
}
