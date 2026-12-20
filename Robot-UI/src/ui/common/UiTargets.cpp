// ============================================================================
// File   : Robot-UI/src/ui/common/UiTargets.cpp
// Module : UI / Common
// Brief  : 实现按帧记录与查询 UI 控件屏幕矩形区域的全局注册表
// Details:
//   - Store() 与 FrameCounter() 维护 Entry 矩形坐标及帧号映射
//   - Set 与 Union 写入或合并同帧有效矩形边界，过滤无效尺寸
//   - Get 按 2 帧有效期及最小尺寸 2.0f 校验并输出目标矩形
// ============================================================================
#include "ui/common/UiTargets.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace uitargets
{
    // ----------------------------------------------------------------------------
    // 帧级矩形缓存存储
    // ----------------------------------------------------------------------------
    namespace
    {
        // 保存单个 UI 目标的屏幕空间包围盒坐标及记录帧号
        struct Entry
        {
            ImVec2 minPos{ 0.0f, 0.0f };
            ImVec2 maxPos{ 0.0f, 0.0f };
            uint64_t frame = 0;
        };

        std::unordered_map<std::string, Entry>& Store()
        {
            static std::unordered_map<std::string, Entry> s_map;
            return s_map;
        }

        uint64_t& FrameCounter()
        {
            static uint64_t s_frame = 1;
            return s_frame;
        }
    }

    // ----------------------------------------------------------------------------
    // 目标矩形注册与查询接口
    // ----------------------------------------------------------------------------
    // 推进全局帧计数器，使未持续刷新的旧目标记录自然过期
    void BeginFrame()
    {
        ++FrameCounter();
    }

    // 写入或更新指定 ID 在当前帧的屏幕空间矩形范围
    void Set(const char* id, ImVec2 minPos, ImVec2 maxPos)
    {
        if (!id || !*id)
            return;
        // 过滤宽高非正的无效矩形，防止异常坐标污染目标缓存
        if (maxPos.x <= minPos.x || maxPos.y <= minPos.y)
            return;
        Entry& e = Store()[id];
        e.minPos = minPos;
        e.maxPos = maxPos;
        e.frame = FrameCounter();
    }

    // 将当前帧内同一 ID 的多个矩形区域合并为最小外接包围盒
    void Union(const char* id, ImVec2 minPos, ImVec2 maxPos)
    {
        if (!id || !*id)
            return;
        if (maxPos.x <= minPos.x || maxPos.y <= minPos.y)
            return;
        const uint64_t cur = FrameCounter();
        auto& map = Store();
        auto it = map.find(id);
        // 首次写入或跨帧变更时直接重置矩形，避免与过期帧坐标求并
        if (it == map.end() || it->second.frame != cur)
        {
            map[id] = Entry{ minPos, maxPos, cur };
            return;
        }
        it->second.minPos.x = std::min(it->second.minPos.x, minPos.x);
        it->second.minPos.y = std::min(it->second.minPos.y, minPos.y);
        it->second.maxPos.x = std::max(it->second.maxPos.x, maxPos.x);
        it->second.maxPos.y = std::max(it->second.maxPos.y, maxPos.y);
    }

    // 获取指定 ID 最近有效帧的矩形坐标，超期或过小时返回 false
    bool Get(const char* id, ImVec2& outMin, ImVec2& outMax)
    {
        if (!id || !*id)
            return false;
        const auto& map = Store();
        const auto it = map.find(id);
        if (it == map.end())
            return false;
        const uint64_t cur = FrameCounter();
        // 允许最多跨 2 帧读取以容忍绘制与查询时序差，超期则判无效
        if (cur > it->second.frame + 2)
            return false;
        // 忽略宽高不足 2 像素的极小矩形，防止折叠控件误触发高亮
        if (it->second.maxPos.x - it->second.minPos.x < 2.0f ||
            it->second.maxPos.y - it->second.minPos.y < 2.0f)
            return false;
        outMin = it->second.minPos;
        outMax = it->second.maxPos;
        return true;
    }

    // 清空所有已注册的 UI 目标屏幕包围盒缓存
    void Clear()
    {
        Store().clear();
    }
}
