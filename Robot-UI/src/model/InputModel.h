// ============================================================================
// File   : Robot-UI/src/model/InputModel.h
// Module : Model / Input
// Brief  : 声明输入枚举、键位结构及 InputMapper 与 InputEditor 接口
// Details:
//   - 定义 InputType 枚举与 KeyMapping、KeyInfo 结构体，描述逻辑键名、坐标与轴属性
//   - InputMapper 声明线程安全原始键值读写、绑定触发与键位增删改名接口
//   - InputEditor 封装 InputMapper 状态及 Xbox/键盘画布、键位网格绘制接口
// ============================================================================
#pragma once

#include <cstring>
#include "core/Core.h"

// ----------------------------------------------------------------------------
// 输入设备与键位映射数据结构
// ----------------------------------------------------------------------------
// 定义输入映射器支持的物理设备类型枚举
enum class InputType { Xbox, Keyboard, Custom };
// 描述逻辑键位名称与物理手柄或键盘按键的绑定记录
struct KeyMapping
{
    int key_id = 0;
    std::string key_name;
    std::string gamepad_key;
    ImVec2 key_pos;
    bool is_bound = false;
    bool is_analog = false;
};
// 描述物理按键或摇杆轴的画布坐标、标签与 GLFW 编号
struct KeyInfo
{
    ImVec2 pos;
    ImVec2 textPos;
    float radius;
    std::string name;
    std::string label;
    int glfw_id;
    bool is_axis;
    bool axis_positive = true;
};

// ----------------------------------------------------------------------------
// InputMapper 映射器声明
// ----------------------------------------------------------------------------
// 管理输入设备属性、逻辑键位映射表与实时原始键值
class InputMapper
{
public:
    int id = 0;
    bool isSelected = false;
    char name[64] = "Default";
    InputType gamepad_type = InputType::Xbox;
    std::string deviceName;
std::string deviceRaw = "xbox";
    std::string inputType = "xbox";
    std::string baseType = "xbox";
    std::string sourceKind = "xinput";
    int         sourceIndex = 0;
    std::vector<KeyMapping> mappings;
    InputMapper();
    ~InputMapper();
    InputMapper(const InputMapper& other);
    InputMapper& operator=(const InputMapper& other);
    InputMapper(InputMapper&& other);
    InputMapper& operator=(InputMapper&& other);

    // ----------------------------------------------------------------------------
    // 输入键值读写与键位管理接口
    // ----------------------------------------------------------------------------
    // 更新指定物理按键的实时原始输入数值
    void  SetRawKeyValue(const std::string& keyName, float value);
    // 批量应用输入字段映射表中的原始键值
    void  ApplyFields(const std::map<std::string, float>& fields);
    // 轮询当前物理输入状态以执行待定键位绑定
    void  TickBinding();
    float GetRawKeyValue(const std::string& keyName) const;
    // 结合按键与轴方向配置计算归一化激活强度
    float CalcActivation(const KeyInfo&, float) const;
    // 新增逻辑键位条目并返回新分配的键位 ID
    int AddKey(const std::string&, bool);
    // 按指定键位 ID 移除对应的逻辑映射条目
    void RemoveKey(int);
    // 修改指定 ID 逻辑键位的显示名称
    void RenameKey(int, const std::string&);
    // 解除指定逻辑键名关联的物理按键绑定
    void UnbindKey(const std::string&);
    // 扫描现有映射列表以更新下一个可用键位 ID
    void UpdateNextKeyID();
    // 重建键盘模式下的物理按键布局描述列表
    void RebuildKeyboardKeys();
    const std::vector<KeyInfo>& GetKeyboardPhysicalKeys() const { return m_KeyboardKeys; }
    const std::vector<KeyInfo>& GetActivePhysicalKeys() const;
    const std::map<std::string, std::vector<std::string>>& GetKeyBoundActions() const { return m_KeyBoundActions; }
    const std::string& GetSelectedKey() const { return m_SelectedKey; }
    void SetSelectedKey(const std::string& k) { m_SelectedKey = k; }
    bool IsRenaming(int keyId) const { return m_Renaming && m_RenamingKeyId == keyId; }
    char* GetRenameBuffer() { return m_RenameBuffer; }
    void BeginRename(int id, const std::string& name) { m_Renaming = true; m_RenamingKeyId = id; strncpy_s(m_RenameBuffer, name.c_str(), sizeof(m_RenameBuffer) - 1); }
    void EndRename(bool confirmed) { if (confirmed && m_RenameBuffer[0]) { RenameKey(m_RenamingKeyId, m_RenameBuffer); } m_Renaming = false; }
    void SetPendingDeleteKeyId(int id) { m_PendingDeleteKeyId = id; }
    // 统一处理并清理标记为待删除的逻辑键位
    void ProcessPendingDeletes();
    // 重建物理按键名到逻辑动作名列表的反向索引
    void RefreshBoundKeys();

// ----------------------------------------------------------------------------
// 私有绑定逻辑与状态存储
// ----------------------------------------------------------------------------
private:
    // 将当前选中的逻辑键位绑定到超过阈值的物理按键
    void BindKey();
    std::map<std::string, std::vector<std::string>> m_KeyBoundActions;
    std::string m_SelectedKey;
    int m_NextKeyID = 1;
    // 触发交互式按键绑定所需的最小输入激活阈值
    static constexpr float k_BindThreshold = 0.5f;
    std::vector<KeyInfo> m_KeyboardKeys;
    bool m_Renaming = false;
    int m_RenamingKeyId = 0;
    char m_RenameBuffer[128] = {};
    int m_PendingDeleteKeyId = 0;
    std::vector<KeyInfo> m_Keys;
    std::map<std::string, float> m_RawKeyValues;
    // 保护 m_RawKeyValues 跨线程访问的互斥锁
    mutable std::mutex m_RawKeyValuesMutex;
};

// ----------------------------------------------------------------------------
// InputEditor 编辑器声明
// ----------------------------------------------------------------------------
// 封装当前编辑中的 InputMapper 并驱动输入界面渲染
class InputEditor
{
public:
    InputEditor();
    void Load(InputMapper m) { m_Mapper = std::move(m); }
    InputMapper& Mapper() { return m_Mapper; }
    const InputMapper& Mapper() const { return m_Mapper; }

    // ----------------------------------------------------------------------------
    // 编辑器界面绘制与状态管理
    // ----------------------------------------------------------------------------
    // 绘制输入映射编辑器主面板及交互控件
    void DrawContent();
    // 根据设备类型分发绘制映射器配置界面
    void DrawInputMapper(InputMapper& mapper);
    // 绘制 Xbox 手柄交互画布与按键高亮状态
    void DrawXboxCanvas(InputMapper& mapper);
    // 绘制键盘按键交互画布与绑定状态
    void DrawKeyboardCanvas(InputMapper& mapper);
    // 按数字或模拟类型分栏绘制逻辑键位列表网格
    void DrawKeyGrid(InputMapper& mapper, bool analog, float height);
    // 将当前映射器恢复为默认 Xbox 配置
    void ResetToDefault();
    // 释放输入编辑器持有的静态纹理图形资源
    static void ReleaseTextures();
private:
    InputMapper m_Mapper;
};
