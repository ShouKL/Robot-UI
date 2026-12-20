// ============================================================================
// File   : Robot-UI/src/core/ShortcutService.cpp
// Module : Core / Shortcut
// Brief  : 实现快捷键名称格式化、默认键位映射、按键处理与 YAML 导入导出
// Details:
//   - 提供 KeyName、ShortcutBinding::ToString 与 GetBindableKeys 等键位元信息
//   - 实现默认绑定初始化、动作分类与标签查询，以及面板指针关联与帧检测逻辑
//   - GetSoftwareBindingsYaml 与 LoadSoftwareBindingsFromYaml 序列化快捷键
// ============================================================================
#include "core/ShortcutService.h"

// ----------------------------------------------------------------------------
// 快捷键名称与默认映射
// ----------------------------------------------------------------------------
// 查询 ImGuiKey 对应的按键名称，无名称时回退为 Key_编号 格式
std::string ShortcutManager::KeyName(ImGuiKey key)
{
    const char* name = ImGui::GetKeyName(key);
    if (name && name[0]) return name;
    char buf[16];
    snprintf(buf, sizeof(buf), "Key_%d", (int)key);
    return buf;
}
// 将修饰键与主按键组合格式化为可读快捷键提示文本
std::string ShortcutBinding::ToString(ImGuiKey k, bool c, bool s, bool a)
{
    if (k == ImGuiKey_None) return "(click to bind)";
    std::string out;
    if (c) out += "Ctrl + ";
    if (s) out += "Shift + ";
    if (a) out += "Alt + ";
    const char* name = ImGui::GetKeyName(k);
    out += (name && name[0]) ? name : "?";
    return out;
}
// 返回支持用户自定义绑定的 ImGuiKey 静态白名单
const std::vector<ImGuiKey>& ShortcutManager::GetBindableKeys()
{
    static const std::vector<ImGuiKey> keys = {
        ImGuiKey_A, ImGuiKey_B, ImGuiKey_C, ImGuiKey_D, ImGuiKey_E, ImGuiKey_F, ImGuiKey_G,
        ImGuiKey_H, ImGuiKey_I, ImGuiKey_J, ImGuiKey_K, ImGuiKey_L, ImGuiKey_M, ImGuiKey_N,
        ImGuiKey_O, ImGuiKey_P, ImGuiKey_Q, ImGuiKey_R, ImGuiKey_S, ImGuiKey_T, ImGuiKey_U,
        ImGuiKey_V, ImGuiKey_W, ImGuiKey_X, ImGuiKey_Y, ImGuiKey_Z,
        ImGuiKey_0, ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4,
        ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8, ImGuiKey_9,
        ImGuiKey_F1,  ImGuiKey_F2,  ImGuiKey_F3,  ImGuiKey_F4,
        ImGuiKey_F5,  ImGuiKey_F6,  ImGuiKey_F7,  ImGuiKey_F8,
        ImGuiKey_F9,  ImGuiKey_F10, ImGuiKey_F11, ImGuiKey_F12,
        ImGuiKey_GraveAccent, ImGuiKey_Space, ImGuiKey_Tab, ImGuiKey_Enter, ImGuiKey_Escape,
        ImGuiKey_Backspace, ImGuiKey_Delete,
        ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow,
        ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Home, ImGuiKey_End,
        ImGuiKey_LeftCtrl, ImGuiKey_RightCtrl, ImGuiKey_LeftShift,
        ImGuiKey_RightShift, ImGuiKey_LeftAlt, ImGuiKey_RightAlt,
    };
    return keys;
}
// 按动作枚举索引返回默认快捷键绑定，越界返回空绑定
ShortcutBinding ShortcutManager::GetDefaultBinding(int action)
{
    static const ShortcutBinding defaults[] = {
        {ImGuiKey_N, true,  false, false},
        {ImGuiKey_O, true,  false, false},
        {ImGuiKey_S, true,  false, false},
        {ImGuiKey_S, true,  true,  false},
        {ImGuiKey_Z, true,  false, false},
        {ImGuiKey_Y, true,  false, false},
        {ImGuiKey_F1, false, false, false},
        {ImGuiKey_F2, false, false, false},
            {ImGuiKey_F4, false, false, false},
        {ImGuiKey_F5, false, false, false},
        {ImGuiKey_F7, false, false, false},
    };
    if (action >= 0 && action < (int)(sizeof(defaults) / sizeof(defaults[0])))
        return defaults[action];
    return {};
}
// 将全部动作的当前快捷键绑定重置为内置默认配置
void ShortcutManager::InitDefaultBindings()
{
    for (int i = 0; i < ACT_COUNT; ++i)
        m_Bindings[i] = GetDefaultBinding(i);
}
// 返回动作所属的功能分类名，未知动作返回空串
const char* ShortcutManager::GetActionCategory(int action)
{
    switch (action) {
    case ACT_FILE_NEW:
    case ACT_FILE_OPEN:
    case ACT_FILE_SAVE:
    case ACT_FILE_SAVEAS:          return "File";
    case ACT_UNDO:
    case ACT_REDO:                 return "Edit";
    case ACT_TOGGLE_OPTION:
    case ACT_TOGGLE_STATUS:
    case ACT_TOGGLE_TERMINAL:
    case ACT_TOGGLE_MONITORWALL:
    case ACT_TOGGLE_ABOUT:         return "Navigation";
    default:                       return "";
    }
}
// 返回动作显示标签与 YAML 键名，未知动作返回空串
const char* ShortcutManager::GetActionLabel(int action)
{
    switch (action) {
    case ACT_FILE_NEW:             return "File New";
    case ACT_FILE_OPEN:            return "File Open";
    case ACT_FILE_SAVE:            return "File Save";
    case ACT_FILE_SAVEAS:          return "File Save As";
    case ACT_UNDO:                 return "Undo";
    case ACT_REDO:                 return "Redo";
    case ACT_TOGGLE_OPTION:        return "Toggle Option Panel";
    case ACT_TOGGLE_STATUS:        return "Toggle Status Panel";
    case ACT_TOGGLE_TERMINAL:      return "Toggle Terminal Panel";
    case ACT_TOGGLE_MONITORWALL:   return "Toggle Monitor Wall";
    case ACT_TOGGLE_ABOUT:         return "Toggle About";
    default:                       return "";
    }
}
// 获取动作当前有效快捷键的展示文本，越界或未绑定返回空串
std::string ShortcutManager::GetShortcutHint(int action) const
{
    if (action < 0 || action >= ACT_COUNT) return "";
    const auto& b = m_Bindings[action];
    if (!b.IsValid()) return "";
    return b.ToString();
}

