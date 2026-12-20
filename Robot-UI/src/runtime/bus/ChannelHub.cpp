// ============================================================================
// File   : Robot-UI/src/runtime/bus/ChannelHub.cpp
// Module : Runtime / Bus
// Brief  : 实现线程安全的通道中心，负责通道声明、发布订阅节流分发与写入控制
// Details:
//   - 实现 ChannelHub::Get() 单例，以互斥锁维护通道映射、目录版本号与快照状态
//   - 实现 Declare()、Publish*() 与 Dispatch()，支持按最小间隔节流与锁外派发
//   - 提供 Write()、EnsureWritableDefault()、WritableValues() 及前缀清理方法
// ============================================================================
#include "runtime/bus/ChannelHub.h"

#include <algorithm>
#include <chrono>
#include <cstring>

// 通道总线命名空间，承载 ChannelHub 发布订阅核心逻辑
namespace channels
{
    // ----------------------------------------------------------------------------
    // 内部时钟与队列常量
    // ----------------------------------------------------------------------------
    namespace
    {
        // 获取稳态单调时钟的纳秒级时间戳
        int64_t NowNs()
        {
            using namespace std::chrono;
            return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        }
        constexpr size_t kEventQueue = 64;
    }

    // ----------------------------------------------------------------------------
    // 单例获取与状态查询
    // ----------------------------------------------------------------------------
    ChannelHub& ChannelHub::Get()
    {
        static ChannelHub hub;
        return hub;
    }

    double ChannelHub::NowMs() const
    {
        using namespace std::chrono;
        return duration_cast<duration<double, std::milli>>(
            steady_clock::now().time_since_epoch()).count();
    }

