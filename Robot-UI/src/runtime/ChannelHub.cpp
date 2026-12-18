// ==========================================================================
// ChannelHub.cpp — Catalog 推送 + 值订阅（变化 + 最小间隔）
// ==========================================================================
#include "ChannelHub.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace channels
{
    namespace
    {
        int64_t NowNs()
        {
            using namespace std::chrono;
            return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
        }
        constexpr size_t kEventQueue = 64;
    }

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

    void ChannelHub::EnqueueForToken(int token, CatalogAction action, const ChannelMeta& meta)
    {
        CatalogEvent event;
        event.action = action;
        event.revision = m_Revision;
        event.meta = meta;
        m_CatalogQueue.emplace_back(token, std::move(event));
    }

    void ChannelHub::EnqueueCatalog(CatalogAction action, const ChannelMeta& meta)
    {
        for (const auto& sub : m_CatalogSubs)
            EnqueueForToken(sub.token, action, meta);
    }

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
            current.falseLabel != meta.falseLabel || current.enums.size() != meta.enums.size() || current.attributes != meta.attributes;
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

        // 首次订阅：把当前 Catalog 作为快照事件逐条推送
        for (const auto& kv : m_Channels)
            EnqueueForToken(token, CatalogAction::Snapshot, kv.second.meta);
        return token;
    }

    void ChannelHub::RemoveCatalogListener(int token)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_CatalogSubs.erase(std::remove_if(m_CatalogSubs.begin(), m_CatalogSubs.end(),
            [&](const CatalogSub& sub) { return sub.token == token; }), m_CatalogSubs.end());
        m_CatalogQueue.erase(std::remove_if(m_CatalogQueue.begin(), m_CatalogQueue.end(),
            [&](const std::pair<int, CatalogEvent>& item) { return item.first == token; }),
            m_CatalogQueue.end());
    }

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

        // 订阅成功立即补一次当前值
        const auto it = m_Channels.find(id);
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

    void ChannelHub::RemoveValueListener(int token)
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
            [&](const ValueSub& sub) { return sub.token == token; }), m_ValueSubs.end());
        m_ValueQueue.erase(std::remove_if(m_ValueQueue.begin(), m_ValueQueue.end(),
            [&](const Delivery& item) { return item.token == token; }), m_ValueQueue.end());
    }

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

    bool ChannelHub::Wanted(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& sub : m_ValueSubs)
            if (sub.id == id)
                return true;
        return false;
    }

    bool ChannelHub::WantedPrefix(const std::string& prefix) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        for (const auto& sub : m_ValueSubs)
            if (sub.id.rfind(prefix, 0) == 0)
                return true;
        return false;
    }

    bool ChannelHub::Latest(const std::string& id, Snapshot& out) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Channels.find(id);
        if (it == m_Channels.end() || !it->second.hasValue)
            return false;
        out = it->second.snap;
        return true;
    }

    void ChannelHub::Publish(const std::string& id, Type type, const std::string& unit,
        const void* data, uint32_t size, bool readOnly, const ChannelMeta& meta)
    {
        if (id.empty())
            return;
        std::lock_guard<std::mutex> lock(m_Mutex);

        auto it = m_Channels.find(id);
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
            current.analog = meta.analog;
            current.readOnly = readOnly;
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

        // ChannelHub 始终保留最新值；订阅只决定是否入队分发。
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

    void ChannelHub::Dispatch()
    {
        std::vector<std::pair<int, CatalogEvent>> catalog;
        std::vector<Delivery> values;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const double now = NowMs();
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
            catalog.swap(m_CatalogQueue);
            values.swap(m_ValueQueue);
        }

        for (const auto& item : catalog)
        {
            const int token = item.first;
            CatalogListener listener;
            {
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
                m_ValueSubs.erase(std::remove_if(m_ValueSubs.begin(), m_ValueSubs.end(),
                    [&](const ValueSub& sub) { return sub.id == id; }), m_ValueSubs.end());
                it = m_Channels.erase(it);
            }
            else
                ++it;
        }
    }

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

    bool ChannelHub::Write(const std::string& id, Type type, const void* data, uint32_t size,
        std::string* error)
    {
        ChannelMeta meta;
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

    void ChannelHub::EnsureWritableDefault(const std::string& id, double value)
    {
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const auto it = m_Channels.find(id);
            if (it == m_Channels.end() || it->second.meta.readOnly || it->second.hasValue)
                return;
        }
        Publish(id, Type::F64, {}, &value, (uint32_t)sizeof(double), false, {});
    }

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
} // namespace channels
