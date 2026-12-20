// ============================================================================
// File   : Robot-UI/src/runtime/input/InputRuntime.cpp
// Module : Runtime / Input
// Brief  : 实现多管线输入槽位管理、周期帧采样及向 ChannelHub 发布通道数据
// Details:
//   - 提供 Add、Replace、Remove 与 Reset 线程安全接口，维护各管线输入槽位
//   - Tick 拉取 DeviceRegistry 快照并经 GraphInput::Apply 聚合生成 InputFrame
//   - Apply/ApplyFirst 导出管线字段，PublishChannels 向 ChannelHub 发布帧与字段
// ============================================================================
#include "runtime/input/InputRuntime.h"
#include "runtime/bus/ChannelHub.h"
#include <chrono>

// 输入系统运行时实现，负责设备快照采样、管线映射与通道发布
namespace input
{
    // ----------------------------------------------------------------------------
    // 单例与管线槽位配置管理
    // ----------------------------------------------------------------------------
    InputRuntime& InputRuntime::Get()
    {
        static InputRuntime rt;
        return rt;
    }

    // 清空所有管线槽位并重置当前输入帧缓存
    void InputRuntime::Reset()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Entries.clear();
        m_Frame = InputFrame{};
    }

// 向指定管线追加输入槽位，若管线尚不存在则新建条目
void InputRuntime::Add(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        // 配置变更后立即使缓存帧失效，防止下次 Tick 前读取过期数据
        m_Frame.valid = false;
        for (auto& e : m_Entries)
        {
            if (e.name == pipeline)
            {
                e.slots.push_back(Slot{ inputName, src, std::move(gp) });
                return;
            }
        }
        Entry e;
        e.name = pipeline;
        e.slots.push_back(Slot{ inputName, src, std::move(gp) });
        m_Entries.push_back(std::move(e));
    }

    // 按管线名与输入名查找既有槽位，替换其设备源与 GraphInput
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

    // 移除指定输入槽位，若所属管线槽位清空则一并删除该管线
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

    // ----------------------------------------------------------------------------
    // 帧采样与输入映射应用
    // ----------------------------------------------------------------------------
    // 加锁遍历所有管线槽位采样设备快照，生成最新 InputFrame
    void InputRuntime::Tick()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        // 先在局部构建完整 InputFrame 再整体替换，避免生成半成品状态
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
                s.gp.Apply(*snap, one);
                for (const auto& kv : one)
                {
                    // 同一管线或全局 all 映射中若字段名冲突，后置槽位将覆盖前者
                    values[kv.first] = kv.second;
                    frame.all[kv.first] = kv.second;
                }
            }
            if (!values.empty())
                frame.pipelines[e.name] = std::move(values);
        }
        m_Frame = std::move(frame);
    }

    // 查询指定管线在当前有效帧中的输入字段映射并写入 out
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

    // ----------------------------------------------------------------------------
    // ChannelHub 通道发布
    // ----------------------------------------------------------------------------
    // 将指定管线的帧序号、时间戳及输入字段元数据发布到 ChannelHub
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

        std::map<std::string, bool> analog;
        // 遍历槽位 FieldSlot 配置以识别模拟量，仅 Axis 与 Trigger 标记为模拟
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
            // 将含合法点号的字段名转换为斜杠层级路径，否则直接拼接到基路径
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

    // 读取当前有效帧中按字典序首个管线的输入字段映射并写入 out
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
}
