// ============================================================================
// File   : Robot-UI/src/app/ConfigManagers.h
// Module : App / Config
// Brief  : 定义逻辑图编辑器与实时流配置管理器的统一持有类
// Details:
//   - 声明不可拷贝的 ConfigManagers，封装逻辑图编辑器与实时流管理器指针
//   - 提供逻辑图编辑器、节点图、LiveStreamManager 及窗口开关状态的访问接口
// ============================================================================
#pragma once

#include "model/StreamModel.h"
#include "ui/editors/LogicGraphCanvas.h"

#include <memory>

// 集中管理逻辑图编辑器、图传流管理器及流媒体窗口开关状态的容器类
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

    bool& GetLiveStreamerOpen() { return m_LiveStreamerOpen; }

private:
    std::unique_ptr<LogicGraphEditor> m_GraphMgr;
    std::unique_ptr<LiveStreamManager> m_StreamMgr;
    bool m_LiveStreamerOpen = true;
};
