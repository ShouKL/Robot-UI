// ============================================================================
// File   : Robot-UI/src/runtime/comm/ProtocolRuntime.h
// Module : Runtime / Comm
// Brief  : 定义协议运行时字段、动作、绑定状态模型及管理器单例类 Manager
// Details:
//   - 定义 Field、ActionValue、ActionKind 与 Action，描述字段缩放及消息/命令负载
//   - 定义 Binding 结构体，维护插件实例指针、运行态标志、校验错误及待发动作队列
//   - 声明单例 Manager 类，提供架构查询、配置绑定、启停、Tick 调度与动作入队接口
// ============================================================================
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include "plugin/plugin_api.h"

namespace proto { struct Frame; }
namespace hostprofile { struct Profile; }

// 提供协议插件绑定管理、周期遥测采集与动作下发的运行时组件
namespace protocol_runtime
{
    // ----------------------------------------------------------------------------
    // 协议字段与动作定义
    // ----------------------------------------------------------------------------
    // 定义协议消息字段到遥测键的映射关系、数据类型及线性缩放或位提取规则
    struct Field
    {
        std::string id;
        std::string name;
        std::string unit;
        std::string frame;
        std::string message;
        std::string protocolField;
        uint32_t    valueType = RUI_VALUE_F64;
        double      scale = 1.0;
        double      offset = 0.0;
        int         bit = -1;
    };

    // 封装随协议动作发送的字段参数值，支持数值、文本与原始字节流
    struct ActionValue
    {
        std::string name;
        uint32_t    kind = RUI_PROTOCOL_VALUE_NUMBER;
        double      number = 0.0;
        std::string text;
        std::vector<uint8_t> bytes;
    };

    // 区分协议动作下发时调用的消息接口与命令接口
    enum class ActionKind { Message = 0, Command = 1 };

    // 描述可写协议动作的目标命令或消息引用、默认数值及附加字段参数
    struct Action
    {
        std::string id;
        std::string name;
        std::string description;
        ActionKind  kind = ActionKind::Message;
        std::string command;
        std::string message;
        std::string protocolField;
        double      defaultValue = 0.0;
        std::vector<ActionValue> values;
    };

    // ----------------------------------------------------------------------------
    // 运行时绑定状态
    // ----------------------------------------------------------------------------
    // 维护单条路径关联的协议插件实例状态、缓存值与线程安全待发动作队列
    struct Binding
    {
        std::string type;
        std::string path;
        std::string key;
        std::vector<Field> fields;
        std::vector<Action> actions;
        void* instance = nullptr;
        bool running = false;
        bool starting = false;
        std::string error;
        std::vector<std::string> validationErrors;
        mutable std::mutex mutex;
        std::map<std::string, double> values;
        std::map<std::string, std::string> textValues;
        std::deque<std::pair<std::string, double>> pendingActions;
    };

    // ----------------------------------------------------------------------------
    // 协议运行时管理器
    // ----------------------------------------------------------------------------
    // 单例管理所有协议绑定的配置、生命周期启停、周期轮询与动作调度
    class Manager
    {
    public:
        static Manager& Get();

        // 查询指定协议类型的字段与动作架构定义
        bool GetSchema(const std::string& type,
            std::vector<Field>& fields, std::vector<Action>& actions) const;
        // 依据宿主 Profile 为指定路径配置协议绑定对象
        std::shared_ptr<Binding> ConfigureFromProfile(const std::string& type,
            const std::string& path, const std::string& key,
            const hostprofile::Profile& profile);

        // 获取或确保指定路径与协议类型存在对应的绑定对象
        std::shared_ptr<Binding> EnsureBinding(const std::string& type,
            const std::string& path);
        std::shared_ptr<Binding> FindBinding(const std::string& path) const;

        // ----------------------------------------------------------------------------
        // 生命周期与周期调度
        // ----------------------------------------------------------------------------
        // 启动指定路径及协议类型对应的运行时绑定实例
        bool Start(const std::string& type, const std::string& path);
        // 停止指定路径对应的运行时绑定实例
        void Stop(const std::string& path);
        // 批量停止所有匹配指定协议类型的运行时绑定实例
        void StopByType(const std::string& type);
        // 停止管理器内所有活跃的协议绑定实例
        void StopAll();

        // 周期驱动运行中绑定的协议字段读取、遥测刷新与挂起动作发送
        void Tick(float dt);

        // ----------------------------------------------------------------------------
        // 动作入队与内部辅助
        // ----------------------------------------------------------------------------
        // 将可写字段动作与目标值压入绑定队列，等待下次 Tick 线程安全下发
        bool QueueAction(const std::string& path, const std::string& actionId,
            double value);
        bool GetValue(const std::string& path, const std::string& fieldId,
            double& out) const;
        std::map<std::string, double> Values(const std::string& path) const;
        std::map<std::string, std::string> TextValues(const std::string& path) const;
        bool IsRunning(const std::string& path) const;
        bool HasBinding(const std::string& path) const;

    private:
        Manager() = default;
        // 在全局锁保护下拷贝绑定智能指针列表，供 Tick 无锁迭代使用
        std::vector<std::shared_ptr<Binding>> SnapshotBindings() const;
        // 停止单个绑定关联的协议运行时实例
        void StopBinding(Binding& binding);

        mutable std::mutex m_Mutex;
        std::map<std::string, std::shared_ptr<Binding>> m_Bindings;
    };
}
