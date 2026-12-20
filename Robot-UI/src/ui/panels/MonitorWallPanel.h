// ============================================================================
// File   : Robot-UI/src/ui/panels/MonitorWallPanel.h
// Module : UI / Panels
// Brief  : 声明多路视频预览监控墙面板类 MonitorWallPanel
// Details:
//   - 声明 MonitorWallPanel，提供 Draw 渲染入口及流管理器与活动流索引设置接口
//   - 维护网格列数 m_GridCols、全屏通道 m_FullscreenSink 及私有 UpdateStream 方法
// ============================================================================
#pragma once

#include "model/StreamModel.h"
// 监视墙面板，负责多路预览视频网格渲染与单路全屏切换
class MonitorWallPanel
{
public:
    MonitorWallPanel();
    ~MonitorWallPanel();
    void SetLiveStreamManager(LiveStreamManager* mgr) { m_LiveStreamMgr = mgr; }
    void SetActiveStreamIndex(int idx) { m_ActiveStreamIdx = idx; }
    // 渲染监视墙窗口内容并在视频运行时绘制多路预览网格
    void Draw(bool* p_open);
private:
    // 根据当前运行模式按需驱动活动视频流对象更新
    void UpdateStream();

    // ----------------------------------------------------------------------------
    // 面板运行时状态成员
    // ----------------------------------------------------------------------------
    LiveStreamManager* m_LiveStreamMgr = nullptr;
    int  m_ActiveStreamIdx = -1;
    int         m_GridCols = 0;
    std::string m_FullscreenSink;
};
