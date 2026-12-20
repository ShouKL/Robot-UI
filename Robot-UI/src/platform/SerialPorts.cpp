// ============================================================================
// File   : Robot-UI/src/platform/SerialPorts.cpp
// Module : Platform / IO
// Brief  : 实现 Windows 注册表串口枚举与 COM 端口排序去重逻辑
// Details:
//   - ProbePorts 读取 HKLM\HARDWARE\DEVICEMAP\SERIALCOMM 注册表键值获取串口
//   - 通过 rui::WideToUtf8 转换端口名，并按 ComNumber 数值与字典序排序去重
//   - 导出 ListAvailableComPorts 函数，向调用方返回可用串口名称列表
// ============================================================================
#include "platform/SerialPorts.h"
#include "core/StringUtil.h"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#pragma comment(lib, "advapi32.lib")

namespace
{
    // 提取 COM 端口号以支持按数字序号自然排序
    int ComNumber(const std::string& name)
    {
        if (name.size() > 3 &&
            (name[0] == 'C' || name[0] == 'c') &&
            (name[1] == 'O' || name[1] == 'o') &&
            (name[2] == 'M' || name[2] == 'm'))
            return std::atoi(name.c_str() + 3);
        return 0;
    }

    // 枚举 Windows 注册表串口设备并返回去重排序后的端口列表
    std::vector<std::string> ProbePorts()
    {
        std::vector<std::string> ports;
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM",
            0, KEY_READ, &hKey) != ERROR_SUCCESS)
            return ports;

        DWORD index = 0;
        for (;;)
        {
            wchar_t valueName[256] = {};
            DWORD valueNameLen = 256;
            wchar_t data[256] = {};
            DWORD dataBytes = sizeof(data);
            DWORD type = 0;
            const LONG rc = RegEnumValueW(hKey, index++, valueName, &valueNameLen,
                nullptr, &type, reinterpret_cast<LPBYTE>(data), &dataBytes);
            if (rc == ERROR_NO_MORE_ITEMS)
                break;
            if (rc != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ))
                continue;
            const size_t chars = dataBytes / sizeof(wchar_t);
            std::wstring wport(data, chars);
            // 剥离注册表字符串末尾多余空字符后再转换为 UTF-8 编码
            while (!wport.empty() && wport.back() == L'\0')
                wport.pop_back();
            if (wport.empty())
                continue;
            std::string port = rui::WideToUtf8(wport);
            if (!port.empty())
                ports.push_back(std::move(port));
        }
        RegCloseKey(hKey);

        std::sort(ports.begin(), ports.end(), [](const std::string& a, const std::string& b) {
            const int na = ComNumber(a);
            const int nb = ComNumber(b);
            if (na != nb) return na < nb;
            return a < b;
        });
        ports.erase(std::unique(ports.begin(), ports.end()), ports.end());
        return ports;
    }
}

// ----------------------------------------------------------------------------
// 公开串口枚举接口
// ----------------------------------------------------------------------------
// 获取当前系统可用的 COM 串口名称列表并按端口号升序返回
std::vector<std::string> ListAvailableComPorts()
{
    return ProbePorts();
}
