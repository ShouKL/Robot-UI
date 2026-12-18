#pragma once
// ==========================================================================
// ProtocolRuntime.h — 协议插件运行时的宿主侧绑定
// --------------------------------------------------------------------------
// 宿主保存字段与可写字段定义；插件只提供协议字典、消息字段读取和消息发送。
// 本层把宿主字段值整理为 Logic 可用的数据，并把写值翻译成协议消息。
// 所有插件回调只在 UI 线程调用，其他线程只读快照或投递动作队列。
// ==========================================================================
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include "../plugin/plugin_api.h"

namespace proto { struct Frame; }
namespace hostprofile { struct Profile; }

namespace protocol_runtime
{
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

    struct ActionValue
    {
        std::string name;
        uint32_t    kind = RUI_PROTOCOL_VALUE_NUMBER;
        double      number = 0.0;
        std::string text;
        std::vector<uint8_t> bytes;
    };

    enum class ActionKind { Message = 0, Command = 1 };

    struct Action
    {
        std::string id;
        std::string name;
        std::string description;
        ActionKind  kind = ActionKind::Message;
        std::string command;               // kind == Command: MAV_CMD_* 名称
        std::string message;
        std::string protocolField;
        double      defaultValue = 0.0;
        std::vector<ActionValue> values;   // 固定字段；动作触发时补上目标字段值
    };

    struct Binding
    {
        std::string type;
        std::string path;
        std::string key;
        std::vector<Field> fields;
        std::vector<Action> actions;
        void* instance = nullptr;
        bool running = false;
        std::string error;
        std::vector<std::string> validationErrors;
        mutable std::mutex mutex;
        std::map<std::string, double> values;
        std::map<std::string, std::string> textValues;
        std::deque<std::pair<std::string, double>> pendingActions;
    };

    class Manager
    {
    public:
        static Manager& Get();

        // 兼容旧 provider。当前宿主字段定义只来自 host profile，不再读取插件 schema。
        bool GetSchema(const std::string& type,
            std::vector<Field>& fields, std::vector<Action>& actions) const;
        // 宿主侧字段/可写字段定义：只引用插件字典，并应用宿主侧别名/换算。
        std::shared_ptr<Binding> ConfigureFromProfile(const std::string& type,
            const std::string& path, const std::string& key,
            const hostprofile::Profile& profile);

        std::shared_ptr<Binding> EnsureBinding(const std::string& type,
            const std::string& path);
        std::shared_ptr<Binding> FindBinding(const std::string& path) const;

        bool Start(const std::string& type, const std::string& path);
        void Stop(const std::string& path);
        void StopAll();

        // UI 线程每帧调用：读取字段最新值并执行 Logic/其他线程投递的动作。
        void Tick(float dt);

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
        std::vector<std::shared_ptr<Binding>> SnapshotBindings() const;
        void StopBinding(Binding& binding);

        mutable std::mutex m_Mutex;
        std::map<std::string, std::shared_ptr<Binding>> m_Bindings;
    };
}
