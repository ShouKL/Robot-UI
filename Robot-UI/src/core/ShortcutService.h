// ============================================================================
// File   : Robot-UI/src/core/ShortcutService.h
// Module : Core / Shortcut
// Brief  : 声明快捷键绑定结构体 ShortcutBinding 与管理器 ShortcutManager
// Details:
//   - ShortcutBinding 封装 ImGuiKey 与 Ctrl/Shift/Alt 修饰键状态及校验
//   - ShortcutManager 定义 Action 枚举，管理文件、撤销重做回调及面板开关指针
//   - 提供按键捕获防抖状态 SetCapturing、每帧轮询 Process 及 YAML 存取接口
// ============================================================================
#pragma once

#include "core/Core.h"
// 描述单个快捷键的按键与修饰键组合绑定信息
struct ShortcutBinding
{
    ImGuiKey key = ImGuiKey_None;
    bool     ctrl = false;
    bool     shift = false;
    bool     alt = false;
    bool IsValid() const { return key != ImGuiKey_None; }
    static std::string ToString(ImGuiKey k, bool c, bool s, bool a);
    std::string ToString() const { return ToString(key, ctrl, shift, alt); }
};
// 管理全局快捷键绑定、输入捕获状态与动作分发
class ShortcutManager
{
public:

    // ----------------------------------------------------------------------------
    // 动作枚举定义
    // ----------------------------------------------------------------------------
    // 定义支持快捷键触发的全局操作与面板切换动作
    enum Action : int {
        ACT_FILE_NEW = 0,
        ACT_FILE_OPEN,
        ACT_FILE_SAVE,
        ACT_FILE_SAVEAS,
        ACT_UNDO,
        ACT_REDO,
        ACT_TOGGLE_OPTION,
        ACT_TOGGLE_STATUS,
        ACT_TOGGLE_TERMINAL,
        ACT_TOGGLE_MONITORWALL,
        ACT_TOGGLE_ABOUT,
        ACT_COUNT
    };

    // ----------------------------------------------------------------------------
    // 回调与捕获状态设置
    // ----------------------------------------------------------------------------
    // 注册新建、打开、保存与另存为文件操作的回调函数
    void SetFileCallbacks(std::function<void()> newFile, std::function<void()> open, std::function<void()> save, std::function<void()> saveAs)
    {
        m_FileNewCb = std::move(newFile);
        m_FileOpenCb = std::move(open);
        m_FileSaveCb = std::move(save);
        m_FileSaveAsCb = std::move(saveAs);
    }
    void SetUndoRedoCallbacks(std::function<void()> undo, std::function<void()> redo)
    {
        m_UndoCb = std::move(undo);
        m_RedoCb = std::move(redo);
    }
    // 切换快捷键录制捕获状态并管理按键释放锁存
    void SetCapturing(bool capturing)
    {
        if (capturing)
        {
            m_Capturing = true;
            m_ReleaseLatch = false;
        }
        else
        {
            // 退出捕获时置位释放锁存，避免同次松键误触发快捷键
            if (m_Capturing)
                m_ReleaseLatch = true;
            m_Capturing = false;
        }
    }
    bool IsCapturing() const { return m_Capturing || m_ReleaseLatch; }
    ShortcutBinding& GetBinding(int action) { return m_Bindings[action]; }
    const ShortcutBinding& GetBinding(int action) const { return m_Bindings[action]; }
    int GetActionCount() const { return ACT_COUNT; }

    // ----------------------------------------------------------------------------
    // 键位查询与默认配置
    // ----------------------------------------------------------------------------
    static std::string KeyName(ImGuiKey key);
    static const std::vector<ImGuiKey>& GetBindableKeys();
    static ShortcutBinding GetDefaultBinding(int action);

    // ----------------------------------------------------------------------------
    // 面板关联与事件处理
    // ----------------------------------------------------------------------------
    // 绑定各工具窗口的开关状态指针以支持快捷键切换显示
    void InitPanelRefs(bool* optionOpen, bool* statusOpen, bool* terminalOpen,
        bool* monitorWallOpen, bool* aboutOpen);
    // 每帧轮询键盘输入并触发匹配的快捷键动作
    void Process();
    // 根据动作枚举执行对应文件回调或翻转面板开关状态
    void ExecuteAction(int action);
    static const char* GetActionCategory(int action);
    static const char* GetActionLabel(int action);
    std::string GetShortcutHint(int action) const;

    // ----------------------------------------------------------------------------
    // 配置序列化
    // ----------------------------------------------------------------------------
    // 将当前软件快捷键配置导出为 YAML 格式文本
    std::string GetSoftwareBindingsYaml() const;
    // 从 YAML 文本解析并覆盖加载软件快捷键绑定
    void LoadSoftwareBindingsFromYaml(const std::string& yaml);
private:

    // ----------------------------------------------------------------------------
    // 私有辅助与状态成员
    // ----------------------------------------------------------------------------
    void InitDefaultBindings();
    std::function<void()> m_FileNewCb;
    std::function<void()> m_FileOpenCb;
    std::function<void()> m_FileSaveCb;
    std::function<void()> m_FileSaveAsCb;
    std::function<void()> m_UndoCb;
    std::function<void()> m_RedoCb;
    bool* m_pOptionOpen = nullptr;
    bool* m_pStatusOpen = nullptr;
    bool* m_pTerminalOpen = nullptr;
    bool* m_pMonitorWallOpen = nullptr;
    bool* m_pAboutOpen = nullptr;
    ShortcutBinding m_Bindings[ACT_COUNT];
    int  m_FrameCount = 0;
    bool m_Capturing = false;
    bool m_ReleaseLatch = false;
    bool m_WasActive[ACT_COUNT] = {};
};
