#pragma once
// ==========================================================================
// ConfigManagers.h — 配置管理器宿主
// --------------------------------------------------------------------------
// 历史说明：前身是 legacy/RobotSettingPanel（"机器人设置面板"，从未被绘制），
// 实际作用只是"管理器容器"。旧模型退役后只保留两个仍在使用中的管理器：
//   LogicGraphEditor —— .logic 编辑与求值
//   LiveStreamManager —— .stream 编辑与图传状态
// ==========================================================================
#include "../model/Stream.h"
#include "../graph/LogicGraphEditor.h"

#include <memory>

class ConfigManagers
{
public:
    ConfigManagers();
    ~ConfigManagers();

    ConfigManagers(const ConfigManagers&) = delete;
    ConfigManagers& operator=(const ConfigManagers&) = delete;

    LogicGraphEditor& GetLogicGraphEditor() { return *m_GraphMgr; }
    LogicGraph* GetNodeGraph() { return m_GraphMgr->GetSelectedGraph(); }
    LiveStreamManager* GetLiveStreamManager() { return m_StreamMgr.get(); }

    // 图传子窗口开关（.kernel 持久化用）
    bool& GetLiveStreamerOpen() { return m_LiveStreamerOpen; }

private:
    std::unique_ptr<LogicGraphEditor> m_GraphMgr;
    std::unique_ptr<LiveStreamManager> m_StreamMgr;
    bool m_LiveStreamerOpen = true;
};