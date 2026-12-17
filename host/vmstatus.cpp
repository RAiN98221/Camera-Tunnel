#include "host/vmstatus.h"

#include "common/log.h"
#include "common/version.h"

#include <algorithm>

namespace cameratunnel {

namespace {

// A real query arrives at once. A connection that sends nothing must not keep
// the next one waiting for long: queries are answered one at a time.
constexpr DWORD kQueryWaitMs = 300;

// How long the reply is left for the VM to read before the connection is
// closed regardless.
constexpr DWORD kCloseWaitMs = 300;

// Connections that may wait their turn. The VM's tray asks every two seconds,
// so more than one waiting already means something else is connecting.
constexpr int kBacklog = 16;

// Pause before the port is opened again after it could not be opened or its
// socket went wrong.
constexpr DWORD kReopenAfterMs = 5000;

// The VM decides how often it connects, so what it does wrong is logged at
// most this often, or it could fill the log.
constexpr ULONGLONG kComplaintEveryMs = 60'000;

}  // namespace

StatusReply MakeStatusReply(const StatusSnapshot& snapshot) {
    StatusReply reply{};
    reply.magic = kMagic;
    reply.version = kStatusVersion;
    reply.hostVersion = VersionNumber(CAMERATUNNEL_VERSION_MAJOR, CAMERATUNNEL_VERSION_MINOR,
                                      CAMERATUNNEL_VERSION_PATCH);
    switch (snapshot.state) {
        case State::Live:
            if (snapshot.recent) {
                // Shown as live on the host for a while after a stream (see
                // StatusSnapshot::recent). The VM is told how it is: the
                // stream has ended.
                reply.state = static_cast<uint32_t>(HostState::Ready);
                break;
            }
            if (snapshot.paused) {
                // Paused, with a camera that has not closed yet: on the host
                // that is still "live", but nothing is sent to the VM.
                reply.state = static_cast<uint32_t>(HostState::Paused);
                break;
            }
            // Capped at what the asker accepts (InRange in common/status_query.cpp):
            // a reply outside it would read as no reply at all. The rate is
            // measured and can come out above the camera's nominal one.
            reply.state = static_cast<uint32_t>(HostState::Live);
            reply.width = std::min<uint32_t>(snapshot.width, kMaxStatusWidth);
            reply.height = std::min<uint32_t>(snapshot.height, kMaxStatusHeight);
            reply.fpsTimes10 = std::min<uint32_t>(snapshot.fpsTimes10, kMaxStatusFpsTimes10);
            break;
        case State::Paused:
            reply.state = static_cast<uint32_t>(HostState::Paused);
            break;
        case State::CameraProblem:
            reply.state = static_cast<uint32_t>(HostState::CameraProblem);
            break;
        case State::Idle:
            reply.state = static_cast<uint32_t>(HostState::Ready);
            break;
    }
    return reply;
}

VmStatusListener::VmStatusListener(const HostStatus& status) : status_(status) {}

VmStatusListener::~VmStatusListener() {
    Stop();
}

void VmStatusListener::Start() {
    if (thread_.joinable()) return;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void VmStatusListener::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void VmStatusListener::Run() {
    SOCKET listener = INVALID_SOCKET;
    bool saidCannotOpen = false;
    while (!stop_) {
        if (listener == INVALID_SOCKET) {
            listener = VmciListen(kVmciStatusPort, 0, kBacklog);
            if (listener == INVALID_SOCKET) {
                if (!saidCannotOpen) {
                    Log("cannot listen on VMCI port %u for status (WSA error %d); trying again "
                        "every %lu seconds. Until it works the VM's tray icon shows the host "
                        "program as not running",
                        kVmciStatusPort, WSAGetLastError(), kReopenAfterMs / 1000);
                    saidCannotOpen = true;
                }
                Rest(kReopenAfterMs);
                continue;
            }
            saidCannotOpen = false;
            // Non-blocking, so that accept() returns instead of waiting for the
            // next connection if the one that was waiting has gone again.
            // Without it the listener works as well; only that rare case
            // would hold it up until the next connection.
            u_long nonBlocking = 1;
            if (ioctlsocket(listener, FIONBIO, &nonBlocking) != 0) {
                LogRarely("the status socket cannot be made non-blocking");
            }
            Log("listening on VMCI port %u for the VM's status questions", kVmciStatusPort);
        }
        // Never a bare accept(): it could only be interrupted by closing the
        // socket from another thread.
        SOCKET client = INVALID_SOCKET;
        const SocketWait wait = WaitReadable(listener, 1000, &stop_);
        if (wait == SocketWait::TimedOut || wait == SocketWait::Cancelled) continue;
        if (wait == SocketWait::Readable) {
            client = accept(listener, nullptr, nullptr);
            if (client == INVALID_SOCKET && WSAGetLastError() == WSAEWOULDBLOCK) {
                Sleep(20);  // it came and went
                continue;
            }
        }
        if (client == INVALID_SOCKET) {
            // The wait or the accept failed: start again with a new socket.
            LogRarely("waiting for a status connection failed; opening the port again");
            closesocket(listener);
            listener = INVALID_SOCKET;
            Rest(kReopenAfterMs);
            continue;
        }
        // An accepted socket takes over the listener's mode; the exchange is
        // written for a blocking one (every receive follows a timed wait).
        u_long blocking = 0;
        ioctlsocket(client, FIONBIO, &blocking);
        Answer(client);
        closesocket(client);
    }
    if (listener != INVALID_SOCKET) closesocket(listener);
}

void VmStatusListener::Answer(SOCKET client) {
    switch (ReadStatusQuestion(client, kQueryWaitMs, &stop_)) {
        case StatusQuestion::Asked:
            // Answered whatever version the question has, in this program's
            // version: that is how a newer or older VM app can tell "different
            // version" from "not running" (common/protocol.h).
            SendStatusReply(client, MakeStatusReply(status_.Snapshot()), kCloseWaitMs, &stop_);
            break;
        case StatusQuestion::Nothing:
            if (!stop_) LogRarely("a status connection from the VM sent no complete question");
            break;
        case StatusQuestion::NotAQuestion:
            // No reply to something that does not speak the protocol.
            LogRarely("a status connection from the VM sent something that is not a question");
            break;
    }
}

// Waits, looking at the stop flag. False if the listener is stopping.
bool VmStatusListener::Rest(DWORD ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    while (!stop_ && GetTickCount64() < until) Sleep(50);
    return !stop_;
}
void VmStatusListener::LogRarely(const char* what) {
    const ULONGLONG now = GetTickCount64();
    if (lastComplaintMs_ != 0 && now - lastComplaintMs_ < kComplaintEveryMs) return;
    lastComplaintMs_ = now == 0 ? 1 : now;
    Log("status channel: %s (reported at most once a minute)", what);
}

}  // namespace cameratunnel
