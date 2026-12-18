// ==========================================================================
// InputRuntime.cpp
// ==========================================================================
#include "InputRuntime.h"
#include "ChannelHub.h"
#include <chrono>

namespace input
{
    InputRuntime& InputRuntime::Get()
    {
        static InputRuntime rt;
        return rt;
    }

    void InputRuntime::Reset()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Entries.clear();
        m_Frame = InputFrame{};
    }


void InputRuntime::Add(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Frame.valid = false;
        for (auto& e : m_Entries)
        {
            if (e.name == pipeline)
            {
                e.slots.push_back(Slot{ inputName, src, std::move(gp) });   // 同一条链路追加一份输入
                return;
            }
        }
        Entry e;
        e.name = pipeline;
        e.slots.push_back(Slot{ inputName, src, std::move(gp) });
        m_Entries.push_back(std::move(e));
    }

    bool InputRuntime::Replace(const std::string& pipeline, const std::string& inputName,
        const PadSource& src, GraphInput gp)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (auto& e : m_Entries)
        {
            if (e.name != pipeline) continue;
            for (auto& s : e.slots)
            {
                if (s.name != inputName) continue;
                s.src = src;
                s.gp = std::move(gp);
                m_Frame.valid = false;
                return true;
            }
        }
        return false;
    }

    bool InputRuntime::Remove(const std::string& pipeline, const std::string& inputName)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (auto it = m_Entries.begin(); it != m_Entries.end(); ++it)
        {
            if (it->name != pipeline) continue;
            for (auto sit = it->slots.begin(); sit != it->slots.end(); ++sit)
            {
                if (sit->name != inputName) continue;
                it->slots.erase(sit);
                m_Frame.valid = false;
                if (it->slots.empty())
                    m_Entries.erase(it);
                return true;
            }
        }
        return false;
    }

    void InputRuntime::Tick()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        InputFrame frame;
        frame.sequence = ++m_NextSequence;
        frame.timestamp = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        frame.valid = true;
        for (const auto& e : m_Entries)
        {
            std::map<std::string, float> values;
            for (const auto& s : e.slots)
            {
                auto snap = DeviceRegistry::Get().Latest(s.src);
                if (!snap)
                    continue;
                std::map<std::string, float> one;
                s.gp.Apply(*snap, one);          // 每槽位各产一份（Apply 会清空入参）
                for (const auto& kv : one)
                {
                    values[kv.first] = kv.second;
                    frame.all[kv.first] = kv.second;
                }
            }
            if (!values.empty())
                frame.pipelines[e.name] = std::move(values);
        }
        m_Frame = std::move(frame);
    }

    bool InputRuntime::Apply(const std::string& pipeline, std::map<std::string, float>& out)
    {
        out.clear();
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_Frame.valid)
            return false;
        const auto it = m_Frame.pipelines.find(pipeline);
        if (it == m_Frame.pipelines.end() || it->second.empty())
            return false;
        out = it->second;
        return true;
    }

    void InputRuntime::PublishChannels(channels::ChannelHub& hub, const std::string& pipeline) const
    {
        if (pipeline.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_Frame.valid)
            return;

        const std::string base = pipeline + "/input/";
        hub.PublishI64(base + "frame/sequence", (int64_t)m_Frame.sequence, "",
            { channels::Kind::Counter, "输入帧序号（累计）", 0.0f });
        hub.PublishF64(base + "frame/timestamp", m_Frame.timestamp, "s",
            { channels::Kind::Gauge, "输入帧时间戳", 0.0f });

        const auto it = m_Frame.pipelines.find(pipeline);
        if (it == m_Frame.pipelines.end())
            return;

        // 字段 -> 是否模拟量（属性，不再单独发通道）
        std::map<std::string, bool> analog;
        for (const auto& entry : m_Entries)
        {
            if (entry.name != pipeline)
                continue;
            for (const auto& slot : entry.slots)
                for (const auto& field : slot.gp.Slots())
                    analog[field.field] = field.kind == FieldSlot::Kind::Axis ||
                        field.kind == FieldSlot::Kind::Trigger;
        }

        for (const auto& kv : it->second)
        {
            const std::string& key = kv.first;
            const size_t dot = key.find('.');
            std::string id;
            if (dot != std::string::npos && dot > 0 && dot + 1 < key.size())
                id = base + key.substr(0, dot) + "/" + key.substr(dot + 1);
            else
                id = base + key;

            channels::ChannelMeta meta;
            meta.kind = channels::Kind::Gauge;
            meta.description = "输入字段";
            const auto a = analog.find(key);
            meta.analog = (a != analog.end()) && a->second;
            hub.PublishF64(id, (double)kv.second, "", meta);
        }
    }

    bool InputRuntime::ApplyFirst(std::map<std::string, float>& out)    {
        out.clear();
        std::lock_guard<std::mutex> lock(m_Mutex);
        if (!m_Frame.valid || m_Frame.pipelines.empty())
            return false;
        out = m_Frame.pipelines.begin()->second;
        return !out.empty();
    }


    size_t InputRuntime::Count() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Entries.size();
    }
} // namespace input
