#include "common/log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace cameratunnel {

namespace {

std::mutex g_mutex;
std::wstring g_path;            // empty: no file
HANDLE g_out = nullptr;
ULONGLONG g_moveTriedMs = 0;    // when the file was last moved aside, or tried to be; 0: never

constexpr long long kMaxLogBytes = 1024 * 1024;     // above this the file is moved to .old
constexpr long long kStopLogBytes = 4 * kMaxLogBytes;  // above this nothing more is written
constexpr ULONGLONG kMoveAgainMs = 10'000;

// The file is opened for each line and closed again. More than one process
// writes to the same log (the two Windows camera services both load the
// camera DLL; two copies of a program can run), and a process that kept the
// file open would keep hold of it after another one had moved it to .old:
// that one could then never be replaced, and the log would stop for good at
// its limit. Opened this way a line always goes to whatever file has the name
// now, a file that could not be opened is simply tried again at the next
// line, and nothing here stands in the way of a move.
//
// Append only: every write lands at the end of the file, whoever else writes.
// `extra` adds the right to rename it. A link, a folder, or a file that has a
// second name somewhere else is not written to: the line could land in
// another file than the one meant.
HANDLE OpenLocked(DWORD extra) {
    const HANDLE file =
        CreateFileW(g_path.c_str(), FILE_APPEND_DATA | extra,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return file;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0 ||
        info.nNumberOfLinks > 1) {
        CloseHandle(file);
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

long long SizeOf(HANDLE file) {
    LARGE_INTEGER size{};
    return GetFileSizeEx(file, &size) ? size.QuadPart : 0;
}

// Gives the open file the name it has now plus ".old", in the folder it is in.
bool RenameToOld(HANDLE file) {
    const size_t slash = g_path.find_last_of(L"\\/");
    const std::wstring name = (slash == std::wstring::npos ? g_path : g_path.substr(slash + 1)) + L".old";
    const DWORD nameBytes = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::vector<BYTE> buffer(sizeof(FILE_RENAME_INFO) + nameBytes);
    auto* rename = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
    rename->ReplaceIfExists = TRUE;
    rename->RootDirectory = nullptr;  // with a bare name: the folder the file is in
    rename->FileNameLength = nameBytes;
    memcpy(rename->FileName, name.data(), nameBytes);
    return SetFileInformationByHandle(file, FileRenameInfo, rename,
                                      static_cast<DWORD>(buffer.size())) != 0;
}

// The open file is too big: it becomes path.old, and the next open starts a
// new one. The open file itself is renamed, not whatever has its name by now:
// two processes that find it too big at the same moment then move the same
// file, and neither moves the other's new one over the old.
void MoveAsideLocked(HANDLE file) {
    const ULONGLONG now = GetTickCount64();
    if (g_moveTriedMs != 0 && now - g_moveTriedMs < kMoveAgainMs) return;
    g_moveTriedMs = now == 0 ? 1 : now;
    if (RenameToOld(file)) return;
    // An .old that somebody is reading cannot be replaced, but it can be
    // deleted (it goes when the reader lets go), and its name is free at once.
    if (DeleteFileW((g_path + L".old").c_str())) RenameToOld(file);
}

}  // namespace

void LogOpen(const std::wstring& path, bool console) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_path = path;
    g_moveTriedMs = 0;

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

void LogClose() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_out = nullptr;
    g_path.clear();
}

void Log(const char* format, ...) {
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    text[sizeof text - 1] = '\0';

    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[1100];
    int length = snprintf(line, sizeof line, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu]  %s\r\n",
                          now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                          now.wMilliseconds, GetCurrentProcessId(), text);
    if (length <= 0) return;
    if (length >= static_cast<int>(sizeof line)) length = static_cast<int>(sizeof line) - 1;

    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_path.empty()) {
        // With the right to rename it, if that can be had: it cannot while
        // another program has the file open in a way that forbids a move. The
        // file is then written to as it is, up to the second limit.
        HANDLE file = OpenLocked(DELETE);
        if (file == INVALID_HANDLE_VALUE) {
            file = OpenLocked(0);
        } else if (SizeOf(file) > kMaxLogBytes) {
            MoveAsideLocked(file);
            CloseHandle(file);
            file = OpenLocked(0);  // the new file, or the same one if it could not be moved
        }
        if (file != INVALID_HANDLE_VALUE) {
            if (SizeOf(file) <= kStopLogBytes) {
                DWORD written = 0;
                WriteFile(file, line, static_cast<DWORD>(length), &written, nullptr);
            }
            CloseHandle(file);
        }
    }
    if (g_out) {
        DWORD written = 0;
        WriteFile(g_out, line, static_cast<DWORD>(length), &written, nullptr);
    }
}

std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}

bool LogLimiter::Allow() {
    unsigned long long now = GetTickCount64();
    if (now == 0) now = 1;
    unsigned long long last = last_.load();
    for (;;) {
        if (last != 0 && now - last < everyMs_) return false;
        if (last_.compare_exchange_weak(last, now)) return true;
    }
}

}  // namespace cameratunnel
