// ============================================================================
// File   : Robot-UI/src/ui/panels/TerminalPanel.cpp
// Module : UI / Panels
// Brief  : 实现内置命令与日志接收器，以及异步执行系统 Shell 命令的终端面板
// Details:
//   - TerminalCommands 注册 clear/help/quit 指令并实现 spdlog 日志转发
//   - TerminalPanel 托管 ImTerm 终端，InstallAsLogSink 将其接入客户端日志器
//   - ExecuteShellCommand 异步执行系统命令，DrainShellOutput 刷新输出
// ============================================================================
#include "ui/panels/TerminalPanel.h"
#include "core/I18nService.h"
#include "core/StringUtil.h"

// ----------------------------------------------------------------------------
// 终端内置命令与日志接收器
// ----------------------------------------------------------------------------
// 向 ImTerm 注册 clear、help 与 quit 内置命令
TerminalCommands::TerminalCommands()
{
    static constexpr std::array<command_type, 3> cmds = { {
        {"clear", "clears the terminal screen", clear, no_completion},
        {"help",  "show this help",             help, no_completion},
        {"quit",  "close the terminal",         quit, no_completion},
    } };
    for (const auto& cmd : cmds)
        add_command_(cmd);
}
// 打印内置命令清单并说明非内置输入将交由 cmd.exe 执行
void TerminalCommands::help(argument_type& arg)
{
    ImTerm::message msg;
    msg.value = "Built-in: clear, help, quit\n"
        "Anything else runs as a system command (cmd.exe)";
    msg.color_beg = msg.color_end = 0;
    arg.term.add_message(std::move(msg));
}
// 通知 ImTerm 关闭终端窗口并设置退出标记
void TerminalCommands::quit(argument_type& arg)
{
    arg.term.set_should_close();
    arg.val.should_close = true;
}
// 重写 spdlog 日志汇方法，将格式化日志按级别写入 ImTerm
void TerminalCommands::sink_it_(const spdlog::details::log_msg& msg)
{
    if (msg.level == spdlog::level::off || !terminal_)
        return;
    spdlog::memory_buf_t buff{};
    this->formatter_->format(msg, buff);
    std::string text = fmt::to_string(buff);
    size_t len = text.size();
    terminal_->add_message({ ImTerm::details::to_imterm_severity(msg.level),
                            std::move(text), 0, len, false });
}

// ----------------------------------------------------------------------------
// 终端面板构造与析构
// ----------------------------------------------------------------------------
// 初始化 ImTerm 实例、设置各日志级别配色并挂载客户端日志汇
TerminalPanel::TerminalPanel()
{
    m_Terminal = std::make_unique<ImTerm::terminal<TerminalCommands>>(
        m_State, "Terminal", 600, 300);
    m_Terminal->set_min_log_level(ImTerm::message::severity::trace);
    auto& t = m_Terminal->theme();
    t.log_level_colors[ImTerm::message::severity::trace].emplace(0.70f, 0.70f, 0.70f, 1.0f);
    t.log_level_colors[ImTerm::message::severity::debug].emplace(0.00f, 0.75f, 0.85f, 1.0f);
    t.log_level_colors[ImTerm::message::severity::info].emplace(0.50f, 0.95f, 0.50f, 1.0f);
    t.log_level_colors[ImTerm::message::severity::warn].emplace(0.95f, 0.90f, 0.20f, 1.0f);
    t.log_level_colors[ImTerm::message::severity::err].emplace(0.95f, 0.25f, 0.25f, 1.0f);
    t.log_level_colors[ImTerm::message::severity::critical].emplace(0.95f, 0.10f, 0.10f, 1.0f);
    InstallAsLogSink();
    m_LastHistorySize = m_Terminal->get_history().size();
}
// 中止未结束的后台命令子进程并等待工作线程回收
TerminalPanel::~TerminalPanel()
{
    CancelShellCommand();
    if (m_ShellThread.joinable())
        m_ShellThread.join();
}

