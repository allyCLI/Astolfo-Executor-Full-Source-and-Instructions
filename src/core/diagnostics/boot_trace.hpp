#pragma once

// Dependency-free startup trace for manual-mapped builds. It only uses
// kernel32 entry points so the first bytes of DllMain can be recorded before
// the CRT or the rest of the module is initialized.

#include <Windows.h>

#include <cstdio>

namespace BootTrace
{
inline void Write(const char* text)
{
    char localAppData[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableA("LOCALAPPDATA", localAppData, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return;

    char folder[MAX_PATH]{};
    _snprintf_s(folder, sizeof(folder), _TRUNCATE, "%s\\Astolfo", localAppData);
    CreateDirectoryA(folder, nullptr);

    char path[MAX_PATH]{};
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\boot.log", folder);

    HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;

    SYSTEMTIME time{};
    GetLocalTime(&time);

    char line[1024]{};
    const int written = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%02u:%02u:%02u.%03u] pid=%lu tid=%lu %s\r\n",
                                    time.wHour, time.wMinute, time.wSecond, time.wMilliseconds, GetCurrentProcessId(),
                                    GetCurrentThreadId(), text ? text : "");
    if (written > 0)
    {
        DWORD bytes = 0;
        WriteFile(file, line, static_cast<DWORD>(written), &bytes, nullptr);
    }

    CloseHandle(file);
}
} // namespace BootTrace
