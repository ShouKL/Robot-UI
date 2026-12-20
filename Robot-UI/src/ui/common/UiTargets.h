// ============================================================================
// File   : Robot-UI/src/ui/common/UiTargets.h
// Module : UI / Common
// Brief  : 声明按字符串 ID 追踪 ImGui 控件矩形区域的工具接口
// Details:
//   - 声明 BeginFrame、Set、Union、Get 与 Clear 矩形管理函数
//   - 提供内联 SetLastItem 与 UnionLastItem，自动采集上个 ImGui 项边界
// ============================================================================
#pragma once

#include <imgui.h>

// ----------------------------------------------------------------------------
// UI 目标矩形追踪接口
// ----------------------------------------------------------------------------
// 按帧记录与查询 UI 控件的屏幕空间包围盒，供引导定位等场景使用
namespace uitargets
{
    // 在每帧开始时推进帧号以驱动目标缓存的有效期校验
    void BeginFrame();

    // 注册或覆盖指定 ID 在当前帧的屏幕空间矩形区域
    void Set(const char* id, ImVec2 minPos, ImVec2 maxPos);

    // 捕获上一个 ImGui 控件的屏幕矩形并以指定 ID 注册
    inline void SetLastItem(const char* id)
    {
        Set(id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }

    // 将给定矩形并入指定 ID 在当前帧的既有包围盒中
    void Union(const char* id, ImVec2 minPos, ImVec2 maxPos);

    // 将上一个 ImGui 控件的矩形区域合并至指定 ID 的包围盒
    inline void UnionLastItem(const char* id)
    {
        Union(id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }

    // 读取指定 ID 有效的屏幕空间矩形，不存在或已过期时返回 false
    bool Get(const char* id, ImVec2& outMin, ImVec2& outMax);

    // 清空已缓存的所有 UI 目标包围盒记录
    void Clear();
}
