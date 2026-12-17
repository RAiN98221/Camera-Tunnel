#include "host/control.h"

#include "common/log.h"
#include "common/version.h"
#include "host/capture.h"
#include "host/engine.h"

#include <sddl.h>

#include <algorithm>
#include <vector>

namespace cameratunnel {

namespace {

const wchar_t kPipeName[] = L"\\\\.\\pipe\\CameraTunnelHost";
constexpr DWORD kMaxCommandBytes = 512;
constexpr DWORD kIoTimeoutMs = 2000;  // a client that stalls is dropped after this
constexpr DWORD kCreateAgainMs = 5000;  // pause before another try to create the pipe

// The signed-in user's SID as text, or empty.
std::wstring CurrentUserSid() {
    std::wstring sid;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return sid;
    alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size = 0;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size)) {
        LPWSTR text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER*>(buffer)->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

// One instance only, owned by and open to the signed-in user alone.
//  - The access list names that user and nobody else, so other accounts on
//    this PC cannot connect; the owner is set to the same user so a client
//    can check who it is talking to.
//  - PIPE_REJECT_REMOTE_CLIENTS: never reachable from another machine.
//  - The label (S:...) keeps out the user's own low-integrity programs, such
//    as a browser's sandboxed parts: without it they could connect for
//    reading and hold the one instance.
//  - FILE_FLAG_FIRST_PIPE_INSTANCE: creation fails if another program already
//    made a pipe with this name, instead of quietly joining it.
HANDLE CreatePipe() {
    const std::wstring sid = CurrentUserSid();
    if (sid.empty()) return INVALID_HANDLE_VALUE;
    const std::wstring sddl = L"O:" + sid + L"D:P(A;;GRGW;;;" + sid + L")S:(ML;;NWNR;;;ME)";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                              &descriptor, nullptr)) {
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES attributes{sizeof attributes, descriptor, FALSE};
    const HANDLE pipe = CreateNamedPipeW(
        kPipeName, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 4096,
        kMaxCommandBytes, 0, &attributes);
    const DWORD error = GetLastError();
    LocalFree(descriptor);
    SetLastError(error);
    return pipe;
}

// False if the bytes are not valid UTF-8.
bool FromUtf8(const std::string& text, std::wstring* out) {
    out->clear();
    if (text.empty()) return true;
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) return false;
    out->resize(static_cast<size_t>(size));
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        out->data(), size);
    return true;
}

const char* StateName(State state) {
    switch (state) {
        case State::Live: return "live";
        case State::Paused: return "paused";
        case State::CameraProblem: return "problem";
        default: return "idle";
    }
}

void Add(std::string& reply, const char* key, const std::string& value) {
    reply += key;
    reply += '=';
    reply += value;
    reply += '\n';
}

void Add(std::string& reply, const char* key, uint32_t value) {
    Add(reply, key, std::to_string(value));
}

}  // namespace

ControlPipe::ControlPipe(Engine& engine) : engine_(engine) {}

ControlPipe::~ControlPipe() {
    Stop();
}

bool ControlPipe::Start() {
    if (thread_.joinable()) return true;  // started already
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ioDone_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_ || !ioDone_) {
        Log("control pipe: cannot start (error %lu); the panel will not work", GetLastError());
        Stop();
        return false;
    }
    thread_ = std::thread([this] { Run(); });
    return true;
}

void ControlPipe::Stop() {
    if (stop_) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    engine_.SetPanelReachable(false);
    if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
    if (ioDone_) CloseHandle(ioDone_);
    if (stop_) CloseHandle(stop_);
    pipe_ = INVALID_HANDLE_VALUE;
    ioDone_ = nullptr;
    stop_ = nullptr;
}

// Waits for the pipe operation that was just started and returned
// ERROR_IO_PENDING. False if it failed, took longer than timeoutMs or Stop()
// was called; the operation is then cancelled and no longer running.
bool ControlPipe::Finish(OVERLAPPED& operation, DWORD timeoutMs, DWORD* bytes) {
    const HANDLE handles[] = {stop_, ioDone_};
    if (WaitForMultipleObjects(2, handles, FALSE, timeoutMs) != WAIT_OBJECT_0 + 1) {
        CancelIoEx(pipe_, &operation);
        GetOverlappedResult(pipe_, &operation, bytes, TRUE);  // until the cancel has landed
        return false;
    }
    return GetOverlappedResult(pipe_, &operation, bytes, FALSE) != 0;
}

// Reads up to the first line feed. False if the client sends too much, too
// slowly, or closes first.
bool ControlPipe::ReadCommand(OVERLAPPED& operation, std::string* line) {
    line->clear();
    const ULONGLONG deadline = GetTickCount64() + kIoTimeoutMs;
    while (line->size() < kMaxCommandBytes) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return false;
        char buffer[kMaxCommandBytes];
        const DWORD room = kMaxCommandBytes - static_cast<DWORD>(line->size());
        DWORD got = 0;
        ResetEvent(ioDone_);
        if (!ReadFile(pipe_, buffer, room, &got, &operation)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            if (!Finish(operation, static_cast<DWORD>(deadline - now), &got)) return false;
        }
        if (got == 0) return false;
        line->append(buffer, got);
        const size_t end = line->find('\n');
        if (end != std::string::npos) {
            line->resize(end);
            if (!line->empty() && line->back() == '\r') line->pop_back();
            return true;
        }
    }
    return false;
}

// Disconnecting throws away what the client has not read yet, so the client
// is given a moment to read the reply and close its end first.
void ControlPipe::WaitForClientToClose(OVERLAPPED& operation) {
    char byte;
    DWORD got = 0;
    ResetEvent(ioDone_);
    if (!ReadFile(pipe_, &byte, 1, &got, &operation) && GetLastError() == ERROR_IO_PENDING) {
        Finish(operation, kIoTimeoutMs, &got);
    }
}

