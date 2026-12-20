// ============================================================================
// File   : Robot-UI/src/core/RenameNotifier.h
// Module : Core / Service
// Brief  : 定义条目管理器抽象基类 ManagerBase 及全局重命名通知钩子
// Details:
//   - 声明 RenameHook 与 ManagerBase，规范条目增删改名、选中及剪贴板虚接口
//   - 提供 SetRenameHook 与 NotifyRenamed 静态机制分发重命名事件
//   - 内置 m_Open 窗口开关状态及 FindNodeIndex、NextId 等保护辅助方法
// ============================================================================
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>

// 全局重命名回调类型，接收资源类型、旧名称与新名称
using RenameHook = std::function<void(const char* kind, const std::string& oldName, const std::string& newName)>;
// 管理器面板通用基类，统一条目增删改、选择、剪贴板与窗口开关接口
class ManagerBase {
public:
    virtual ~ManagerBase() = default;
    static void SetRenameHook(RenameHook hook) { s_RenameHook = std::move(hook); }

    // ----------------------------------------------------------------------------
    // 条目查询与选择虚接口
    // ----------------------------------------------------------------------------
    virtual int     GetItemCount() const = 0;
    virtual int     GetItemId(int index) const = 0;
    virtual char* GetItemNameBuf(int index) = 0;
    virtual size_t  GetItemNameBufSize(int index) const { return 64; }
    virtual int  GetSelectedIndex() const { return -1; }
    virtual bool IsItemSelected(int index) const { return index == GetSelectedIndex(); }
    virtual void SelectItem(int index) { (void)index; }
    virtual const char* GetDeleteLabel() const { return "Delete Item"; }
    virtual bool CanDeleteItem(int index) const { return GetItemCount() > 1; }

    // ----------------------------------------------------------------------------
    // 面板绘制与剪贴板虚接口
    // ----------------------------------------------------------------------------
    virtual void DrawItemExtras(int index) { (void)index; }
    virtual void DrawContent() {}
    // 将当前选中条目导出为 YAML 字符串，默认返回空串
    virtual std::string ClipboardCopySelected() { return {}; }
    // 解析剪贴板传入的 YAML 字符串并执行条目粘贴
    virtual void        ClipboardPaste(const std::string& yaml) {}

    // ----------------------------------------------------------------------------
    // 条目增删改纯虚接口
    // ----------------------------------------------------------------------------
    virtual void AddItem() = 0;
    virtual void RemoveItem(int id) = 0;
    virtual void RenameItem(int id, const char* newName) = 0;
    void Open() { m_Open = true; }
    void Close() { m_Open = false; }
    bool IsOpen() const { return m_Open; }
    bool* GetOpenPtr() { return &m_Open; }
    // 触发已注册的 s_RenameHook 回调以广播资源重命名事件
    static void NotifyRenamed(const char* kind, const std::string& oldName, const std::string& newName)
    {
        if (s_RenameHook) s_RenameHook(kind, oldName, newName);
    }
protected:

    // ----------------------------------------------------------------------------
    // 受保护的节点查找与 ID 分配工具
    // ----------------------------------------------------------------------------
    // 按 id 在节点序列中线性查找索引，未命中时返回 -1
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
