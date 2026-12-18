#pragma once
// ==========================================================================
// GraphInput — 一条 linkage 的"手柄映射编译器"
// --------------------------------------------------------------------------
// 职责单一：把 .input 里声明的【字段名】（LT/RT/LSX/A/UP ...）编译成
// 物理控件槽位，运行期按槽位把 PadSnapshot 转成字段值。
//
//   PadSnapshot（硬件原始，归一化） ──Apply()──▶ map<字段名, 值>
//
// 语义（全项目唯一口径）：
//   · 按钮      0 / 1
//   · 摇杆      -1..1（已含死区）
//   · 扳机      0..1（松开 = 0）
// 字段缺映射会在 Compile 阶段报错，而不是运行期悄悄给 0。
// ==========================================================================
#include "DeviceRegistry.h"
#include <map>
#include <set>
#include <string>
#include <vector>

namespace input
{
    // 摇杆死区（原来 Input.h 里的 k_VisualDeadzone 一直没被使用，这里统一生效）
    inline constexpr float kStickDeadzone = 0.15f;

    struct FieldSlot
    {
        enum class Kind { Button, Axis, Trigger, Key } kind = Kind::Button;
        std::string field;          // 图里的字段名
        uint32_t    mask = 0;       // Kind::Button 用（XInput 位）
        int         axis = 0;       // Axis/Trigger 用：0=lx 1=ly 2=rx 3=ry 4=lt 5=rt
        int         key = 0;        // Kind::Key 用：GLFW 键码（键盘输入）
    };

    class GraphInput
    {
    public:
        // axes/buttons 来自 .input（图的字段名，可自定义）；
        // physical: 字段名 → 物理控件名（重映射，可省略 = 与字段名同名）
        // deviceName：输入的命名空间前缀（"XBOX.字段"）。空 = 不加前缀（兼容旧测试）。
        bool Compile(const std::set<std::string>& axes,
                     const std::set<std::string>& buttons,
                     std::vector<std::string>& errors,
                     const std::map<std::string, std::string>& physical = {},
                     const std::string& deviceName = {},
                     const std::string& baseTemplate = "xbox",
                     bool custom = false);

        // 按槽位求值；out 的 key 就是字段名
        void Apply(const PadSnapshot& snap, std::map<std::string, float>& out) const;

        size_t Count() const { return m_Slots.size(); }
        const std::vector<FieldSlot>& Slots() const { return m_Slots; }

    private:
        std::vector<FieldSlot> m_Slots;

    };

    // 键盘物理名（Key_A …）→ GLFW 键码；找不到返回 false
bool FindKeyCode(const std::string& name, int& code);

    // 字段名是否属于某个模板（"xbox" / "keyboard"）；未知字段返回 false
    bool FieldFitsTemplate(const std::string& name, const std::string& tmplName);
} // namespace input
