#pragma once
// ==========================================================================
// InputRuntime — 已编译的 linkage 输入表（第 2 步）
// --------------------------------------------------------------------------
// 打开工程时把每条链路的 .input 编译成 GraphInput 存进来；
// 运行期按链路名求值：PadSnapshot → 字段值（唯一的转换点）。
// ==========================================================================
#include "DeviceRegistry.h"
#include "GraphInput.h"
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace channels { class ChannelHub; }

namespace input
{
    // 每帧只求值一次的唯一输入快照。
    struct InputFrame
    {
        uint64_t sequence = 0;
        double   timestamp = 0.0;
        bool     valid = false;
        // pipeline -> field -> value
        std::map<std::string, std::map<std::string, float>> pipelines;
        // 所有字段的并集，兼容旧的 ApplyFirst/单链路消费者
        std::map<std::string, float> all;
    };

    class InputRuntime
    {
    public:
        static InputRuntime& Get();

        void Reset();
        // 一条链路可以挂多份输入（各自一个设备命名空间前缀）
        void Add(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp);

        // 每帧调用一次：设备快照 → 字段值，写入唯一 InputFrame。
        void Tick();
        // 单槽增量更新：只替换/移除某条链路的一份输入，不动其他链路
        bool Replace(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp);
        bool Remove(const std::string& pipeline, const std::string& inputName);
        InputFrame Frame() const { std::lock_guard<std::mutex> lock(m_Mutex); return m_Frame; }
        // 唯一输入发布：values / analog 元数据 / sequence / timestamp
        void PublishChannels(channels::ChannelHub& hub, const std::string& pipeline) const;

        // 从本帧快照读值；没有该链路返回 false
        bool Apply(const std::string& pipeline, std::map<std::string, float>& out);
        // 取所有链路的并集（兼容旧 API）
        bool ApplyFirst(std::map<std::string, float>& out);
        size_t Count() const;

    private:
        struct Slot
        {
            std::string  name;
            PadSource    src;
            GraphInput gp;
        };
        struct Entry
        {
            std::string       name;
            std::vector<Slot> slots;
        };
        mutable std::mutex m_Mutex;
        std::vector<Entry> m_Entries;
        InputFrame m_Frame;
        uint64_t m_NextSequence = 0;
    };
} // namespace input
