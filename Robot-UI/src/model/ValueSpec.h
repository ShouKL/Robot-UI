#pragma once
// ==========================================================================
// ValueSpec.h — 协议字段与通道共用的类型属性
// --------------------------------------------------------------------------
// 一份定义，协议模型（proto::FieldRow）和运行期通道（channels::ChannelMeta）
// 都直接继承它；插件 ABI 在边界处转换成扁平 C 结构，不再重复定义语义。
// ==========================================================================
#include <string>
#include <vector>

namespace value
{
    struct EnumOption
    {
        int         value = 0;
        std::string label;
    };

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
} // namespace value
