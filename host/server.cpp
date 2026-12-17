#include "host/server.h"

#include "common/log.h"
#include "common/protocol.h"
#include "host/capture.h"
#include "host/convert.h"
#include "host/status.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

namespace cameratunnel {

namespace {

// Room for a few 1080p frames in the socket queue.
constexpr uint64_t kSocketBufferBytes = 4ull * 1920 * 1080 * 3 / 2;

// How long a pause or a change of camera waits for the camera to close.
// Closing normally takes well under a second; a camera driver that has stopped
// answering must not freeze whoever asked.
constexpr DWORD kCommandWaitMs = 3000;

// How long a session that was asked to end gets to finish by itself before its
// socket is closed under it (see the notes on ending a session in server.h).
constexpr ULONGLONG kEndGraceMs = 500;

// How long the VM gets for its part of a socket operation before the session
// is ended (see SessionIo in server.h). The request follows the connection at
// once, and a VM that is reading takes a frame within milliseconds: the
// socket's queue holds several. Five seconds without room for one more means
// the VM has stopped reading, or has been suspended; it finds the connection
// closed when it carries on and asks again.
constexpr DWORD kRequestWaitMs = 2000;
constexpr DWORD kSendWaitMs = 5000;

// How often the accept thread looks at the stop flag and at the session.
constexpr DWORD kAcceptStepMs = 500;

// Pause before the port is opened again after its socket went wrong.
constexpr DWORD kReopenAfterMs = 1000;

// Non-blocking, so that accept() returns instead of waiting for the next
// connection if the one that was waiting has gone again.
// Not blocking, so that accepting a connection that has already gone again
// cannot hold the accept thread. A socket that cannot be switched is not used:
// with it, stopping the program could wait for the VM.
SOCKET OpenListener() {
    const SOCKET listener = VmciListen(kVmciPort, kSocketBufferBytes);
    if (listener == INVALID_SOCKET) return INVALID_SOCKET;
    u_long nonBlocking = 1;
    if (ioctlsocket(listener, FIONBIO, &nonBlocking) != 0) {
        const int error = WSAGetLastError();
        closesocket(listener);
        WSASetLastError(error);
        return INVALID_SOCKET;
    }
    return listener;
}

void CloseSocket(std::atomic<SOCKET>& socket) {
    const SOCKET s = socket.exchange(INVALID_SOCKET);
    if (s != INVALID_SOCKET) closesocket(s);
}

int64_t Now100ns() {
    LARGE_INTEGER counter;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return counter.QuadPart / frequency.QuadPart * 10'000'000 +
           counter.QuadPart % frequency.QuadPart * 10'000'000 / frequency.QuadPart;
}

// True once the guest has closed its end. The guest sends nothing after
// Hello, so a readable socket means a close (or stray bytes, which are dropped).
bool PeerClosed(SOCKET s, const std::atomic<bool>& cancel) {
    fd_set readable;
    FD_ZERO(&readable);
#pragma warning(suppress : 4127)  // constant condition inside the FD_SET macro
    FD_SET(s, &readable);
    timeval noWait{0, 0};
    const int ready = select(0, &readable, nullptr, nullptr, &noWait);
    if (ready == 0) return false;
    if (ready < 0 || cancel) return true;
    char byte;
    return recv(s, &byte, 1, 0) <= 0;
}

// The newest converted frame, handed from the capture callback to the sender.
struct FrameSlot {
    std::mutex mutex;
    std::condition_variable arrived;
    std::vector<uint8_t> frame;
    uint64_t sequence = 0;
    int64_t time100ns = 0;
    bool fresh = false;
};

}  // namespace

Server::Server(HostStatus& status, std::wstring cameraName, bool paused)
    : status_(status), cameraName_(std::move(cameraName)), paused_(paused),
      sessionDone_(CreateEventW(nullptr, TRUE, TRUE, nullptr)) {}

Server::~Server() {
    Stop();
    if (sessionDone_) CloseHandle(sessionDone_);
}

bool Server::Start() {
    if (!sessionDone_) {
        Log("cannot create the session event (error %lu)", GetLastError());
        return false;
    }
    if (acceptThread_.joinable()) return true;  // started already
    listener_ = OpenListener();
    if (listener_ == INVALID_SOCKET) {
        Log("cannot listen on VMCI port %u (WSA error %d, VMCI family %d)", kVmciPort,
            WSAGetLastError(), VmciFamily());
        return false;
    }
    Log("listening on VMCI port %u for the VM; camera \"%s\"%s", kVmciPort,
        Utf8(cameraName_).c_str(), paused_ ? "; paused" : "");
    stop_ = false;
    acceptThread_ = std::thread([this] { AcceptLoop(); });
    return true;
}

void Server::Stop() {
    stop_ = true;  // the accept thread sees it within a tenth of a second and closes the port
    if (acceptThread_.joinable()) acceptThread_.join();
    EndSession(INFINITE);
}

void Server::SetPaused(bool paused) {
    // The flag first: a session that starts from here on sees it and refuses,
    // and the one running now is ended below.
    paused_ = paused;
    if (!paused) {
        Log("resumed: the VM can use the camera again");
    } else if (EndSession(kCommandWaitMs)) {
        Log("paused: the camera is closed and the VM is refused until resumed");
    } else {
        Log("paused: nothing more is sent to the VM, but the camera driver has not let go of "
            "the camera yet; it closes as soon as the driver answers");
    }
}

void Server::SetCamera(const std::wstring& cameraName) {
    {
        std::lock_guard<std::mutex> lock(cameraMutex_);
        if (cameraName_ == cameraName) return;
        cameraName_ = cameraName;
    }
    Log("camera changed to \"%s\"", Utf8(cameraName).c_str());
    EndSession(kCommandWaitMs);
}

// The accept thread. Never a bare accept(): that could only be interrupted by
// closing the socket from another thread. It waits in short steps instead,
// and between them looks at the stop flag and at the session that is running.
void Server::AcceptLoop() {
    bool troubleSaid = false;  // a failure was logged and "listening again" has not been since
    while (!stop_) {
        // First, and also while the port cannot be opened: a session that is
        // running is looked after whatever happens to the listening socket.
        WatchSession();
        if (listener_ == INVALID_SOCKET) {
            listener_ = OpenListener();
            if (listener_ == INVALID_SOCKET) {
                const int error = WSAGetLastError();
                if (listenLog_.Allow()) {
                    Log("cannot listen on VMCI port %u (WSA error %d); trying again every second "
                        "(reported at most once a minute)",
                        kVmciPort, error);
                    troubleSaid = true;
                }
                Rest(kReopenAfterMs);
                continue;
            }
            // Only after a failure that was logged, so that a port that keeps
            // failing cannot fill the log with this line either.
            if (troubleSaid) Log("listening on VMCI port %u again", kVmciPort);
            troubleSaid = false;
        }
        const SocketWait wait = WaitReadable(listener_, kAcceptStepMs, &stop_);
        if (wait == SocketWait::TimedOut || wait == SocketWait::Cancelled) continue;
        SOCKET client = INVALID_SOCKET;
        int error = WSAGetLastError();
        if (wait == SocketWait::Readable) {
            client = accept(listener_, nullptr, nullptr);
            error = WSAGetLastError();
            if (client == INVALID_SOCKET && error == WSAEWOULDBLOCK) {
                Sleep(20);  // it came and went
                continue;
            }
        }
        if (client == INVALID_SOCKET) {
            // The wait or the accept failed: start again with a new socket.
            if (listenLog_.Allow()) {
                Log("waiting for the VM failed (WSA error %d); opening the port again (reported "
                    "at most once a minute)",
                    error);
                troubleSaid = true;
            }
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
            Rest(kReopenAfterMs);
            continue;
        }
        // An accepted socket takes over the listener's mode; the session is
        // written for a blocking one, and would take "not ready yet" for a
        // broken connection. If the socket cannot be switched the connection
        // is dropped; the guest connects again within a second.
        u_long blocking = 0;
        if (ioctlsocket(client, FIONBIO, &blocking) != 0) {
            if (listenLog_.Allow()) {
                Log("a connection from the VM could not be set up (WSA error %d); dropped "
                    "(reported at most once a minute)",
                    WSAGetLastError());
                troubleSaid = true;
            }
            closesocket(client);
            continue;
        }
        StartSession(client);
    }
    if (listener_ != INVALID_SOCKET) closesocket(listener_);
    listener_ = INVALID_SOCKET;
}

// Waits, looking at the stop flag. False if the server is stopping.
bool Server::Rest(DWORD ms) {
    const ULONGLONG until = GetTickCount64() + ms;
    while (!stop_ && GetTickCount64() < until) Sleep(50);
    return !stop_;
}

// Hands a new connection to a session thread of its own. The previous session
// has to be gone before the next one opens the camera. The wait is in short
// steps without the mutex, so a pause or a change of camera is never stuck
// behind it.
void Server::StartSession(SOCKET client) {
    for (;;) {
        {
            std::lock_guard<std::mutex> lock(sessionMutex_);
            if (EndSessionLocked(0)) {
                endSession_ = false;
                sessionSocket_ = client;
                ResetEvent(sessionDone_);
                sessionThread_ = std::thread([this, client] {
                    RunSession(client);
                    CloseSocket(sessionSocket_);
                    SetEvent(sessionDone_);
                });
                return;
            }
        }
        if (stop_) {
            closesocket(client);
            return;
        }
        WaitForSingleObject(sessionDone_, 100);
    }
}

// Looks at the running session, from the accept thread, about twice a second.
// A session whose socket operation has run past its limit is told to end: the
// VM has stopped reading, or never sent its request. One that was told to end
// earlier and has not is seen to again (its socket is closed once the grace
// time is over), and a thread that has finished is joined.
void Server::WatchSession() {
    std::lock_guard<std::mutex> lock(sessionMutex_);
    if (!sessionThread_.joinable()) return;
    bool stalled = false;
    bool ending = false;
    {
        std::lock_guard<std::mutex> io(ioMutex_);
        ending = endSession_;
        stalled = !ending && inIo_ && GetTickCount64() - ioStartedMs_ >= ioLimitMs_;
    }
    if (stalled && stalledLog_.Allow()) {
        Log("the VM has not taken what was sent to it, or sent no request, for some seconds; "
            "ending that connection and closing the camera (reported at most once a minute)");
    }
    if (stalled || ending || WaitForSingleObject(sessionDone_, 0) == WAIT_OBJECT_0) {
        EndSessionLocked(0);
    }
}

bool Server::EndSession(DWORD waitMs) {
    std::lock_guard<std::mutex> lock(sessionMutex_);
    return EndSessionLocked(waitMs);
}

// Tells the current session to end and waits up to waitMs for it. True once
// no session is running. Safe to call again after a false.
bool Server::EndSessionLocked(DWORD waitMs) {
    if (!sessionThread_.joinable()) return true;
    const ULONGLONG start = GetTickCount64();
    ULONGLONG asked = 0;
    {
        std::lock_guard<std::mutex> lock(ioMutex_);
        if (!endSession_) {
            endSession_ = true;
            endAskedMs_ = start;
        }
        asked = endAskedMs_;
    }
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const bool graceOver = now - asked >= kEndGraceMs;
        if (graceOver) {
            std::lock_guard<std::mutex> lock(ioMutex_);
            if (inIo_) CloseSocket(sessionSocket_);  // unblocks the send or receive it is stuck in
        }
        DWORD step = INFINITE;
        if (waitMs != INFINITE) {
            const ULONGLONG waited = now - start;
            step = waited >= waitMs ? 0 : static_cast<DWORD>(waitMs - waited);
        }
        if (!graceOver) {
            const ULONGLONG graceLeft = kEndGraceMs - (now - asked);
            if (step == INFINITE || graceLeft < step) step = static_cast<DWORD>(graceLeft);
        }
        if (WaitForSingleObject(sessionDone_, step) == WAIT_OBJECT_0) {
            sessionThread_.join();
            return true;
        }
        if (waitMs != INFINITE && GetTickCount64() - start >= waitMs) return false;
    }
}