// ----------------------------------------------------------------------------
// 异步输出排空与进程中止
// ----------------------------------------------------------------------------
// 将工作线程缓存的标准输出行在主线程批量提交至终端显示
void TerminalPanel::DrainShellOutput()
{
    std::vector<std::string> batch;
    {
        // 锁内仅通过 swap 交换队列，减少对后台输出线程的锁竞争
        std::lock_guard<std::mutex> lock(m_PendingMutex);
        if (m_PendingLines.empty())
            return;
        batch.swap(m_PendingLines);
    }
    for (auto& line : batch)
    {
        ImTerm::message msg;
        msg.value = std::move(line);
        msg.color_beg = msg.color_end = 0;
        m_Terminal->add_message(std::move(msg));
    }
}
// 标记取消状态并在 Windows 下强制终止正在运行的子进程
void TerminalPanel::CancelShellCommand()
{
    m_ShellCancel.store(true);
#ifdef _WIN32
    // 加锁保护进程句柄访问，避免与后台线程关闭置空过程竞态
    std::lock_guard<std::mutex> lock(m_ShellProcMutex);
    if (m_ShellProcess)
        ::TerminateProcess(static_cast<HANDLE>(m_ShellProcess), 1);
#endif
}

// ----------------------------------------------------------------------------
// 面板绘制与全局日志绑定
// ----------------------------------------------------------------------------
// 排空后台输出、同步多语言控件文本并监听命令历史变化触发执行
void TerminalPanel::Draw(bool* pOpen)
{
    DrainShellOutput();
    if (!pOpen || !*pOpen) return;
    // 仅在本地化文本变更时才重写 optional，避免每帧无谓分配
    auto syncOpt = [](std::optional<std::string>& dst, const char* txt) {
        if (!dst || *dst != txt) dst = txt;
    };
    syncOpt(m_Terminal->clear_text(), TR("clear"));
    syncOpt(m_Terminal->autoscroll_text(), TR("autoscroll"));
    syncOpt(m_Terminal->autowrap_text(), TR("autowrap"));
    syncOpt(m_Terminal->log_level_text(), TR("log level"));
    syncOpt(m_Terminal->filter_hint(), TR("filter..."));
    bool showing = m_Terminal->show();
    if (!showing)
    {
        *pOpen = false;
        return;
    }
    const auto& history = m_Terminal->get_history();
    // 通过历史条数增量捕获新输入命令，并跳过已由 ImTerm 处理的内置命令
    if (history.size() > m_LastHistorySize)
    {
        const std::string& lastInput = history.back();
        if (lastInput != "clear" && lastInput != "help" && lastInput != "quit")
        {
            ExecuteShellCommand(lastInput);
        }
        m_LastHistorySize = history.size();
    }
}
void TerminalPanel::Clear()
{
    if (m_Terminal)
        m_Terminal->clear();
}
// 从 ImTerm 获取日志助手并注册到 Walnut 客户端日志器
void TerminalPanel::InstallAsLogSink()
{
    if (!m_Terminal) return;
    auto helper = m_Terminal->get_terminal_helper();
    if (helper)
        Walnut::Log::GetClientLogger()->sinks().push_back(helper);
}

