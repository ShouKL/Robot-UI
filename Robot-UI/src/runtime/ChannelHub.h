#pragma once
// ==========================================================================
// ChannelHub.h — 宿主数据面：Catalog 推送 + 值订阅（变化 + 最小间隔）
// --------------------------------------------------------------------------
// · Catalog：通道元数据在“可能存在”时就 Declare；新增/删除/元数据变化时
//   向目录监听者推送一次事件（同一 UI tick 内合并）。
// · 值：只有显式订阅的 id 才会保存并回调；数值变化且超过最小间隔才发送。
// · 所有回调在 Dispatch() 中执行（UI 线程），生产者线程不直接进插件。
// ==========================================================================
#include <cstdint>
#include <deque>
#include <functional>
#include "../model/ValueSpec.h"
#include <map>
#include <set>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace channels
{
    enum class Type
    {
        F64 = 0,
        I64 = 1,
        Bool = 2,
        String = 3,
        Bytes = 4,
        Event = 5
    };

    enum class Kind
    {
        Gauge = 0,
        Counter = 1,
        Event = 2
    };

    struct ChannelMeta : value::ValueSpec
    {
        std::string id;
        std::string description;
        Type        type = Type::F64;
        Kind        kind = Kind::Gauge;
        float       nominalHz = 0.0f;
        bool        analog = false;
        bool        readOnly = true;
        std::map<std::string, std::string> attributes;   // 静态属性（size/command/...）

        ChannelMeta() = default;
        ChannelMeta(Kind k, std::string desc, float hz = 0.0f)
            : description(std::move(desc)), kind(k), nominalHz(hz) {}
    };

    struct Snapshot
    {
        std::string          id;
        Type                 type = Type::F64;
        Kind                 kind = Kind::Gauge;
        std::string          unit;
        std::string          description;
        float                nominalHz = 0.0f;
        uint64_t             sequence = 0;
        int64_t              timestampNs = 0;
        std::vector<uint8_t> data;
        bool                 readOnly = true;
    };

    enum class CatalogAction
    {
        Snapshot = 0,
        Added = 1,
        Removed = 2,
        Updated = 3
    };

    struct CatalogEvent
    {
        CatalogAction action = CatalogAction::Added;
        uint64_t      revision = 0;
        ChannelMeta   meta;
    };

    class ChannelHub
    {
    public:
        using CatalogListener = std::function<void(const CatalogEvent&)>;
        using ValueListener = std::function<void(const Snapshot&)>;

        static ChannelHub& Get();

        // ---- Catalog ----
        void Declare(const ChannelMeta& meta);
        void Declare(const std::vector<ChannelMeta>& metas);
        uint64_t Revision() const;

        // ---- 目录监听（推送）----
        int  AddCatalogListener(CatalogListener listener, const std::string& owner);
        void RemoveCatalogListener(int token);

        // ---- 值订阅（单 id；变化 + 最小间隔）----
        int  AddValueListener(const std::string& id, uint32_t minIntervalMs,
            ValueListener listener, const std::string& owner);
        void RemoveValueListener(int token);
        void RemoveListenersByOwner(const std::string& owner);

        bool Wanted(const std::string& id) const;
        bool WantedPrefix(const std::string& prefix) const;
        // 读取最新快照（ChannelHub 即唯一运行状态）
        bool Latest(const std::string& id, Snapshot& out) const;

        // ---- 发布（未被订阅时只维护 Catalog，不存值）----
        void PublishF64(const std::string& id, double value,
            const std::string& unit = {}, const ChannelMeta& meta = {});
        void PublishI64(const std::string& id, int64_t value,
            const std::string& unit = {}, const ChannelMeta& meta = {});
        void PublishBool(const std::string& id, bool value,
            const ChannelMeta& meta = {});
        void PublishString(const std::string& id, const std::string& value,
            const ChannelMeta& meta = {});
        void PublishBytes(const std::string& id, const void* data, uint32_t size,
            const ChannelMeta& meta = {});
        void PublishEvent(const std::string& id, const std::string& payload,
            const ChannelMeta& meta = {});
        // ---- 可写通道：插件/数据流写入，保持到下一次写入 ----
        bool Write(const std::string& id, Type type, const void* data, uint32_t size,
            std::string* error = nullptr);
        // 所有可写通道的当前值（id -> double），用于编码/图注入
        std::map<std::string, double> WritableValues() const;
        // 仅在尚未写入时设置初值（项目重新声明不覆盖插件值）
        void EnsureWritableDefault(const std::string& id, double value);
        bool PublishPlugin(const std::string& id, Type type, const std::string& unit,
            const void* data, uint32_t size, const std::string& owner);

        // ---- UI 线程每帧调用：派发回调 ----
        void Dispatch();

        // ---- 生命周期 ----
        void Clear();
        void RemovePrefix(const std::string& prefix);
        // 只保留 prefix 下 keep 中的通道，其余删除并推 Removed
        void ReconcilePrefix(const std::string& prefix, const std::set<std::string>& keep);

    private:
        struct Entry
        {
            ChannelMeta          meta;
            Snapshot             snap;
            bool                 hasValue = false;
            std::deque<Snapshot> events;
        };
        struct CatalogSub
        {
            int             token = 0;
            std::string     owner;
            CatalogListener listener;
        };
        struct ValueSub
        {
            int            token = 0;
            std::string    id;
            std::string    owner;
            uint32_t       minIntervalMs = 0;
            ValueListener  listener;
            bool           hasLast = false;
            std::vector<uint8_t> last;
            double         lastSentMs = 0.0;
            bool           pending = false;
        };
        struct Delivery
        {
            int      token = 0;
            Snapshot snap;
        };

        void Publish(const std::string& id, Type type, const std::string& unit,
            const void* data, uint32_t size, bool readOnly,
            const ChannelMeta& meta);
        void EnqueueCatalog(CatalogAction action, const ChannelMeta& meta);
        void EnqueueForToken(int token, CatalogAction action, const ChannelMeta& meta);
        double NowMs() const;

        mutable std::mutex m_Mutex;
        std::map<std::string, Entry> m_Channels;
        std::vector<CatalogSub>      m_CatalogSubs;
        std::vector<ValueSub>        m_ValueSubs;
        std::vector<std::pair<int, CatalogEvent>> m_CatalogQueue;
        std::vector<Delivery>        m_ValueQueue;
        uint64_t                     m_Revision = 1;
        int                          m_NextToken = 1;
    };
} // namespace channels
