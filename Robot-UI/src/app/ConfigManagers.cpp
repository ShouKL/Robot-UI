// ==========================================================================
// ConfigManagers.cpp — 管理器宿主的构造
// ==========================================================================
#include "ConfigManagers.h"

#include "..\core\Core.h"

ConfigManagers::ConfigManagers()
    : m_GraphMgr(std::make_unique<LogicGraphEditor>())
    , m_StreamMgr(std::make_unique<LiveStreamManager>())
{
    WL_INFO_TAG("APP", "ConfigManagers created");
}

ConfigManagers::~ConfigManagers() = default;