#pragma once
#include "build-version.h"
#include <windows.h>
#include <cstdio>
#include <share.h>
#include <string>

inline std::FILE* fsu_open_session_log(const wchar_t* filename, const char* role)
{
    wchar_t dir[MAX_PATH]{};
    const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!size || size >= MAX_PATH) return nullptr;
    const auto path = std::wstring(dir) + L"\\" + filename;
    std::FILE* log = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
    if (log) {
        SYSTEMTIME t{};
        GetLocalTime(&t);
        std::fprintf(log, "%04u-%02u-%02u %02u:%02u:%02u  FSU101 Native TWAIN %s  %s  PID %lu\n",
                     t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                     FSU_NATIVE_VERSION, role, GetCurrentProcessId());
        std::fflush(log);
    }
    return log;
}
