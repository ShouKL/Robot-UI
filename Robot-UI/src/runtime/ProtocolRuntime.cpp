// ==========================================================================
// ProtocolRuntime.cpp — 协议插件运行时绑定实现
// ==========================================================================
#include "ProtocolRuntime.h"
#include "../plugin/PluginManager.h"
#include "../model/Protocol.h"
#include "TelemetryStore.h"
#include "Walnut/Core/Log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

namespace protocol_runtime
{
    namespace
    {
        std::string CopyText(const char* text)
        {
            return text ? std::string(text) : std::string();
        }

        std::string PathKey(const std::string& path)
        {
            if (path.empty())
                return {};
            return std::filesystem::u8path(path).stem().string();
        }

        const RuiProtocolMessageDesc* FindMessage(PluginManager* plugins,
            const std::string& type, const std::string& name)
        {
            if (!plugins || name.empty())
                return nullptr;
            const uint32_t count = plugins->ProtocolMessageCount(type);
            for (uint32_t i = 0; i < count; ++i)
            {
                const RuiProtocolMessageDesc* desc = plugins->ProtocolMessageAt(type, i);
                if (desc && desc->name && name == desc->name)
                    return desc;
            }
            return nullptr;
        }

        const RuiProtocolMessageFieldDesc* FindMessageField(
            const RuiProtocolMessageDesc* message, const std::string& name)
        {
            if (!message || !message->fields || name.empty())
                return nullptr;
            for (uint32_t i = 0; i < message->field_count; ++i)
                if (message->fields[i].name && name == message->fields[i].name)
                    return &message->fields[i];
            return nullptr;
        }

        const RuiProtocolCommandDesc* FindCommand(PluginManager* plugins,
            const std::string& type, const std::string& name)
        {
            if (!plugins || name.empty())
                return nullptr;
            const uint32_t count = plugins->ProtocolCommandCount(type);
            for (uint32_t i = 0; i < count; ++i)
            {
                const RuiProtocolCommandDesc* desc = plugins->ProtocolCommandAt(type, i);
                if (desc && desc->name && name == desc->name)
                    return desc;
            }
            return nullptr;
        }

        const RuiProtocolCommandParamDesc* FindCommandParam(
            const RuiProtocolCommandDesc* command, const std::string& name)
        {
            if (!command || !command->params || name.empty())
                return nullptr;
            for (uint32_t i = 0; i < command->param_count; ++i)
                if (command->params[i].name && name == command->params[i].name)
                    return &command->params[i];
            return nullptr;
        }

        bool IsCharArray(const RuiProtocolMessageFieldDesc* field)
        {
            return field && field->array_length > 0 && field->type &&
                std::string(field->type) == "char";
        }

        bool IsNumericScalar(const RuiProtocolMessageFieldDesc* field)
        {
            if (!field || field->array_length != 0 || !field->type)
                return false;
            return std::string(field->type) != "char";
        }

        ActionValue ToActionValue(const hostprofile::FixedValue& fixed)
        {
            ActionValue value;
            value.name = fixed.field;
            switch (fixed.kind)
            {
            case hostprofile::FixedValue::Text:
                value.kind = RUI_PROTOCOL_VALUE_TEXT;
                value.text = fixed.text;
                break;
            case hostprofile::FixedValue::Bytes:
                value.kind = RUI_PROTOCOL_VALUE_BYTES;
                value.bytes = fixed.bytes;
                break;
            default:
                value.kind = RUI_PROTOCOL_VALUE_NUMBER;
                value.number = fixed.number;
                break;
            }
            return value;
        }

        void AddValidationError(std::vector<std::string>& errors, const std::string& text)
        {
            errors.push_back(text);
            WL_WARN_TAG("PROTO", "host profile: {}", text);
        }
    }

    Manager& Manager::Get()
    {
        static Manager manager;
        return manager;
    }

