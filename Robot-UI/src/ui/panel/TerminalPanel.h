#pragma once
// ==========================================================================
// TerminalPanel.h — 终端面板
// ==========================================================================
#include "..\..\core\Core.h"
// ImTerm 在 Win64 上用 unsigned long（32 位）存字符串偏移，与 size_t 混用时
// 会产生 C4267。第三方实现暂不改动，这里只在该头文件范围内屏蔽。
#pragma warning(push)
#pragma warning(disable : 4267)
#include "imterm/terminal.hpp"
#include "imterm/terminal_helpers.hpp"
#pragma warning(pop)
// State shared between commands
struct RobotTerminalState
{
    bool should_close = false;
};
class TerminalCommands : public ImTerm::basic_spdlog_terminal_helper<
    TerminalCommands,
    RobotTerminalState,
    std::mutex>
{
public:
    TerminalCommands();
    static std::vector<std::string> no_completion(argument_type&) { return {}; }
    static void clear(argument_type& arg) { arg.term.clear(); }
    static void help(argument_type& arg);
    static void quit(argument_type& arg);
protected:
    void sink_it_(const spdlog::details::log_msg& msg) override;
};
// Single panel: merges Terminal input + Output log (spdlog sink)
class TerminalPanel
{
public:
    TerminalPanel();
    ~TerminalPanel() = default;
    void Draw(bool* pOpen);
    void Clear();
    /// Call once to route all spdlog output into this panel.
    void InstallAsLogSink();
private:
    void ExecuteShellCommand(const std::string& cmd);
    RobotTerminalState m_State;
    std::unique_ptr<ImTerm::terminal<TerminalCommands>> m_Terminal;
    size_t m_LastHistorySize = 0;
};