void ControlPipe::Run() {
    ComApartment com;  // listing cameras uses COM
    OVERLAPPED operation{};
    operation.hEvent = ioDone_;

    bool saidCannotCreate = false;
    while (WaitForSingleObject(stop_, 0) != WAIT_OBJECT_0) {
        if (pipe_ == INVALID_HANDLE_VALUE) {
            // This thread creates the pipe, and creates it again later if the
            // name was taken: by a copy of this program that is on its way
            // out, or by some other program for as long as that one runs.
            pipe_ = CreatePipe();
            if (pipe_ == INVALID_HANDLE_VALUE) {
                if (!saidCannotCreate) {
                    Log("control pipe: cannot create it (error %lu); the panel does not work "
                        "until it can be. Trying again every %lu seconds",
                        GetLastError(), kCreateAgainMs / 1000);
                    saidCannotCreate = true;
                }
                if (WaitForSingleObject(stop_, kCreateAgainMs) == WAIT_OBJECT_0) break;
                continue;
            }
            if (saidCannotCreate) Log("control pipe: created; the panel works again");
            saidCannotCreate = false;
            engine_.SetPanelReachable(true);
        }
        ResetEvent(ioDone_);
        DWORD unused = 0;
        if (!ConnectNamedPipe(pipe_, &operation)) {
            const DWORD error = GetLastError();
            if (error == ERROR_IO_PENDING) {
                if (!Finish(operation, INFINITE, &unused)) {
                    DisconnectNamedPipe(pipe_);
                    continue;  // stopping, or the connect failed
                }
            } else if (error != ERROR_PIPE_CONNECTED) {
                Log("control pipe: waiting for a client failed (error %lu)", error);
                DisconnectNamedPipe(pipe_);
                if (WaitForSingleObject(stop_, 1000) == WAIT_OBJECT_0) break;
                continue;
            }
        }

        std::string line;
        bool quit = false;
        if (ReadCommand(operation, &line)) {
            const std::string reply = Handle(line, &quit);
            DWORD written = 0;
            ResetEvent(ioDone_);
            bool sent = WriteFile(pipe_, reply.data(), static_cast<DWORD>(reply.size()), &written,
                                  &operation) != 0;
            if (!sent && GetLastError() == ERROR_IO_PENDING) {
                sent = Finish(operation, kIoTimeoutMs, &written);
            }
            if (sent) WaitForClientToClose(operation);
        }
        DisconnectNamedPipe(pipe_);
        if (quit) engine_.RequestQuit();
    }
}

std::string ControlPipe::Handle(const std::string& line, bool* quit) {
    std::wstring command;
    if (!FromUtf8(line, &command)) return Reply("the command is not valid UTF-8", false);

    const size_t space = command.find(L' ');
    const std::wstring verb = command.substr(0, space);
    const std::wstring argument = space == std::wstring::npos ? L"" : command.substr(space + 1);
    const bool isSwitch = argument == L"0" || argument == L"1";
    const bool on = argument == L"1";

    if (verb == L"get" && argument.empty()) return Reply(nullptr, false);
    if (verb == L"cameras" && argument.empty()) return Reply(nullptr, true);
    if (verb == L"pause" && isSwitch) {
        engine_.SetPaused(on);
        return Reply(nullptr, false);
    }
    if (verb == L"notify" && isSwitch) {
        engine_.SetNotifications(on);
        return Reply(nullptr, false);
    }
    if (verb == L"autostart" && isSwitch) {
        return Reply(engine_.SetAutostart(on) ? nullptr : "the sign-in entry could not be changed",
                     false);
    }
    if (verb == L"camera") {
        // The name is only ever compared with the names of the cameras that
        // exist; it is never used as a path or a command.
        if (!IsValidCameraName(argument) || !engine_.SetCamera(argument)) {
            return Reply("there is no camera with that name", true);
        }
        return Reply(nullptr, true);
    }
    if (verb == L"quit" && argument.empty()) {
        *quit = true;
        return Reply(nullptr, false);
    }
    return Reply("unknown command", false);
}

std::string ControlPipe::Reply(const char* error, bool withCameras) {
    const StatusSnapshot status = engine_.Snapshot();
    std::string reply;
    if (error) Add(reply, "error", error);
    else Add(reply, "ok", 1);
    Add(reply, "version", CAMERATUNNEL_VERSION_STRING);
    Add(reply, "state", StateName(status.state));
    Add(reply, "recent", status.recent ? 1u : 0u);
    Add(reply, "paused", status.paused ? 1u : 0u);
    Add(reply, "camera", Utf8(status.camera));
    Add(reply, "width", status.width);
    Add(reply, "height", status.height);
    Add(reply, "camera_width", status.cameraWidth);
    Add(reply, "camera_height", status.cameraHeight);
    Add(reply, "fps", std::to_string(status.fpsTimes10 / 10) + "." +
                          std::to_string(status.fpsTimes10 % 10));
    Add(reply, "live_seconds", status.liveSeconds);
    Add(reply, "notify", engine_.Notifications() ? 1u : 0u);
    Add(reply, "autostart", engine_.Autostart() ? 1u : 0u);
    if (withCameras) {
        const std::vector<std::wstring> cameras = engine_.Cameras();
        Add(reply, "cameras", static_cast<uint32_t>(cameras.size()));
        for (size_t i = 0; i < cameras.size(); ++i) {
            Add(reply, ("camera." + std::to_string(i)).c_str(), Utf8(cameras[i]));
        }
    }
    reply += '\n';  // the empty line that ends the reply
    return reply;
}

}  // namespace cameratunnel