    bool Manager::GetSchema(const std::string& type,
        std::vector<Field>& fields, std::vector<Action>& actions) const
    {
        fields.clear();
        actions.clear();
        PluginManager* plugins = PluginManager::Instance();
        if (!plugins)
            return false;

        RuiProtocolSchema native{};
        if (!plugins->CopyProtocolSchema(type, native))
            return false;

        fields.reserve(native.field_count);
        for (uint32_t i = 0; i < native.field_count; ++i)
        {
            const RuiProtocolFieldDesc& src = native.fields[i];
            Field field;
            field.id = CopyText(src.id);
            field.name = CopyText(src.name);
            field.unit = CopyText(src.unit);
            if (!field.id.empty())
                field.valueType = plugins->ProtocolRuntimeFieldType(type, field.id.c_str());
            if (!field.id.empty())
                fields.push_back(std::move(field));
        }
        actions.reserve(native.action_count);
        for (uint32_t i = 0; i < native.action_count; ++i)
        {
            const RuiProtocolActionDesc& src = native.actions[i];
            Action action;
            action.id = CopyText(src.id);
            action.name = CopyText(src.name);
            action.description = CopyText(src.description);
            if (!action.id.empty())
                actions.push_back(std::move(action));
        }
        return true;
    }

    std::shared_ptr<Binding> Manager::EnsureBinding(const std::string& type,
        const std::string& path)
    {
        if (path.empty())
            return nullptr;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            const auto it = m_Bindings.find(path);
            if (it != m_Bindings.end())
                return it->second;
        }

