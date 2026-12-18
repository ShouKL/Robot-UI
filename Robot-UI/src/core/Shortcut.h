#pragma once
// ==========================================================================
// Shortcut.h — 快捷键与软件级快捷键绑定
// ==========================================================================
#include "..\core\Core.h"
class FileManager;   // 只用指针，避免把 commdlg/文件对话框头带进每个包含者
// ==========================================================================
// 兼容 ImGui 1.84 — 自实现 ImGuiInputFlags (对齐 ImGui 1.91+ 路由语义)
// ==========================================================================
enum ImGuiInputFlags_
{
    ImGuiInputFlags_None = 0,
    ImGuiInputFlags_Repeat = 1 << 0,
    ImGuiInputFlags_RouteActiveItem = 1 << 1,
    ImGuiInputFlags_RouteGlobal = 1 << 2,
    ImGuiInputFlags_RouteAlways = 1 << 3,
    ImGuiInputFlags_RouteMask = ImGuiInputFlags_RouteActiveItem | ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_RouteAlways,
};
typedef int ImGuiInputFlags;
// ==========================================================================
// ShortcutBinding — 一个可重新绑定的快捷键
// ==========================================================================
struct ShortcutBinding
{
    ImGuiKey key = ImGuiKey_None;
    bool     ctrl = false;
    bool     shift = false;
    bool     alt = false;
    bool IsValid() const { return key != ImGuiKey_None; }
    // 格式化显示名称（如 "Ctrl + Shift + A"）
    static std::string ToString(ImGuiKey k, bool c, bool s, bool a);
    std::string ToString() const { return ToString(key, ctrl, shift, alt); }
};
// ==========================================================================
// ShortcutManager — 全局快捷键路由 & 可重新绑定
// ==========================================================================
class ShortcutManager
{
public:
    // ---- 动作 ID 枚举 ----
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
    // ---- 依赖注入 ----
    void SetFileManager(FileManager* fm) { m_FileManager = fm; }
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
    // 录制快捷键期间暂停所有全局快捷键路由，避免按下的键触发动作
    void SetCapturing(bool capturing)
    {
        if (capturing)
        {
            m_Capturing = true;
            m_ReleaseLatch = false;
        }
        else
        {
            // 录制结束的那一下按键往往还没松开；等所有按键释放后再恢复全局路由，
            // 否则 F1/F5 这类边沿触发的开关会在录制结束后立刻被触发。
            if (m_Capturing)
                m_ReleaseLatch = true;
            m_Capturing = false;
        }
    }
    bool IsCapturing() const { return m_Capturing || m_ReleaseLatch; }
    // ---- 绑定访问 ----
    ShortcutBinding& GetBinding(int action) { return m_Bindings[action]; }
    const ShortcutBinding& GetBinding(int action) const { return m_Bindings[action]; }
    int GetActionCount() const { return ACT_COUNT; }
    // ---- 静态工具 ----
    static bool Shortcut(ImGuiKey key, ImGuiInputFlags flags = 0, ImGuiID ownerId = 0);
    static std::string KeyName(ImGuiKey key);
    // ---- 可绑定按键列表（供录制/重绑定使用）----
    static const std::vector<ImGuiKey>& GetBindableKeys();
    // ---- 获取指定动作的默认绑定 ----
    static ShortcutBinding GetDefaultBinding(int action);
    // ---- 初始化面板开关指针 ----
    void InitPanelRefs(bool* optionOpen, bool* statusOpen, bool* terminalOpen,
        bool* monitorWallOpen, bool* aboutOpen);
    // ---- 每帧主入口（键盘快捷键）----
    void Process();
    // ---- 供 LogicGraph ShortcutTrigger 节点调用的动作执行 ----
    void ExecuteAction(int action);
    // ---- 动作描述（供 UI） ----
    static const char* GetActionCategory(int action);
    static const char* GetActionLabel(int action);
    std::string GetShortcutHint(int action) const;  // e.g. "Ctrl+N" from current binding
    // 序列化：软件 UI 快捷键 → .kernel
    std::string GetSoftwareBindingsYaml() const;
    void LoadSoftwareBindingsFromYaml(const std::string& yaml);
private:
    void InitDefaultBindings();
    FileManager* m_FileManager = nullptr;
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
    bool m_WasActive[ACT_COUNT] = {}; // 上一帧按键是否激活（边沿检测）
};