    uint64_t ChannelHub::Revision() const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Revision;
    }

    // ----------------------------------------------------------------------------
    // 目录事件入队与通道声明
    // ----------------------------------------------------------------------------
    // 为指定订阅 token 构造目录事件并压入待分发队列
    void ChannelHub::EnqueueForToken(int token, CatalogAction action, const ChannelMeta& meta)
    {
        CatalogEvent event;
        event.action = action;
        event.revision = m_Revision;
        event.meta = meta;
        m_CatalogQueue.emplace_back(token, std::move(event));
    }

    // 向所有已注册的目录订阅者广播通道目录变更事件
    void ChannelHub::EnqueueCatalog(CatalogAction action, const ChannelMeta& meta)
    {
        for (const auto& sub : m_CatalogSubs)
            EnqueueForToken(sub.token, action, meta);
    }

    // 注册新通道或比对元信息变更后递增版本号并入队目录事件
    void ChannelHub::Declare(const ChannelMeta& meta)
    {
        if (meta.id.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        auto it = m_Channels.find(meta.id);
        if (it == m_Channels.end())
        {
            Entry entry;
            entry.meta = meta;
            m_Channels.emplace(meta.id, std::move(entry));
            ++m_Revision;
            EnqueueCatalog(CatalogAction::Added, meta);
            return;
        }

        ChannelMeta& current = it->second.meta;
        // 逐项比对枚举映射与元数据字段，仅在实质变化时触发目录更新
        bool enumsChanged = current.enums.size() != meta.enums.size();
        if (!enumsChanged)
        {
            for (size_t i = 0; i < current.enums.size(); ++i)
            {
                if (current.enums[i].value != meta.enums[i].value ||
                    current.enums[i].label != meta.enums[i].label)
                {
                    enumsChanged = true;
                    break;
                }
            }
        }
        const bool changed = current.type != meta.type ||
            current.kind != meta.kind ||
            current.unit != meta.unit ||
            current.description != meta.description ||
            current.nominalHz != meta.nominalHz ||
            current.analog != meta.analog ||
            current.readOnly != meta.readOnly ||
            current.hasRange != meta.hasRange || current.rangeMin != meta.rangeMin ||
            current.rangeMax != meta.rangeMax || current.step != meta.step ||
            current.decimals != meta.decimals || current.trueLabel != meta.trueLabel ||
            current.falseLabel != meta.falseLabel || enumsChanged || current.attributes != meta.attributes;
        current = meta;
        if (changed)
        {
            ++m_Revision;
            EnqueueCatalog(CatalogAction::Updated, meta);
        }
    }

    void ChannelHub::Declare(const std::vector<ChannelMeta>& metas)
    {
        for (const auto& meta : metas)
            Declare(meta);
    }

    // ----------------------------------------------------------------------------
    // 监听器注册与按归属清理
    // ----------------------------------------------------------------------------
    // 注册目录监听器并立即为当前全部通道生成 Snapshot 事件
    int ChannelHub::AddCatalogListener(CatalogListener listener, const std::string& owner)
    {
        if (!listener)
            return 0;
        std::lock_guard<std::mutex> lock(m_Mutex);
        CatalogSub sub;
        sub.token = m_NextToken++;
        sub.owner = owner;
        sub.listener = std::move(listener);
        const int token = sub.token;
        m_CatalogSubs.push_back(std::move(sub));

        // 新订阅者立即收到全量快照事件，确保初始目录视图同步
        for (const auto& kv : m_Channels)
            EnqueueForToken(token, CatalogAction::Snapshot, kv.second.meta);
        return token;
    }

    // 按 token 注销目录监听器并移除其未派发的目录事件
    void ChannelHub::RemoveCatalogListener(int token)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_CatalogSubs.erase(std::remove_if(m_CatalogSubs.begin(), m_CatalogSubs.end(),
            [&](const CatalogSub& sub) { return sub.token == token; }), m_CatalogSubs.end());
        m_CatalogQueue.erase(std::remove_if(m_CatalogQueue.begin(), m_CatalogQueue.end(),
            [&](const std::pair<int, CatalogEvent>& item) { return item.first == token; }),
            m_CatalogQueue.end());
    }

    // 注册带最小节流间隔的数值监听器，并在已有值时立即投递首帧
    int ChannelHub::AddValueListener(const std::string& id, uint32_t minIntervalMs,
        ValueListener listener, const std::string& owner)
    {
        if (id.empty() || !listener)
            return 0;
        std::lock_guard<std::mutex> lock(m_Mutex);
        ValueSub sub;
        sub.token = m_NextToken++;
        sub.id = id;
        sub.owner = owner;
        sub.minIntervalMs = minIntervalMs;
        sub.listener = std::move(listener);
        const int token = sub.token;

        const auto it = m_Channels.find(id);
        // 若通道已有最新快照则立即入队首帧并初始化节流基准时间
        if (it != m_Channels.end() && it->second.hasValue)
        {
            Delivery delivery;
            delivery.token = token;
            delivery.snap = it->second.snap;
            m_ValueQueue.push_back(std::move(delivery));
            sub.hasLast = true;
            sub.last = it->second.snap.data;
            sub.lastSentMs = NowMs();
        }
        m_ValueSubs.push_back(std::move(sub));
        return token;
    }

    // 按 token 注销数值监听器并清理对应待派发消息
    void ChannelHub::RemoveValueListener(int token)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
            [&](const ValueSub& sub) { return sub.token == token; }), m_ValueSubs.end());
        m_ValueQueue.erase(std::remove_if(m_ValueQueue.begin(), m_ValueQueue.end(),
            [&](const Delivery& item) { return item.token == token; }), m_ValueQueue.end());
    }

    // 按 owner 标识批量移除目录与数值监听器及其积压队列
    void ChannelHub::RemoveListenersByOwner(const std::string& owner)
    {
        if (owner.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        std::vector<int> tokens;
        for (const auto& sub : m_CatalogSubs)
            if (sub.owner == owner)
                tokens.push_back(sub.token);
        for (const auto& sub : m_ValueSubs)
            if (sub.owner == owner)
                tokens.push_back(sub.token);
        for (const int token : tokens)
        {
            m_CatalogSubs.erase(std::remove_if(m_CatalogSubs.begin(), m_CatalogSubs.end(),
                [&](const CatalogSub& sub) { return sub.token == token; }), m_CatalogSubs.end());
            m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
                [&](const ValueSub& sub) { return sub.token == token; }), m_ValueSubs.end());
            m_CatalogQueue.erase(std::remove_if(m_CatalogQueue.begin(), m_CatalogQueue.end(),
                [&](const std::pair<int, CatalogEvent>& item) { return item.first == token; }),
                m_CatalogQueue.end());
            m_ValueQueue.erase(std::remove_if(m_ValueQueue.begin(), m_ValueQueue.end(),
                [&](const Delivery& item) { return item.token == token; }), m_ValueQueue.end());
        }
    }

    // ----------------------------------------------------------------------------
    // 订阅需求与快照查询
    // ----------------------------------------------------------------------------
    // 检查指定通道是否存在活跃的数值订阅者
    bool ChannelHub::Wanted(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& sub : m_ValueSubs)
            if (sub.id == id)
                return true;
        return false;
    }

    // 检查是否存在订阅了指定 ID 前缀通道的监听器
    bool ChannelHub::WantedPrefix(const std::string& prefix) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& sub : m_ValueSubs)
            if (sub.id.rfind(prefix, 0) == 0)
                return true;
        return false;
    }

    // 线程安全地拷贝指定通道最近一次发布的快照数据
    bool ChannelHub::Latest(const std::string& id, Snapshot& out) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Channels.find(id);
        if (it == m_Channels.end() || !it->second.hasValue)
            return false;
        out = it->second.snap;
        return true;
    }

    // ----------------------------------------------------------------------------
    // 数据发布与类型快捷接口
    // ----------------------------------------------------------------------------
    // 更新或隐式创建通道快照，并按事件或节流策略入队派发
    void ChannelHub::Publish(const std::string& id, Type type, const std::string& unit,
        const void* data, uint32_t size, bool readOnly, const ChannelMeta& meta)
    {
        if (id.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);

        auto it = m_Channels.find(id);
        // 未预先声明的通道在首次发布时自动建档并广播 Added 事件
        if (it == m_Channels.end())
        {
            Entry entry;
            entry.meta = meta;
            entry.meta.id = id;
            entry.meta.type = type;
            entry.meta.unit = unit;
            entry.meta.readOnly = readOnly;
            it = m_Channels.emplace(id, std::move(entry)).first;
            ++m_Revision;
            EnqueueCatalog(CatalogAction::Added, it->second.meta);
        }
        else
        {
            ChannelMeta& current = it->second.meta;
            current.type = type;
            if (!unit.empty())
                current.unit = unit;
            if (meta.analog)
                current.analog = true;
            current.readOnly = readOnly;
            // 增量合并运行期元数据，仅在扩展属性变化时递增目录版本
            bool attrChanged = false;
            if (!meta.attributes.empty() && current.attributes != meta.attributes)
            {
                current.attributes = meta.attributes;
                attrChanged = true;
            }
            if (meta.kind != Kind::Gauge || type == Type::Event)
                current.kind = (type == Type::Event) ? Kind::Event : meta.kind;
            if (attrChanged)
            {
                ++m_Revision;
                EnqueueCatalog(CatalogAction::Updated, current);
            }
        }

        Entry& entry = it->second;
        Snapshot& snap = entry.snap;
        snap.id = id;
        snap.type = type;
        snap.kind = entry.meta.kind;
        snap.unit = entry.meta.unit;
        snap.description = entry.meta.description;
        snap.nominalHz = entry.meta.nominalHz;
        snap.readOnly = readOnly;
        snap.timestampNs = NowNs();
        ++snap.sequence;
        snap.data.resize(size);
        if (size && data)
            std::memcpy(snap.data.data(), data, size);
        entry.hasValue = true;

        const double now = NowMs();
        // 事件类型跳过去重与节流，保留定长历史队列并向全量订阅者投递
        if (type == Type::Event)
        {
            entry.events.push_back(snap);
            while (entry.events.size() > kEventQueue)
                entry.events.pop_front();
            for (auto& sub : m_ValueSubs)
            {
                if (sub.id != id)
                    continue;
                Delivery delivery;
                delivery.token = sub.token;
                delivery.snap = snap;
                m_ValueQueue.push_back(std::move(delivery));
                sub.hasLast = true;
                sub.last = snap.data;
                sub.lastSentMs = now;
                sub.pending = false;
            }
            return;
        }

        for (auto& sub : m_ValueSubs)
        {
            if (sub.id != id)
                continue;
            // 连续相同字节载荷跳过投递，超频更新则置 pending 待后续补发
            if (sub.hasLast && sub.last == snap.data)
                continue;
            if (sub.minIntervalMs > 0 && now - sub.lastSentMs < (double)sub.minIntervalMs)
            {
                sub.pending = true;
                continue;
            }
            Delivery delivery;
            delivery.token = sub.token;
            delivery.snap = snap;
            m_ValueQueue.push_back(std::move(delivery));
            sub.hasLast = true;
            sub.last = snap.data;
            sub.lastSentMs = now;
            sub.pending = false;
        }
    }

    // ----------------------------------------------------------------------------
    // 类型化只读发布封装
    // ----------------------------------------------------------------------------
    void ChannelHub::PublishF64(const std::string& id, double value,
        const std::string& unit, const ChannelMeta& meta)
    {
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::F64;
        Publish(id, Type::F64, unit, &value, sizeof(value), true, m);
    }

    void ChannelHub::PublishI64(const std::string& id, int64_t value,
        const std::string& unit, const ChannelMeta& meta)
    {
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::I64;
        Publish(id, Type::I64, unit, &value, sizeof(value), true, m);
    }

    void ChannelHub::PublishBool(const std::string& id, bool value, const ChannelMeta& meta)
    {
        const uint8_t v = value ? 1 : 0;
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::Bool;
        Publish(id, Type::Bool, {}, &v, sizeof(v), true, m);
    }

    void ChannelHub::PublishString(const std::string& id, const std::string& value,
        const ChannelMeta& meta)
    {
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::String;
        Publish(id, Type::String, {}, value.data(), (uint32_t)value.size(), true, m);
    }

    void ChannelHub::PublishBytes(const std::string& id, const void* data, uint32_t size,
        const ChannelMeta& meta)
    {
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::Bytes;
        Publish(id, Type::Bytes, {}, data, size, true, m);
    }

    void ChannelHub::PublishEvent(const std::string& id, const std::string& payload,
        const ChannelMeta& meta)
    {
        ChannelMeta m = meta;
        m.id = id;
        m.type = Type::Event;
        m.kind = Kind::Event;
        Publish(id, Type::Event, {}, payload.data(), (uint32_t)payload.size(), true, m);
    }

    // 供插件发布通道数据，自动构造默认只读元数据并返回是否有效
    bool ChannelHub::PublishPlugin(const std::string& id, Type type, const std::string& unit,
        const void* data, uint32_t size, const std::string& owner)
    {
        (void)owner;
        if (id.empty())
            return false;
        ChannelMeta meta;
        meta.id = id;
        meta.type = type;
        meta.kind = (type == Type::Event) ? Kind::Event : Kind::Gauge;
        meta.readOnly = true;
        Publish(id, type, unit, data, size, true, meta);
        return true;
    }

    // ----------------------------------------------------------------------------
    // 异步派发与状态重置
    // ----------------------------------------------------------------------------
    // 冲刷节流挂起状态并无锁回调所有待派发的目录与数值监听器
    void ChannelHub::Dispatch()
    {
        std::vector<std::pair<int, CatalogEvent>> catalog;
        std::vector<Delivery> values;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const double now = NowMs();
            // 先在锁内补齐节流到期且曾被抑制的 pending 最新快照
            for (auto& sub : m_ValueSubs)
            {
                if (!sub.pending)
                    continue;
                const auto it = m_Channels.find(sub.id);
                if (it == m_Channels.end() || !it->second.hasValue)
                {
                    sub.pending = false;
                    continue;
                }
                if (sub.minIntervalMs > 0 && now - sub.lastSentMs < (double)sub.minIntervalMs)
                    continue;
                Delivery delivery;
                delivery.token = sub.token;
                delivery.snap = it->second.snap;
                m_ValueQueue.push_back(std::move(delivery));
                sub.hasLast = true;
                sub.last = it->second.snap.data;
                sub.lastSentMs = now;
                sub.pending = false;
            }
            // 交换队列至局部变量后释放主锁，避免外部回调重入引发死锁
            catalog.swap(m_CatalogQueue);
            values.swap(m_ValueQueue);
        }

        for (const auto& item : catalog)
        {
            const int token = item.first;
            CatalogListener listener;
            {
                // 逐条派发前重新查表获取回调副本，防止并发注销导致悬空调用
                std::lock_guard<std::mutex> lock(m_Mutex);
                for (const auto& sub : m_CatalogSubs)
                {
                    if (sub.token == token)
                    {
                        listener = sub.listener;
                        break;
                    }
                }
            }
            if (listener)
                listener(item.second);
        }

        for (const auto& delivery : values)
        {
            ValueListener listener;
            {
                std::lock_guard<std::mutex> lock(m_Mutex);
                for (const auto& sub : m_ValueSubs)
                {
                    if (sub.token == delivery.token)
                    {
                        listener = sub.listener;
                        break;
                    }
                }
            }
            if (listener)
                listener(delivery.snap);
        }
    }

    // 清空全部通道快照、订阅关系与队列并重置版本号及 token
    void ChannelHub::Clear()
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_Channels.clear();
        m_CatalogSubs.clear();
        m_ValueSubs.clear();
        m_CatalogQueue.clear();
        m_ValueQueue.clear();
        m_Revision = 1;
        m_NextToken = 1;
    }

    // 按 ID 前缀批量移除通道并清理关联数值订阅，同时通知目录删除
    void ChannelHub::RemovePrefix(const std::string& prefix)
    {
        if (prefix.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (auto it = m_Channels.begin(); it != m_Channels.end();)
        {
            if (it->first.rfind(prefix, 0) == 0)
            {
                ++m_Revision;
                EnqueueCatalog(CatalogAction::Removed, it->second.meta);
                const std::string id = it->first;
                // 在安全迭代擦除通道映射前先移除对应通道的数值订阅者
                m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
                    [&](const ValueSub& sub) { return sub.id == id; }), m_ValueSubs.end());
                it = m_Channels.erase(it);
            }
            else
                ++it;
        }
    }

    // ----------------------------------------------------------------------------
    // 前缀对齐与可写通道操作
    // ----------------------------------------------------------------------------
    // 移除指定前缀下不在保留集合中的通道及其值订阅并递增目录版本
    void ChannelHub::ReconcilePrefix(const std::string& prefix, const std::set<std::string>& keep)
    {
        if (prefix.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (auto it = m_Channels.begin(); it != m_Channels.end();)
        {
            if (it->first.rfind(prefix, 0) == 0 && !keep.count(it->first))
            {
                ++m_Revision;
                EnqueueCatalog(CatalogAction::Removed, it->second.meta);
                const std::string id = it->first;
                m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
                    [&](const ValueSub& sub) { return sub.id == id; }), m_ValueSubs.end());
                it = m_Channels.erase(it);
            }
            else
                ++it;
        }
    }

    // 校验类型、枚举与范围约束后将外部写入值发布到可写通道
    bool ChannelHub::Write(const std::string& id, Type type, const void* data, uint32_t size,
        std::string* error)
    {
        ChannelMeta meta;
        // 拷贝元数据后提前释放锁，防止后续调用 Publish 时重入死锁
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const auto it = m_Channels.find(id);
            if (it == m_Channels.end())
            {
                if (error) *error = "unknown channel";
                return false;
            }
            if (it->second.meta.readOnly)
            {
                if (error) *error = "channel is read-only";
                return false;
            }
            meta = it->second.meta;
        }

        auto decode = [&](double& out) -> bool
        {
            if (!data)
                return false;
            if (type == Type::F64 && size >= sizeof(double))
            {
                std::memcpy(&out, data, sizeof(double));
                return true;
            }
            if (type == Type::I64 && size >= sizeof(int64_t))
            {
                int64_t v = 0;
                std::memcpy(&v, data, sizeof(v));
                out = (double)v;
                return true;
            }
            if (type == Type::Bool && size >= 1)
            {
                out = (*(const uint8_t*)data) ? 1.0 : 0.0;
                return true;
            }
            return false;
        };

        double numeric = 0.0;
        bool numericOk = false;
        // 字符串写入按首个空字符截断，并按枚举标签匹配对应数值
        if (type == Type::String && data && size > 0)
        {
            std::string text((const char*)data, size);
            const size_t z = text.find('\0');
            if (z != std::string::npos) text.resize(z);
            for (const auto& e : meta.enums)
            {
                if (e.label == text)
                {
                    numeric = (double)e.value;
                    numericOk = true;
                    break;
                }
            }
            if (!numericOk)
            {
                if (error) *error = "invalid enum label";
                return false;
            }
        }
        else if (!decode(numeric))
        {
            if (error) *error = "invalid value type";
            return false;
        }
        else
        {
            numericOk = true;
        }

        if (numericOk && !meta.enums.empty())
        {
            bool found = false;
            for (const auto& e : meta.enums)
                if ((double)e.value == numeric) { found = true; break; }
            if (!found)
            {
                if (error) *error = "enum value not in range";
                return false;
            }
        }
        if (numericOk && meta.hasRange &&
            (numeric < meta.rangeMin || numeric > meta.rangeMax))
        {
            if (error) *error = "value out of range";
            return false;
        }

        if (meta.type == Type::Bool)
        {
            const uint8_t v = numericOk && numeric != 0.0 ? 1 : 0;
            Publish(id, Type::Bool, {}, &v, sizeof(v), false, {});
        }
        else if (meta.type == Type::I64)
        {
            const int64_t v = (int64_t)numeric;
            Publish(id, Type::I64, {}, &v, sizeof(v), false, {});
        }
        else
        {
            const double v = numeric;
            Publish(id, Type::F64, {}, &v, sizeof(v), false, {});
        }
        return true;
    }

    // 为尚无值的可写通道写入默认值并向匹配的值订阅者直接投递
    void ChannelHub::EnsureWritableDefault(const std::string& id, double value)
    {
        if (id.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);
        auto it = m_Channels.find(id);
        if (it == m_Channels.end() || it->second.meta.readOnly || it->second.hasValue)
            return;
        Entry& entry = it->second;
        Snapshot& snap = entry.snap;
        snap.id = id;
        snap.type = entry.meta.type;
        snap.kind = entry.meta.kind;
        snap.unit = entry.meta.unit;
        snap.description = entry.meta.description;
        snap.nominalHz = entry.meta.nominalHz;
        snap.readOnly = false;
        snap.timestampNs = NowNs();
        ++snap.sequence;
        if (entry.meta.type == Type::Bool)
        {
            const uint8_t v = (value != 0.0) ? 1 : 0;
            snap.data.assign(&v, &v + sizeof(v));
        }
        else if (entry.meta.type == Type::I64)
        {
            const int64_t v = (int64_t)value;
            snap.data.resize(sizeof(v));
            std::memcpy(snap.data.data(), &v, sizeof(v));
        }
        else
        {
            snap.type = Type::F64;
            snap.data.resize(sizeof(value));
            std::memcpy(snap.data.data(), &value, sizeof(value));
        }
        entry.hasValue = true;
        const double now = NowMs();
        // 直接入队初始快照并刷新订阅者的去重缓存与发送时间戳
        for (auto& sub : m_ValueSubs)
        {
            if (sub.id != id)
                continue;
            Delivery delivery;
            delivery.token = sub.token;
            delivery.snap = snap;
            m_ValueQueue.push_back(std::move(delivery));
            sub.hasLast = true;
            sub.last = snap.data;
            sub.lastSentMs = now;
            sub.pending = false;
        }
    }

    // 收集所有已赋值的可写数值通道快照并统一转换为 double 映射
    std::map<std::string, double> ChannelHub::WritableValues() const
    {
        std::map<std::string, double> out;
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& kv : m_Channels)
        {
            const Entry& e = kv.second;
            if (e.meta.readOnly || !e.hasValue)
                continue;
            double v = 0.0;
            if (e.snap.type == Type::F64 && e.snap.data.size() >= sizeof(double))
                std::memcpy(&v, e.snap.data.data(), sizeof(double));
            else if (e.snap.type == Type::I64 && e.snap.data.size() >= sizeof(int64_t))
            {
                int64_t i = 0;
                std::memcpy(&i, e.snap.data.data(), sizeof(i));
                v = (double)i;
            }
            else if (e.snap.type == Type::Bool && !e.snap.data.empty())
                v = e.snap.data[0] ? 1.0 : 0.0;
            else
                continue;
            out[kv.first] = v;
        }
        return out;
    }
}
