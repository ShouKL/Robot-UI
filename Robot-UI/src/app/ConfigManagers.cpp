// ============================================================================
// File   : Robot-UI/src/app/ConfigManagers.cpp
// Module : App / Config
// Brief  : 实现配置管理器包装类的构造与析构逻辑
// Details:
//   - 在 ConfigManagers 构造函数中初始化 m_GraphMgr 与 m_StreamMgr 唯一指针
//   - 通过 WL_INFO_TAG 输出创建日志，析构函数采用默认实现以支持前置声明
// ============================================================================
#include "app/ConfigManagers.h"

#include "core/Core.h"

// 构造 ConfigManagers 并创建逻辑图编辑器与图传流管理器实例
ConfigManagers::ConfigManagers()
    : m_GraphMgr(std::make_unique<LogicGraphEditor>())
    , m_StreamMgr(std::make_unique<LiveStreamManager>())
{
    WL_INFO_TAG("APP", "ConfigManagers created");
}

ConfigManagers::~ConfigManagers() = default;
