// ============================================================================
// File   : Robot-UI/src/runtime/bus/ChannelHub.h
// Module : Runtime / Bus
// Brief  : 定义数据总线通道元信息、快照结构及发布订阅中心 ChannelHub 接口
// Details:
//   - 定义 Type/Kind/CatalogAction 枚举、继承 ValueSpec 的 ChannelMeta 与 Snapshot
//   - 声明 ChannelHub 类，提供通道声明、目录/值监听、多类型发布、可写读写与 Dispatch()
//   - 定义 Entry、CatalogSub、ValueSub 内部结构与 ProtocolChannelPath() 辅助函数
// ============================================================================
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include "model/ValueSpec.h"
#include <map>
#include <set>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// 提供进程内线程安全的通道注册、元数据管理与节流发布订阅总线
namespace channels
{
    // 将点号分隔的通道标识转换为斜杠分隔的协议路径
    inline std::string ProtocolChannelPath(const std::string& id)
    {
        std::string out = id;
        for (char& c : out)
            if (c == '.')
                c = '/';
        return out;
    }

    // ----------------------------------------------------------------------------
    // 通道类型与元数据定义
    // ----------------------------------------------------------------------------
    // 定义通道载荷支持的基础数据类型与离散事件类型
    enum class Type
    {
        F64 = 0,
        I64 = 1,
        Bool = 2,
        String = 3,
        Bytes = 4,
        Event = 5
    };

    // 区分瞬时量、累计计数与离散事件三种通道语义类别
    enum class Kind
    {
        Gauge = 0,
        Counter = 1,
        Event = 2
    };

    // 描述通道标识、类型、采样率、只读属性及扩展键值对元数据
    struct ChannelMeta : value::ValueSpec
    {
        std::string id;
        std::string description;
        Type        type = Type::F64;
        Kind        kind = Kind::Gauge;
        float       nominalHz = 0.0f;
        bool        analog = false;
        bool        readOnly = true;
        std::map<std::string, std::string> attributes;

        ChannelMeta() = default;
        ChannelMeta(Kind k, std::string desc, float hz = 0.0f)
            : description(std::move(desc)), kind(k), nominalHz(hz) {}
    };

    // 封装单次通道采样的序号、纳秒时间戳与二进制载荷快照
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

    // 表示通道目录变更通知的快照与增删改动作类型
    enum class CatalogAction
    {
        Snapshot = 0,
        Added = 1,
        Removed = 2,
        Updated = 3
    };

    // 携带全局修订号与通道元数据的目录变更事件
    struct CatalogEvent
    {
        CatalogAction action = CatalogAction::Added;
        uint64_t      revision = 0;
        ChannelMeta   meta;
    };

    // ----------------------------------------------------------------------------
    // 通道中枢类声明
    // ----------------------------------------------------------------------------
    // 单例通道总线，管理通道元数据目录、快照缓存与异步事件派发
    class ChannelHub
    {
    public:
        using CatalogListener = std::function<void(const CatalogEvent&)>;
        using ValueListener = std::function<void(const Snapshot&)>;

        static ChannelHub& Get();

        // ----------------------------------------------------------------------------
        // 目录声明与监听器管理
        // ----------------------------------------------------------------------------
        // 声明或批量注册通道元数据并在变化时触发目录变更事件
        void Declare(const ChannelMeta& meta);
        void Declare(const std::vector<ChannelMeta>& metas);
        uint64_t Revision() const;

        // 按归属标识注册目录监听器并返回用于注销的订阅令牌
        int  AddCatalogListener(CatalogListener listener, const std::string& owner);
        void RemoveCatalogListener(int token);

        // 按最小发送间隔订阅指定通道值更新并返回订阅令牌
        int  AddValueListener(const std::string& id, uint32_t minIntervalMs,
            ValueListener listener, const std::string& owner);
        void RemoveValueListener(int token);
        void RemoveListenersByOwner(const std::string& owner);

        // ----------------------------------------------------------------------------
        // 订阅查询与数据发布
        // ----------------------------------------------------------------------------
        // 判断指定通道或前缀下当前是否存在活跃的值订阅者
        bool Wanted(const std::string& id) const;
        bool WantedPrefix(const std::string& prefix) const;
        bool Latest(const std::string& id, Snapshot& out) const;

        // ----------------------------------------------------------------------------
        // 类型化发布与可写通道操作
        // ----------------------------------------------------------------------------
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
        // 校验枚举与范围约束后向可写通道发布外部控制值
        bool Write(const std::string& id, Type type, const void* data, uint32_t size,
            std::string* error = nullptr);
        std::map<std::string, double> WritableValues() const;
        // 仅当可写通道尚无值时填充默认值并通知现有订阅者
        void EnsureWritableDefault(const std::string& id, double value);
        // 以指定插件归属身份向通道发布任意类型的载荷数据
        bool PublishPlugin(const std::string& id, Type type, const std::string& unit,
            const void* data, uint32_t size, const std::string& owner);

        // ----------------------------------------------------------------------------
        // 事件派发与生命周期清理
        // ----------------------------------------------------------------------------
        // 将待投递的目录与值快照队列派发给对应的订阅回调
        void Dispatch();

        void Clear();
        void RemovePrefix(const std::string& prefix);
        // 清理指定前缀下不在保留集合中的通道及其关联订阅
        void ReconcilePrefix(const std::string& prefix, const std::set<std::string>& keep);

    private:

        // ----------------------------------------------------------------------------
        // 内部存储与订阅状态
        // ----------------------------------------------------------------------------
        // 聚合单个通道的元数据、最新值快照及待消费事件队列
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
        // 维护值订阅者的节流间隔、上次载荷缓存与挂起状态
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

        // 线程安全地更新通道快照并按节流间隔入队待派发事件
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
}