// ----------------------------------------------------------------------------
// 后台系统命令执行
// ----------------------------------------------------------------------------
// 处理中止指令并在独立线程启动外部命令子进程实时捕获输出
void TerminalPanel::ExecuteShellCommand(const std::string& cmd)
{
    // 将 stop 与 cancel 识别为交互中止命令，仅取消当前任务不启动新进程
    if (cmd == "stop" || cmd == "cancel")
    {
        if (m_ShellRunning.load())
        {
            CancelShellCommand();
            ImTerm::message msg;
            msg.value = "(cancelling running command...)";
            msg.color_beg = msg.color_end = 0;
            m_Terminal->add_message(std::move(msg));
        }
        return;
    }

    // 启动新命令前先终止前序进程并 join 旧线程，防止线程对象覆盖崩溃
    if (m_ShellRunning.load())
        CancelShellCommand();
    if (m_ShellThread.joinable())
        m_ShellThread.join();

    {
        ImTerm::message msg;
        msg.value = "> " + cmd;
        msg.color_beg = msg.color_end = 0;
        m_Terminal->add_message(std::move(msg));
    }

    m_ShellCancel.store(false);
    m_ShellRunning.store(true);
    m_ShellThread = std::thread([this, cmd]() {
        auto pushLine = [this](std::string text) {
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
                text.pop_back();
            if (text.empty())
                return;
            std::lock_guard<std::mutex> lock(m_PendingMutex);
            m_PendingLines.push_back(std::move(text));
        };

#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE rdPipe = nullptr, wrPipe = nullptr;
        if (!::CreatePipe(&rdPipe, &wrPipe, &sa, 0))
        {
            pushLine("ERROR: failed to create pipe");
            m_ShellRunning.store(false);
            return;
        }
        // 清除读端管道继承标志，保证子进程退出关闭写端后 ReadFile 能收到 EOF
        ::SetHandleInformation(rdPipe, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = wrPipe;
        si.hStdError = wrPipe;
        si.hStdInput = nullptr;

        PROCESS_INFORMATION pi{};
        // 将 UTF-8 命令转为宽字符，通过 cmd.exe /C 在无窗口模式下启动子进程
        std::wstring cmdLine = L"cmd.exe /C " + rui::Utf8ToWide(cmd);
        const BOOL ok = ::CreateProcessW(
            nullptr, cmdLine.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        // 创建子进程后立即关闭父进程写端句柄，否则管道读循环会永久阻塞
        ::CloseHandle(wrPipe);

        if (!ok)
        {
            ::CloseHandle(rdPipe);
            pushLine("ERROR: failed to execute");
            m_ShellRunning.store(false);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_ShellProcMutex);
            m_ShellProcess = pi.hProcess;
        }

        std::string accum;
        char buf[1024];
        DWORD got = 0;
        // 按换行切分增量读取的字节流逐行入队，未换行残余内容留待后续拼接
        while (::ReadFile(rdPipe, buf, sizeof(buf) - 1, &got, nullptr) && got > 0)
        {
            accum.append(buf, got);
            size_t nl = 0;
            while ((nl = accum.find('\n')) != std::string::npos)
            {
                pushLine(accum.substr(0, nl));
                accum.erase(0, nl + 1);
            }
            if (m_ShellCancel.load())
                break;
        }
        if (!accum.empty())
            pushLine(std::move(accum));

        // 限时等待子进程结束并获取退出码，再加锁清空共享句柄后释放内核句柄
        ::WaitForSingleObject(pi.hProcess, 1000);
        DWORD exitCode = 0;
        ::GetExitCodeProcess(pi.hProcess, &exitCode);

        {
            std::lock_guard<std::mutex> lock(m_ShellProcMutex);
            m_ShellProcess = nullptr;
        }
        ::CloseHandle(pi.hThread);
        ::CloseHandle(pi.hProcess);
        ::CloseHandle(rdPipe);

        if (m_ShellCancel.load())
            pushLine("(cancelled)");
        else if (exitCode != 0)
            pushLine("(exit code: " + std::to_string(exitCode) + ")");
#else
        // 非 Windows 平台使用 popen 管道读取命令输出并收集退出码
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe)
        {
            pushLine("ERROR: failed to execute");
            m_ShellRunning.store(false);
            return;
        }
        char buf[1024];
        while (!m_ShellCancel.load() && std::fgets(buf, sizeof(buf), pipe))
            pushLine(buf);
        const int rc = pclose(pipe);
        if (rc != 0)
            pushLine("(exit code: " + std::to_string(rc) + ")");
#endif
        m_ShellRunning.store(false);
    });
}
