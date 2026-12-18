#pragma once
// ==========================================================================
// ManagerBase.h — 列表式配置管理器基类
// --------------------------------------------------------------------------
// 一条链路里的"多实例配置"（机器人模式、手柄、图、通信、图传）共用同一套
// 列表语义：条目访问 / 增删改名 / 选中 / 剪贴板 / 统一绘制入口。
// 派生类只需实现数据访问，列表 UI 由 DrawContent 的调用方负责。
// ==========================================================================
#include <cstddef>
#include <functional>
#include <string>
#include <utility>

// 重命名钩子：kind = "robot" / "gamepad" / "graph" / "comm" / "stream"
// 宿主用它同步改写所有按名字的引用（.rconfig 里的 robot/gamepad/graph）。
using RenameHook = std::function<void(const char* kind, const std::string& oldName, const std::string& newName)>;
class ManagerBase {
public:
    virtual ~ManagerBase() = default;
    static void SetRenameHook(RenameHook hook) { s_RenameHook = std::move(hook); }
    // ---- 必须由子类实现：数据访问 ----
    virtual int     GetItemCount() const = 0;
    virtual int     GetItemId(int index) const = 0;
    virtual char* GetItemNameBuf(int index) = 0;
    virtual size_t  GetItemNameBufSize(int index) const { return 64; }
    // ---- 可选覆写：列表行为 ----
    virtual int  GetSelectedIndex() const { return -1; }
    virtual bool IsItemSelected(int index) const { return index == GetSelectedIndex(); }
    virtual void SelectItem(int index) { (void)index; }
    virtual const char* GetDeleteLabel() const { return "Delete Item"; }
    virtual bool CanDeleteItem(int index) const { return GetItemCount() > 1; }
    virtual void DrawItemExtras(int index) { (void)index; }
    // ---- 统一列表绘制（子类通常不再需要覆写） ----
    virtual void DrawContent() {}
    // ---- Clipboard (Copy/Paste via YAML) ----
    // Override in subclasses to serialize/deserialize the selected item.
    // Return empty string if copy is not supported / nothing selected.
    virtual std::string ClipboardCopySelected() { return {}; }
    virtual void        ClipboardPaste(const std::string& yaml) {}
    virtual void AddItem() = 0;
    virtual void RemoveItem(int id) = 0;
    virtual void RenameItem(int id, const char* newName) = 0;
    void Open() { m_Open = true; }
    void Close() { m_Open = false; }
    bool IsOpen() const { return m_Open; }
    bool* GetOpenPtr() { return &m_Open; }
    // 文件/对象改名后通知宿主（Sidebar 改文件名时也要用）
    static void NotifyRenamed(const char* kind, const std::string& oldName, const std::string& newName)
    {
        if (s_RenameHook) s_RenameHook(kind, oldName, newName);
    }
protected:
    template<typename NodeVec>
    int FindNodeIndex(const NodeVec& nodes, int id) const {
        for (int i = 0; i < (int)nodes.size(); ++i)
            if (nodes[i].id == id) return i;
        return -1;
    }
    int   NextId() { return m_NextId++; }
    void  ResetNextId(int start = 1) { m_NextId = start; }
    int   GetNextId() const { return m_NextId; }
    bool m_Open = true;
private:
    int m_NextId = 1;
    static inline RenameHook s_RenameHook;
};