// ----------------------------------------------------------------------------
// 面板指针注入与帧轮询处理
// ----------------------------------------------------------------------------
// 绑定受控面板开关指针并初始化默认快捷键映射
void ShortcutManager::InitPanelRefs(bool* optionOpen, bool* statusOpen, bool* terminalOpen,
    bool* monitorWallOpen, bool* aboutOpen)
{
    m_pOptionOpen = optionOpen;
    m_pStatusOpen = statusOpen;
    m_pTerminalOpen = terminalOpen;
    m_pMonitorWallOpen = monitorWallOpen;
    m_pAboutOpen = aboutOpen;
    InitDefaultBindings();
}
// 每帧轮询 ImGui 键盘状态并分派面板切换与文件单次触发动作
void ShortcutManager::Process()
{
    ++m_FrameCount;
    // 跳过启动前 60 帧，防止初始化期间焦点或按键状态抖动导致误触发
    if (m_FrameCount < 60) return;
    if (m_Capturing) return;
    // 释放锁存：按键重绑定后等待全键松开，并同步 m_WasActive 防止立即触发
    if (m_ReleaseLatch)
    {
        bool anyDown = false;
        for (ImGuiKey k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END;
            k = (ImGuiKey)((int)k + 1))
            if (ImGui::IsKeyDown(k)) { anyDown = true; break; }
        if (anyDown)
        {
            ImGuiIO& ioLatch = ImGui::GetIO();
            for (int i = 0; i < ACT_COUNT; ++i)
            {
                const ShortcutBinding& b = m_Bindings[i];
                m_WasActive[i] = b.IsValid()
                    && ioLatch.KeyCtrl == b.ctrl && ioLatch.KeyShift == b.shift
                    && ioLatch.KeyAlt == b.alt && ImGui::IsKeyDown(b.key);
            }
            return;
        }
        m_ReleaseLatch = false;
    }
    // 文本输入激活时屏蔽全局快捷键；面板切换做边沿去抖，文件操作禁用连发
    ImGuiIO& io = ImGui::GetIO();
#define TOGGLE_EDGE(idx, ptr) \
        { auto& b = m_Bindings[idx]; \
          if (b.IsValid()) { \
            bool active = (io.KeyCtrl == b.ctrl && io.KeyShift == b.shift && io.KeyAlt == b.alt) \
                       && ImGui::IsKeyDown(b.key) && !io.WantTextInput; \
            if (active && !m_WasActive[idx]) { \
                if (ptr) *ptr = !*ptr; \
            } \
            m_WasActive[idx] = active; \
          } }
#define ONESHOT(idx, cb) \
        { auto& b = m_Bindings[idx]; \
          if (b.IsValid() && io.KeyCtrl == b.ctrl && io.KeyShift == b.shift && io.KeyAlt == b.alt) \
            if (ImGui::IsKeyPressed(b.key, false) && !io.WantTextInput) \
                { if (cb) cb(); } }
    ONESHOT(ACT_FILE_NEW, m_FileNewCb)
        ONESHOT(ACT_FILE_OPEN, m_FileOpenCb)
        ONESHOT(ACT_FILE_SAVE, m_FileSaveCb)
        ONESHOT(ACT_FILE_SAVEAS, m_FileSaveAsCb)
        TOGGLE_EDGE(ACT_TOGGLE_OPTION, m_pOptionOpen)
        TOGGLE_EDGE(ACT_TOGGLE_STATUS, m_pStatusOpen)
        TOGGLE_EDGE(ACT_TOGGLE_TERMINAL, m_pTerminalOpen)
        TOGGLE_EDGE(ACT_TOGGLE_MONITORWALL, m_pMonitorWallOpen)
        TOGGLE_EDGE(ACT_TOGGLE_ABOUT, m_pAboutOpen)
#undef TOGGLE_EDGE
#undef ONESHOT
}
// 根据动作编号直接触发关联回调或翻转对应面板开关状态
void ShortcutManager::ExecuteAction(int action)
{
    switch (action) {
    case ACT_FILE_NEW:    if (m_FileNewCb)   m_FileNewCb();   break;
    case ACT_FILE_OPEN:   if (m_FileOpenCb)  m_FileOpenCb();  break;
    case ACT_FILE_SAVE:   if (m_FileSaveCb)  m_FileSaveCb();  break;
    case ACT_FILE_SAVEAS: if (m_FileSaveAsCb) m_FileSaveAsCb(); break;
    case ACT_UNDO:        if (m_UndoCb)       m_UndoCb();       break;
    case ACT_REDO:        if (m_RedoCb)       m_RedoCb();       break;
    case ACT_TOGGLE_OPTION:       if (m_pOptionOpen)       *m_pOptionOpen = !*m_pOptionOpen;       break;
    case ACT_TOGGLE_STATUS:       if (m_pStatusOpen)       *m_pStatusOpen = !*m_pStatusOpen;       break;
    case ACT_TOGGLE_TERMINAL:     if (m_pTerminalOpen)     *m_pTerminalOpen = !*m_pTerminalOpen;     break;
    case ACT_TOGGLE_MONITORWALL:  if (m_pMonitorWallOpen)  *m_pMonitorWallOpen = !*m_pMonitorWallOpen;  break;
    case ACT_TOGGLE_ABOUT:        if (m_pAboutOpen)        *m_pAboutOpen = !*m_pAboutOpen;        break;
    default: break;
    }
}

