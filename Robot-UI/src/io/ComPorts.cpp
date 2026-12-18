// ==========================================================================
// ComPorts.cpp — 串口枚举
// ==========================================================================
#include "ComPorts.h"

#include <windows.h>

namespace
{
    std::vector<std::string> ProbePorts()
    {
        std::vector<std::string> ports;
        for (int i = 1; i <= 256; ++i)
        {
            const std::string portName = "COM" + std::to_string(i);
            const std::string portPath = "\\\\.\\" + portName;
            HANDLE hPort = CreateFileA(portPath.c_str(), GENERIC_READ | GENERIC_WRITE,
                0 /* 独占 */, nullptr, OPEN_EXISTING, 0 /* 非重叠 I/O */, nullptr);
            if (hPort != INVALID_HANDLE_VALUE)
            {
                ports.push_back(portName);
                CloseHandle(hPort);
            }
        }
        return ports;
    }
} // namespace

std::vector<std::string> ListAvailableComPorts()
{
    return ProbePorts();
}