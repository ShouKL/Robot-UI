// ============================================================================
// File   : Robot-UI/src/runtime/input/GraphInput.h
// Module : Runtime / Input
// Brief  : 声明逻辑图输入槽位编译、快照映射类 GraphInput 及模板校验函数
// Details:
//   - 定义 kStickDeadzone 与 FieldSlot，区分 Button、Axis、Trigger、Key 槽位
//   - 声明 GraphInput 类，提供 Compile 编译配置与 Apply 转换 PadSnapshot 为浮点表
//   - 声明 FindKeyCode 与 FieldFitsTemplate，用于键码查找和模板字段兼容性检查
// ============================================================================
#pragma once

#include "runtime/input/DeviceRegistry.h"
#include <map>
#include <set>
#include <string>
#include <vector>

// 输入字段槽位编译与快照求值命名空间
namespace input
{
    inline constexpr float kStickDeadzone = 0.15f;

    // ----------------------------------------------------------------------------
    // 核心类型定义
    // ----------------------------------------------------------------------------
    // 描述编译后的单个输入字段与物理控件槽位映射关系
    struct FieldSlot
    {
        // 区分按键、模拟轴、扳机和键盘四类物理输入源
        enum class Kind { Button, Axis, Trigger, Key } kind = Kind::Button;
        std::string field;
        uint32_t    mask = 0;
        int         axis = 0;
        int         key = 0;
    };

    // ----------------------------------------------------------------------------
    // 图输入编译器
    // ----------------------------------------------------------------------------
    // 将逻辑输入字段编译为槽位并在每帧从快照求值输出
    class GraphInput
    {
    public:
        // 按模板与物理绑定表校验并编译轴和按键槽位，失败时写入 errors
        bool Compile(const std::set<std::string>& axes,
                     const std::set<std::string>& buttons,
                     std::vector<std::string>& errors,
                     const std::map<std::string, std::string>& physical = {},
                     const std::string& deviceName = {},
                     const std::string& baseTemplate = "xbox",
                     bool custom = false);

        // 根据已编译槽位从 PadSnapshot 采样各字段当前浮点值写入 out
        void Apply(const PadSnapshot& snap, std::map<std::string, float>& out) const;

        size_t Count() const { return m_Slots.size(); }
        const std::vector<FieldSlot>& Slots() const { return m_Slots; }

    private:
        std::vector<FieldSlot> m_Slots;

    };

// ----------------------------------------------------------------------------
// 辅助查询接口
// ----------------------------------------------------------------------------
// 根据 Key_* 字段名查找对应的 GLFW 键盘键码并写入 code
bool FindKeyCode(const std::string& name, int& code);

    // 判断给定字段名是否属于指定模板类型（keyboard 或手柄模板）
    bool FieldFitsTemplate(const std::string& name, const std::string& tmplName);
}
