#include "common/log.h"

#include <windows.h>

#include <share.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace cameratunnel {

namespace {

std::mutex g_mutex;
FILE* g_file = nullptr;
HANDLE g_out = nullptr;

constexpr DWORD kMaxLogBytes = 1024 * 1024;

}  // namespace

void LogOpen(const std::wstring& path, bool console) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) &&
        (info.nFileSizeHigh != 0 || info.nFileSizeLow > kMaxLogBytes)) {
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    if (g_file) fclose(g_file);
    g_file = _wfsopen(path.c_str(), L"a", _SH_DENYNO);

    // A Windows-subsystem program has no stdout unless the caller redirected it.
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out != nullptr && out != INVALID_HANDLE_VALUE) {
        g_out = out;
    } else if (console) {
        if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
        out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                          nullptr, OPEN_EXISTING, 0, nullptr);
        if (out != INVALID_HANDLE_VALUE) g_out = out;
    }
}

void Log(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);

    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[1100];
    const int length = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu]  %s\r\n",
                                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute,
                                now.wSecond, now.wMilliseconds, GetCurrentProcessId(), text);
    if (length <= 0) return;

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file) {
        fwrite(line, 1, static_cast<size_t>(length), g_file);
        fflush(g_file);
    }
    if (g_out) {
        DWORD written = 0;
        WriteFile(g_out, line, static_cast<DWORD>(length), &written, nullptr);
    }
}

}  // namespace cameratunnel