        auto binding = std::make_shared<Binding>();
        binding->type = type;
        binding->path = path;
        binding->key = PathKey(path);

        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Bindings.find(path);
        if (it != m_Bindings.end())
            return it->second;
        m_Bindings[path] = binding;
        WL_INFO_TAG("PROTO", "绑定协议运行时 type={} key={} fields={} actions={}",
            type, binding->key, (int)binding->fields.size(),
            (int)binding->actions.size());
        return binding;
    }

    std::shared_ptr<Binding> Manager::ConfigureFromProfile(
        const std::string& type, const std::string& path, const std::string& key,
        const hostprofile::Profile& profile)
    {
        auto binding = EnsureBinding(type, path);
        if (!binding)
            return nullptr;
        PluginManager* plugins = PluginManager::Instance();
        std::vector<Field> fields;
        std::vector<Action> actions;
        std::vector<std::string> errors;

        for (const auto& ref : profile.read)
        {
            const RuiProtocolMessageDesc* message = FindMessage(plugins, type, ref.message);
            if (!message)
            {
                AddValidationError(errors, "只读字段引用了不存在的消息: " +
                    ref.HostId() + " -> " + ref.message);
                continue;
            }
            const RuiProtocolMessageFieldDesc* field =
                FindMessageField(message, ref.field);
            if (!field)
            {
                AddValidationError(errors, "只读字段引用了不存在的消息字段: " +
                    ref.HostId() + " -> " + ref.message + "." + ref.field);
                continue;
            }
            if (field->array_length > 0 && !IsCharArray(field))
            {
                AddValidationError(errors, "只读字段不支持数值数组: " + ref.HostId());
                continue;
            }
            if (IsCharArray(field) && (ref.scale != 1.0 || ref.offset != 0.0 || ref.bit >= 0))
            {
                AddValidationError(errors, "文本字段不支持 scale/offset/bit: " + ref.HostId());
                continue;
            }
            if (ref.bit >= 64)
            {
                AddValidationError(errors, "只读字段 bit 超出范围: " + ref.HostId());
                continue;
            }
            Field f;
            f.id = ref.HostId();
            f.name = ref.name.empty() ? ref.field : ref.name;
            f.unit = !ref.unit.empty() ? ref.unit : CopyText(field->unit);
            f.message = message->name ? message->name : ref.message;
            f.protocolField = field->name ? field->name : ref.field;
            if (IsCharArray(field))
                f.valueType = RUI_VALUE_STRING;
            else if (ref.bit >= 0)
                f.valueType = RUI_VALUE_BOOL;
            else
                f.valueType = RUI_VALUE_F64;
            f.scale = ref.scale;
            f.offset = ref.offset;
            f.bit = ref.bit;
            fields.push_back(std::move(f));
        }

        for (const auto& ref : profile.writable)
        {
            Action a;
            a.id = ref.HostId();
            a.name = ref.name.empty() ? ref.field : ref.name;
            a.protocolField = ref.field;
            a.defaultValue = ref.defaultValue;
            a.name = a.name.empty() ? a.id : a.name;

            if (!ref.command.empty())
            {
                const RuiProtocolCommandDesc* command =
                    FindCommand(plugins, type, ref.command);
                if (!command)
                {
                    AddValidationError(errors, "可写字段引用了不存在的命令: " +
                        a.id + " -> " + ref.command);
                    continue;
                }
                if (!FindCommandParam(command, ref.field))
                {
                    AddValidationError(errors, "可写字段引用了不存在的命令参数: " +
                        a.id + " -> " + ref.command + "." + ref.field);
                    continue;
                }
                a.kind = ActionKind::Command;
                a.command = command->name ? command->name : ref.command;
                a.description = a.command + "." + ref.field;
                bool fixedOk = true;
                for (const auto& fixed : ref.fixed)
                {
                    if (!FindCommandParam(command, fixed.field) ||
                        fixed.kind != hostprofile::FixedValue::Number)
                    {
                        AddValidationError(errors, "命令固定参数不合法: " +
                            a.id + " -> " + fixed.field);
                        fixedOk = false;
                        break;
                    }
                    a.values.push_back(ToActionValue(fixed));
                }
                if (!fixedOk)
                    continue;
            }
            else
            {
                const RuiProtocolMessageDesc* message =
                    FindMessage(plugins, type, ref.message);
                if (!message)
                {
                    AddValidationError(errors, "可写字段引用了不存在的消息: " +
                        a.id + " -> " + ref.message);
                    continue;
                }
                const RuiProtocolMessageFieldDesc* field =
                    FindMessageField(message, ref.field);
                if (!field)
                {
                    AddValidationError(errors, "可写字段引用了不存在的消息字段: " +
                        a.id + " -> " + ref.message + "." + ref.field);
                    continue;
                }
                if (!IsNumericScalar(field))
                {
                    AddValidationError(errors, "可写目标必须是数值标量: " +
                        a.id + " -> " + ref.message + "." + ref.field);
                    continue;
                }
                a.kind = ActionKind::Message;
                a.message = message->name ? message->name : ref.message;
                a.description = a.message + "." + ref.field;
                bool fixedOk = true;
                for (const auto& fixed : ref.fixed)
                {
                    const RuiProtocolMessageFieldDesc* fixedField =
                        FindMessageField(message, fixed.field);
                    if (!fixedField ||
                        (fixed.kind != hostprofile::FixedValue::Number &&
                         !IsCharArray(fixedField)))
                    {
                        AddValidationError(errors, "消息固定字段不合法: " +
                            a.id + " -> " + fixed.field);
                        fixedOk = false;
                        break;
                    }
                    a.values.push_back(ToActionValue(fixed));
                }
                if (!fixedOk)
                    continue;
            }
            actions.push_back(std::move(a));
        }

        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            binding->key = key;
            binding->fields = std::move(fields);
            binding->actions = std::move(actions);
            binding->validationErrors = errors;
        }
        WL_INFO_TAG("PROTO", "宿主字段定义 '{}': {} 个只读字段 / {} 个可写字段 ({} 个字典引用错误)",
            key, (int)binding->fields.size(), (int)binding->actions.size(),
            (int)errors.size());
        return binding;
    }

    std::shared_ptr<Binding> Manager::FindBinding(const std::string& path) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto it = m_Bindings.find(path);
        return it == m_Bindings.end() ? nullptr : it->second;
    }

    bool Manager::Start(const std::string& type, const std::string& path)
    {
        auto binding = EnsureBinding(type, path);
        if (!binding)
            return false;
        PluginManager* plugins = PluginManager::Instance();
        if (!plugins || !plugins->HasProtocolRuntime(type))
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            binding->error = "协议类型没有运行时接口";
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            if (binding->running)
                return true;
        }

        void* instance = plugins->ProtocolRuntimeCreate(type, path);
        if (!instance)
        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            binding->error = "协议运行时创建失败";
            return false;
        }
        if (!plugins->ProtocolRuntimeStart(type, instance))
        {
            plugins->ProtocolRuntimeDestroy(type, instance);
            std::lock_guard<std::mutex> lock(binding->mutex);
            binding->error = "协议运行时启动失败";
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(binding->mutex);
            binding->instance = instance;
            binding->running = true;
            binding->error.clear();
        }
        WL_INFO_TAG("PROTO", "启动协议运行时 type={} key={}", type, binding->key);
        return true;
    }

    void Manager::StopBinding(Binding& binding)
    {
        PluginManager* plugins = PluginManager::Instance();
        void* instance = nullptr;
        {
            std::lock_guard<std::mutex> lock(binding.mutex);
            instance = binding.instance;
            binding.instance = nullptr;
            binding.running = false;
        }
        if (plugins && instance)
        {
            plugins->ProtocolRuntimeStop(binding.type, instance);
            plugins->ProtocolRuntimeDestroy(binding.type, instance);
        }
    }

    void Manager::Stop(const std::string& path)
    {
        auto binding = FindBinding(path);
        if (!binding)
            return;
        StopBinding(*binding);
        WL_INFO_TAG("PROTO", "停止协议运行时 key={}", binding->key);
    }

    void Manager::StopAll()
    {
        for (const auto& binding : SnapshotBindings())
            StopBinding(*binding);
    }

    std::vector<std::shared_ptr<Binding>> Manager::SnapshotBindings() const
    {
        std::vector<std::shared_ptr<Binding>> out;
        std::lock_guard<std::mutex> lock(m_Mutex);
        out.reserve(m_Bindings.size());
        for (const auto& kv : m_Bindings)
            out.push_back(kv.second);
        return out;
    }

    void Manager::Tick(float dt)
    {
        PluginManager* plugins = PluginManager::Instance();
        if (!plugins)
            return;
        static double traceAccum = 0.0;
        traceAccum += (dt > 0.0f) ? dt : 0.016f;
        const bool trace = std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE") != nullptr;
        const bool logTrace = trace && traceAccum >= 1.0;
        if (logTrace)
            traceAccum = 0.0;
        for (const auto& binding : SnapshotBindings())
        {
            void* instance = nullptr;
            bool running = false;
            std::vector<Field> fields;
            {
                std::lock_guard<std::mutex> lock(binding->mutex);
                instance = binding->instance;
                running = binding->running;
                fields = binding->fields;
            }
            if (!running || !instance || !plugins->HasProtocolRuntime(binding->type))
                continue;

            std::map<std::string, double> telemetryValues;
            const std::string telemetryPrefix =
                (binding->key.empty() ? PathKey(binding->path) : binding->key) + ".";
            for (const Field& field : fields)
            {
                if (field.message.empty())
                    continue;
                if (field.valueType == RUI_VALUE_STRING)
                {
                    char text[512]{};
                    if (plugins->ProtocolRuntimeReadMessageText(binding->type, instance,
                        field.message.c_str(), field.protocolField.c_str(),
                        text, (int)sizeof(text)))
                    {
                        std::lock_guard<std::mutex> lock(binding->mutex);
                        binding->textValues[field.id] = text;
                    }
                    continue;
                }
                double value = 0.0;
                if (plugins->ProtocolRuntimeReadMessageField(binding->type, instance,
                    field.message.c_str(), field.protocolField.c_str(), &value))
                {
                    if (field.bit >= 0)
                        value = (double)(((uint64_t)std::llround(value) >> field.bit) & 1u);
                    else
                        value = value * field.scale + field.offset;
                    std::lock_guard<std::mutex> lock(binding->mutex);
                    binding->values[field.id] = value;
                    telemetryValues[telemetryPrefix + field.id] = value;
                }
            }
            if (!telemetryValues.empty())
                telemetry::Shared().Update(telemetryValues);

            std::deque<std::pair<std::string, double>> actions;
            std::vector<Action> actionDefs;
            {
                std::lock_guard<std::mutex> lock(binding->mutex);
                actions.swap(binding->pendingActions);
                actionDefs = binding->actions;
            }
            for (const auto& pending : actions)
            {
                const auto actionIt = std::find_if(actionDefs.begin(), actionDefs.end(),
                    [&](const Action& a) { return a.id == pending.first; });
                if (actionIt == actionDefs.end())
                {
                    std::lock_guard<std::mutex> lock(binding->mutex);
                    binding->error = "宿主协议可写字段未在 profile 中定义: " + pending.first;
                    continue;
                }
                const bool isCommand = actionIt->kind == ActionKind::Command;
                if ((isCommand && actionIt->command.empty()) ||
                    (!isCommand && actionIt->message.empty()))
                {
                    std::lock_guard<std::mutex> lock(binding->mutex);
                    binding->error = "宿主协议可写字段缺少命令或消息引用: " + pending.first;
                    continue;
                }
                std::vector<ActionValue> values = actionIt->values;
                ActionValue target;
                target.name = actionIt->protocolField;
                target.kind = RUI_PROTOCOL_VALUE_NUMBER;
                target.number = pending.second;
                values.push_back(std::move(target));
                std::vector<RuiProtocolFieldValue> wire;
                wire.reserve(values.size());
                for (const auto& v : values)
                {
                    RuiProtocolFieldValue out{};
                    out.field = v.name.c_str();
                    out.kind = v.kind;
                    out.number = v.number;
                    if (v.kind == RUI_PROTOCOL_VALUE_TEXT)
                    {
                        out.data = v.text.data();
                        out.size = (uint32_t)v.text.size();
                    }
                    else if (!v.bytes.empty())
                    {
                        out.data = v.bytes.data();
                        out.size = (uint32_t)v.bytes.size();
                    }
                    wire.push_back(out);
                }
                const bool sent = isCommand
                    ? plugins->ProtocolRuntimeSendCommand(binding->type, instance,
                        actionIt->command.c_str(), wire.data(), (uint32_t)wire.size())
                    : plugins->ProtocolRuntimeSendMessage(binding->type, instance,
                        actionIt->message.c_str(), wire.data(), (uint32_t)wire.size());
                if (!sent)
                {
                    std::lock_guard<std::mutex> lock(binding->mutex);
                    binding->error = isCommand
                        ? "协议命令发送失败: " + actionIt->command
                        : "协议消息发送失败: " + actionIt->message;
                }
                else if (std::getenv("ROBOTUI_PROTOCOL_RUNTIME_TRACE"))
                {
                    WL_INFO_TAG("PROTO", "发送宿主字段 '{}' -> {}（{}）",
                        pending.first,
                        isCommand ? actionIt->command : actionIt->message,
                        actionIt->protocolField);
                }
            }
            if (logTrace)
            {
                std::lock_guard<std::mutex> lock(binding->mutex);
                std::string sample;
                size_t shown = 0;
                for (const auto& kv : binding->values)
                {
                    if (shown++ >= 6)
                        break;
                    if (!sample.empty())
                        sample += ", ";
                    sample += kv.first + "=" + std::to_string(kv.second);
                }
                WL_INFO_TAG("PROTO", "trace key={} values={} [{}] error={}",
                    binding->key, (int)binding->values.size(), sample, binding->error);
            }
        }
    }

    bool Manager::QueueAction(const std::string& path, const std::string& actionId,
        double value)
    {
        auto binding = FindBinding(path);
        if (!binding || actionId.empty())
            return false;
        std::lock_guard<std::mutex> lock(binding->mutex);
        if (!binding->running)
            return false;
        binding->pendingActions.emplace_back(actionId, value);
        return true;
    }

    bool Manager::GetValue(const std::string& path, const std::string& fieldId,
        double& out) const
    {
        auto binding = FindBinding(path);
        if (!binding)
            return false;
        std::lock_guard<std::mutex> lock(binding->mutex);
        const auto it = binding->values.find(fieldId);
        if (it == binding->values.end())
            return false;
        out = it->second;
        return true;
    }

    std::map<std::string, double> Manager::Values(const std::string& path) const
    {
        auto binding = FindBinding(path);
        if (!binding)
            return {};
        std::lock_guard<std::mutex> lock(binding->mutex);
        return binding->values;
    }

    std::map<std::string, std::string> Manager::TextValues(const std::string& path) const
    {
        auto binding = FindBinding(path);
        if (!binding)
            return {};
        std::lock_guard<std::mutex> lock(binding->mutex);
        return binding->textValues;
    }

    bool Manager::IsRunning(const std::string& path) const
    {
        auto binding = FindBinding(path);
        if (!binding)
            return false;
        std::lock_guard<std::mutex> lock(binding->mutex);
        return binding->running;
    }

    bool Manager::HasBinding(const std::string& path) const
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        return m_Bindings.find(path) != m_Bindings.end();
    }
}
