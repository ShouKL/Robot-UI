// ============================================================================
// File   : Robot-UI/src/model/ValueSpec.h
// Module : Model / Value
// Brief  : 定义 value 命名空间下的数值范围与枚举约束结构体
// Details:
//   - value::EnumOption 存储整型枚举值与对应显示标签
//   - value::ValueSpec 描述单位、范围、步长、小数位及布尔与枚举标签
// ============================================================================
#pragma once

#include <string>
#include <vector>

// ----------------------------------------------------------------------------
// 数值规格与约束描述
// ----------------------------------------------------------------------------
// 定义通用参数展示、范围校验与枚举映射的数据规格模型
namespace value
{
    // 描述单个整型枚举值与其对应的界面显示标签
    struct EnumOption
    {
        int         value = 0;
        std::string label;
    };

    // 描述参数的单位、数值范围、步长精度及布尔或枚举展示文本
    struct ValueSpec
    {
        std::string unit;
        bool        hasRange = false;
        double      rangeMin = 0.0;
        double      rangeMax = 0.0;
        double      step = 0.0;
        int         decimals = 3;
        std::vector<EnumOption> enums;
        std::string trueLabel;
        std::string falseLabel;
    };
}
