// ============================================================================
// File   : Robot-UI/src/runtime/input/InputRuntime.h
// Module : Runtime / Input
// Brief  : 定义多管线输入帧数据结构 InputFrame 与运行时单例 InputRuntime
// Details:
//   - 定义 InputFrame 结构体，存储帧序号、时间戳、有效标志及管线与全局输入浮点表
//   - 声明 InputRuntime 单例，提供输入槽位增删改、Tick 采样及 Frame/Apply 接口
//   - 声明 PublishChannels 接口，协作 channels::ChannelHub 对外发布管线输入数据
// ============================================================================
#pragma once

#include "runtime/input/DeviceRegistry.h"
#include "runtime/input/GraphInput.h"
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace channels { class ChannelHub; }

// 输入运行时模块命名空间，提供帧快照结构与槽位管理接口
namespace input
{
    // 单帧输入采样快照，汇总分管线及全局合并后的浮点字段映射
    struct InputFrame
    {
        uint64_t sequence = 0;
        double   timestamp = 0.0;
        bool     valid = false;
        std::map<std::string, std::map<std::string, float>> pipelines;
        std::map<std::string, float> all;
    };

    // 线程安全的输入运行时单例，维护管线槽位映射并驱动采样与发布
    class InputRuntime
    {
    public:

        // ----------------------------------------------------------------------------
        // 运行时公共接口
        // ----------------------------------------------------------------------------
        static InputRuntime& Get();

        // 清空所有已注册的管线输入槽位并重置当前帧状态
        void Reset();
        // 向指定管线注册输入槽位并使当前缓存帧失效
        void Add(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp);

        // 采集各槽位最新设备快照并更新带递增序号的输入帧
        void Tick();
        // 替换匹配管线与输入名的设备源及 GraphInput 配置
        bool Replace(const std::string& pipeline, const std::string& inputName, const PadSource& src, GraphInput gp);
        // 移除指定输入槽位，并在管线无剩余槽位时清理该管线
        bool Remove(const std::string& pipeline, const std::string& inputName);
        InputFrame Frame() const { std::lock_guard<std::mutex> lock(m_Mutex); return m_Frame; }

        // ----------------------------------------------------------------------------
        // 通道发布与字段读取
        // ----------------------------------------------------------------------------
        // 将指定管线的帧元数据与输入字段遥测发布至 ChannelHub
        void PublishChannels(channels::ChannelHub& hub, const std::string& pipeline) const;

        // 读取指定管线最新有效帧的输入字段映射并输出至 out
        bool Apply(const std::string& pipeline, std::map<std::string, float>& out);
        // 读取有效帧中首个管线的输入字段映射，未命中或为空返回 false
        bool ApplyFirst(std::map<std::string, float>& out);
        size_t Count() const;

    private:

        // ----------------------------------------------------------------------------
        // 内部槽位与同步状态
        // ----------------------------------------------------------------------------
        // 单个输入槽位，绑定输入名称、PadSource 设备源与 GraphInput
        struct Slot
        {
            std::string  name;
            PadSource    src;
            GraphInput gp;
        };
        // 按管线名称组织的输入槽位集合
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
}