void Server::RunSession(SOCKET client) {
    ComApartment com;

    Hello hello{};
    if (!SessionIo(kRequestWaitMs,
                   [&] { return RecvAll(client, &hello, sizeof hello, &endSession_); }) ||
        hello.magic != kMagic) {
        if (badRequestLog_.Allow()) {
            Log("VM connected but sent no valid request; dropped (reported at most once a minute)");
        }
        return;
    }
    Format reply{kMagic, 0, 0, 0, 0, 0};
    const auto sendReply = [&] {
        return SessionIo(kSendWaitMs,
                         [&] { return SendAll(client, &reply, sizeof reply, &endSession_); });
    };
    // The VM decides how often it asks, so a refusal is logged only when
    // `say` allows it.
    const auto refuse = [&](Status status, const char* why, bool say) {
        if (say) {
            Log("request for %ux%u at %u fps refused: %s", hello.width, hello.height, hello.fps, why);
        }
        reply.status = static_cast<uint32_t>(status);
        sendReply();
    };
    if (hello.version != kProtocolVersion) {
        refuse(Status::BadVersion,
               "protocol version mismatch; update both sides (reported at most once a minute)",
               badRequestLog_.Allow());
        return;
    }
    // Logged once per episode, not once per retry: the guest asks every second
    // for as long as an app in the VM keeps the camera open.
    const auto refusePaused = [&] {
        if (status_.AskedWhilePaused()) {
            Log("the VM asked for the camera while paused; refusing until resumed");
        }
        reply.status = static_cast<uint32_t>(Status::Paused);
        sendReply();
    };
    if (paused_) {
        refusePaused();
        return;
    }
    const uint32_t width = hello.width;
    const uint32_t height = hello.height;
    const uint32_t fps = hello.fps;
    // Only the sizes the guest camera offers. Every buffer below is made for
    // the size asked for, and the scaler is only ever tried with these.
    if (!IsVideoSize(width, height) || fps != kVideoFps) {
        refuse(Status::UnsupportedFormat,
               "not a size and rate the camera in the VM offers (reported at most once a minute)",
               badRequestLog_.Allow());
        return;
    }

    // Three same-sized buffers rotate: the capture callback converts into `back`
    // and swaps it into the slot; the sender swaps the slot's into `outgoing`.
    // Nothing is copied, and a slow guest just causes frames to be overwritten.
    const size_t frameBytes = Nv12Bytes(width, height);
    FrameSlot slot;
    slot.frame.resize(frameBytes);
    std::vector<uint8_t> back(frameBytes);
    std::vector<uint8_t> outgoing(frameBytes);

    // The camera delivers the size it likes; the scaler turns each frame into
    // the size the VM asked for. Used on the capture callback thread only.
    FrameScaler scaler;

    std::wstring cameraName;
    {
        std::lock_guard<std::mutex> lock(cameraMutex_);
        cameraName = cameraName_;
    }
    // From here on the status is told every step: the camera is about to be
    // opened, and whatever happens next it hears how that ended (status.h).
    status_.CameraOpening();
    Capture capture;  // declared after the buffers so it stops before they go
    const Status started = capture.Start(cameraName, width, height, fps,
        [&](const RawFrame& raw) {
            scaler.Convert(raw.data, raw.stride, raw.bottomUp, raw.width, raw.height,
                           static_cast<int>(width), static_cast<int>(height), back.data());
            {
                std::lock_guard<std::mutex> lock(slot.mutex);
                slot.frame.swap(back);
                ++slot.sequence;
                slot.time100ns = Now100ns();
                slot.fresh = true;
            }
            slot.arrived.notify_one();
        });
    if (started != Status::Ok) {
        if (endSession_ || paused_) {
            // Ended, replaced or paused meanwhile: that the camera did not
            // open no longer matters, and the user who has just pressed Pause
            // is not told about it. Nothing is sent; the guest finds the
            // connection closed and asks again within a second.
            status_.CameraNotOpened();
            return;
        }
        // Once per episode: the guest asks again every second for as long as
        // an app in the VM wants the camera.
        const bool news = status_.CameraProblem();
        refuse(started,
               started == Status::UnsupportedFormat
                   ? "the camera does not deliver 32-bit RGB (not repeated while the VM keeps asking)"
                   : "the camera could not be opened (not repeated while the VM keeps asking)",
               news);
        return;
    }
    // The camera is open. The status hears of it now and not when the first
    // frame goes out, so that the icon shows every time the camera was on,
    // also when the request is given up before anything is sent. It hears of
    // the end only once the camera is closed.
    status_.StreamStarted(width, height, static_cast<uint32_t>(capture.width()),
                          static_cast<uint32_t>(capture.height()), paused_);
    const auto closeCamera = [&] {
        capture.Stop();
        status_.StreamEnded();
    };
    if (endSession_ || paused_) {
        // Ended, replaced or paused while the camera was opening. Nothing is
        // sent: the guest finds the connection closed and asks again within a
        // second.
        closeCamera();
        return;
    }

    reply = Format{kMagic, static_cast<uint32_t>(Status::Ok), width, height, fps, kFourccNV12};
    if (!sendReply()) {
        closeCamera();
        if (badRequestLog_.Allow()) {
            Log("VM disconnected before the stream started; camera closed (reported at most "
                "once a minute)");
        }
        return;
    }
    if (capture.width() == static_cast<int>(width) && capture.height() == static_cast<int>(height)) {
        Log("camera opened; streaming %ux%u at %u fps to the VM", width, height, fps);
    } else {
        Log("camera opened; streaming %ux%u at %u fps to the VM, scaled from the camera's %dx%d",
            width, height, fps, capture.width(), capture.height());
    }

    uint64_t sent = 0;
    uint64_t captured = 0;
    uint64_t rateSince = GetTickCount64();  // frames sent per second, for the status
    uint32_t rateFrames = 0;
    while (!endSession_) {
        const uint64_t now = GetTickCount64();
        if (now - rateSince >= 1000) {
            status_.StreamRate(static_cast<uint32_t>(rateFrames * 10'000ull / (now - rateSince)));
            rateSince = now;
            rateFrames = 0;
        }
        FrameHeader header{kMagic, static_cast<uint32_t>(frameBytes), 0, 0};
        {
            std::unique_lock<std::mutex> lock(slot.mutex);
            const bool fresh = slot.arrived.wait_for(lock, std::chrono::seconds(1),
                                                     [&] { return slot.fresh; });
            captured = slot.sequence;
            if (!fresh) {
                lock.unlock();
                if (SessionIo(kSendWaitMs, [&] { return PeerClosed(client, endSession_); })) break;
                continue;  // camera stalled; keep waiting
            }
            slot.frame.swap(outgoing);
            slot.fresh = false;
            header.sequence = slot.sequence;
            header.hostTime100ns = slot.time100ns;
        }
        if (!SessionIo(kSendWaitMs, [&] {
                return SendAll(client, &header, sizeof header, &endSession_) &&
                       SendAll(client, outgoing.data(), outgoing.size(), &endSession_);
            })) {
            break;
        }
        ++sent;
        ++rateFrames;
    }

    closeCamera();
    Log("stream ended; camera closed (sent %llu of %llu captured frames)",
        static_cast<unsigned long long>(sent), static_cast<unsigned long long>(captured));
}

}  // namespace cameratunnel