// ----------------------------------------------------------------------------
// 快捷键 YAML 序列化与反序列化
// ----------------------------------------------------------------------------
// 将单个有效快捷键绑定格式化为单行缩进 YAML 映射条目
static std::string BindingToYamlEntry(const char* key, const ShortcutBinding& b)
{
    if (!b.IsValid()) return "";
    char buf[256];
    snprintf(buf, sizeof(buf), "    %s: {key: %d, ctrl: %s, shift: %s, alt: %s}\n",
        key, (int)b.key,
        b.ctrl ? "true" : "false",
        b.shift ? "true" : "false",
        b.alt ? "true" : "false");
    return buf;
}
// 导出软件动作快捷键配置为 YAML 映射文本，跳过无效绑定
std::string ShortcutManager::GetSoftwareBindingsYaml() const
{
    std::string out;
    // 从 ACT_FILE_OPEN 起遍历导出，刻意跳过枚举索引更靠前的动作
    for (int i = ACT_FILE_OPEN; i < ACT_COUNT; ++i) {
        std::string entry = BindingToYamlEntry(GetActionLabel(i), m_Bindings[i]);
        out += entry;
    }
    return out;
}
// 从 YAML 文本解析软件快捷键配置并覆盖对应动作绑定
void ShortcutManager::LoadSoftwareBindingsFromYaml(const std::string& yaml)
{
    try
    {
        YAML::Node root = YAML::Load(yaml);
        if (!root.IsMap()) return;
        for (int i = ACT_FILE_OPEN; i < ACT_COUNT; ++i) {
            const char* label = GetActionLabel(i);
            if (!label || !label[0]) continue;
            if (const YAML::Node& n = root[label]; n.IsDefined() && n.IsMap()) {
                if (const YAML::Node& k = n["key"]; k.IsDefined())
                {
                    const int key = k.as<int>();
                    // 校验读取到的键值落在 ImGui 命名键合法区间内，防止非法枚举写入
                    if (key >= ImGuiKey_NamedKey_BEGIN && key < ImGuiKey_NamedKey_END)
                        m_Bindings[i].key = (ImGuiKey)key;
                }
                if (const YAML::Node& c = n["ctrl"]; c.IsDefined())
                    m_Bindings[i].ctrl = c.as<bool>();
                if (const YAML::Node& s = n["shift"]; s.IsDefined())
                    m_Bindings[i].shift = s.as<bool>();
                if (const YAML::Node& a = n["alt"]; a.IsDefined())
                    m_Bindings[i].alt = a.as<bool>();
            }
        }
    }
    // 捕获并忽略 YAML 解析异常，确保异常配置不会破坏现有快捷键表
    catch (const std::exception&)
    {
    }
}
