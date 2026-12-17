#include "host/pipe_client.h"

#include "common/files.h"
#include "host/settings.h"

#include <windows.h>
#include <aclapi.h>

#include <vector>

namespace cameratunnel {

namespace {

const wchar_t kPipeName[] = L"\\\\.\\pipe\\CameraTunnelHost";  // host/control.cpp
constexpr DWORD kMaxReply = 8192;  // a "get" reply is a few hundred bytes

class Handle {
public:
    explicit Handle(HANDLE handle = nullptr) : handle_(handle) {}
    ~Handle() {
        if (handle_ && handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return handle_; }
    bool ok() const { return handle_ && handle_ != INVALID_HANDLE_VALUE; }

private:
    HANDLE handle_;
};

// Whether the object's owner is the user this process runs as.
bool OwnedByMe(HANDLE object) {
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(object, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                        nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    bool mine = false;
    HANDLE token = nullptr;
    if (owner && OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD size = 0;
        if (GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size)) {
            mine = EqualSid(owner, reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid) != FALSE;
        }
        CloseHandle(token);
    }
    LocalFree(descriptor);
    return mine;
}

// Whether the process serving the pipe runs the installed program file.
bool ServedByInstalledCopy(HANDLE pipe) {
    ULONG processId = 0;
    if (!GetNamedPipeServerProcessId(pipe, &processId)) return false;
    const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
    if (!process.ok()) return false;
    std::vector<wchar_t> name(32768);
    DWORD length = static_cast<DWORD>(name.size());
    if (!QueryFullProcessImageNameW(process.get(), 0, name.data(), &length)) return false;
    return SameFile(std::wstring(name.data(), length), InstalledExePath());
}

// One overlapped read or write, waited for at most until `deadline`.
bool Transfer(HANDLE pipe, bool write, void* data, DWORD size, DWORD* done, ULONGLONG deadline) {
    OVERLAPPED operation{};
    const Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event.ok()) return false;
    operation.hEvent = event.get();
    const BOOL started = write ? WriteFile(pipe, data, size, nullptr, &operation)
                               : ReadFile(pipe, data, size, nullptr, &operation);
    if (!started && GetLastError() != ERROR_IO_PENDING) return false;
    const ULONGLONG now = GetTickCount64();
    const DWORD wait = now >= deadline ? 0 : static_cast<DWORD>(deadline - now);
    if (WaitForSingleObject(event.get(), wait) != WAIT_OBJECT_0) {
        CancelIo(pipe);
        GetOverlappedResult(pipe, &operation, done, TRUE);  // let the cancel finish before the buffer goes
        return false;
    }
    return GetOverlappedResult(pipe, &operation, done, FALSE) != FALSE;
}

bool ParseNumber(const std::string& text, uint32_t limit, uint32_t* value) {
    if (text.empty() || text.size() > 9) return false;
    uint32_t number = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        number = number * 10 + static_cast<uint32_t>(c - '0');
    }
    if (number > limit) return false;
    *value = number;
    return true;
}

}  // namespace

bool ParseHostReply(const std::string& reply, HostReport* report) {
    HostReport parsed;
    bool ok = false;
    bool ended = false;
    size_t start = 0;
    while (start < reply.size()) {
        const size_t end = reply.find('\n', start);
        if (end == std::string::npos) break;
        const std::string line = reply.substr(start, end - start);
        start = end + 1;
        if (line.empty()) {
            ended = true;
            break;
        }
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = line.substr(0, equals);
        const std::string value = line.substr(equals + 1);
        uint32_t number = 0;
        if (key == "ok") {
            ok = value == "1";
        } else if (key == "state") {
            if (value == "idle") parsed.state = HostReport::State::Idle;
            else if (value == "live") parsed.state = HostReport::State::Live;
            else if (value == "paused") parsed.state = HostReport::State::Paused;
            else if (value == "problem") parsed.state = HostReport::State::Problem;
        } else if (key == "recent") {
            parsed.recent = value == "1";
        } else if (key == "paused") {
            parsed.paused = value == "1";
        } else if (key == "autostart") {
            parsed.autostart = value == "1";
        } else if (key == "width" && ParseNumber(value, 100000, &number)) {
            parsed.width = number;
        } else if (key == "height" && ParseNumber(value, 100000, &number)) {
            parsed.height = number;
        } else if (key == "fps") {
            // "29.1"
            const size_t dot = value.find('.');
            uint32_t whole = 0, tenth = 0;
            if (dot != std::string::npos && ParseNumber(value.substr(0, dot), 1000, &whole) &&
                ParseNumber(value.substr(dot + 1), 9, &tenth) && dot + 2 == value.size()) {
                parsed.fpsTimes10 = whole * 10 + tenth;
            }
        }
    }
    if (!ok || !ended) return false;
    parsed.answered = true;
    *report = parsed;
    return true;
}

HostReport AskHost(unsigned long timeoutMs) {
    HostReport report;
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    HANDLE opened = INVALID_HANDLE_VALUE;
    for (;;) {
        opened = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (opened != INVALID_HANDLE_VALUE) break;
        // Busy with another client: one exchange takes a moment.
        if (GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() >= deadline) return report;
        WaitNamedPipeW(kPipeName, 200);
    }
    const Handle pipe(opened);
    if (!OwnedByMe(pipe.get())) return report;  // not this user's: nothing is sent to it

    char command[] = "get\n";
    DWORD done = 0;
    if (!Transfer(pipe.get(), true, command, 4, &done, deadline) || done != 4) return report;

    std::string reply;
    char buffer[1024];
    while (reply.size() < kMaxReply && reply.find("\n\n") == std::string::npos) {
        if (!Transfer(pipe.get(), false, buffer, sizeof buffer, &done, deadline) || done == 0) break;
        reply.append(buffer, done);
    }
    if (ParseHostReply(reply, &report)) report.installedCopy = ServedByInstalledCopy(pipe.get());
    return report;
}

}  // namespace cameratunnel
