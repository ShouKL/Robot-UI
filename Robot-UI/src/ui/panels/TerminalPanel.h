// ============================================================================
// File   : Robot-UI/src/ui/panels/TerminalPanel.h
// Module : UI / Panels
// Brief  : 定义终端面板与日志命令桥接接口，支持内建指令及后台异步 Shell 命令执行
// Details:
//   - TerminalCommands 继承 ImTerm::basic_spdlog_terminal_helper，声明 help/quit 等指令及 sink_it_ 日志接收
//   - TerminalPanel 封装 ImTerm::terminal 实例，提供 Draw、Clear 与 InstallAsLogSink 公共接口
//   - 通过 m_ShellThread、m_ShellProcess 与 m_PendingLines 互斥队列管理后台 Shell 命令执行与取消
// ============================================================================
#pragma once

#include "core/Core.h"
#pragma warning(push)
#pragma warning(disable : 4267)
#include "imterm/terminal.hpp"
#include "imterm/terminal_helpers.hpp"
#pragma warning(pop)

// ----------------------------------------------------------------------------
// 终端状态与命令定义
// ----------------------------------------------------------------------------
// 保存终端命令与宿主面板共享的关闭请求状态
struct RobotTerminalState
{
    bool should_close = false;
};
// 整合 ImTerm 命令分发与 spdlog 日志接收的终端适配器
class TerminalCommands : public ImTerm::basic_spdlog_terminal_helper<
    TerminalCommands,
    RobotTerminalState,
    std::mutex>
{
public:
    TerminalCommands();
    static std::vector<std::string> no_completion(argument_type&) { return {}; }
    static void clear(argument_type& arg) { arg.term.clear(); }
    // 输出所有可用内置终端命令及其使用说明
    static void help(argument_type& arg);
    // 响应退出命令并置位面板关闭标志
    static void quit(argument_type& arg);
protected:
    // 覆写 spdlog 接收钩子并将日志消息转发至终端视图
    void sink_it_(const spdlog::details::log_msg& msg) override;
};

// ----------------------------------------------------------------------------
// 终端面板主类
// ----------------------------------------------------------------------------
// 封装终端面板绘制、日志挂载及异步 Shell 命令调度
class TerminalPanel
{
public:
    TerminalPanel();
    ~TerminalPanel();
    // 渲染终端面板界面并同步消费后台 Shell 缓存输出
    void Draw(bool* pOpen);
    void Clear();
    // 将当前终端实例注册为全局 spdlog 日志接收器
    void InstallAsLogSink();
private:

    // ----------------------------------------------------------------------------
    // 异步 Shell 调度接口
    // ----------------------------------------------------------------------------
    // 在后台线程启动 Shell 子进程执行指定命令
    void ExecuteShellCommand(const std::string& cmd);
    // 加锁取出后台缓冲行并安全刷入终端显示
    void DrainShellOutput();
    // 请求中止当前运行中的后台 Shell 进程
    void CancelShellCommand();
    RobotTerminalState m_State;
    std::unique_ptr<ImTerm::terminal<TerminalCommands>> m_Terminal;
    size_t m_LastHistorySize = 0;

    // ----------------------------------------------------------------------------
    // 后台进程与线程同步状态
    // ----------------------------------------------------------------------------
    std::thread m_ShellThread;
    std::atomic<bool> m_ShellRunning{ false };
    std::atomic<bool> m_ShellCancel{ false };
    std::mutex m_ShellProcMutex;
    void* m_ShellProcess = nullptr;
    std::mutex m_PendingMutex;
    std::vector<std::string> m_PendingLines;
};
