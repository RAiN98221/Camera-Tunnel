#include "guest/camera/receiver.h"

#include "common/log.h"
#include "common/protocol.h"

#include <chrono>

namespace cameratunnel {

namespace {

constexpr uint64_t kSocketBufferBytes = 4ull * 1920 * 1080 * 3 / 2;
constexpr DWORD kRetryMs = 1000;
constexpr uint64_t kLiveWindowMs = 1000;
constexpr DWORD kStopGraceMs = 200;  // how long Stop lets the thread end by itself

void CloseSocket(std::atomic<SOCKET>& socket) {
    const SOCKET s = socket.exchange(INVALID_SOCKET);
    if (s != INVALID_SOCKET) closesocket(s);
}

}  // namespace

FrameReceiver::FrameReceiver() {
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

FrameReceiver::~FrameReceiver() {
    Stop();
    if (stopEvent_) CloseHandle(stopEvent_);
}

void FrameReceiver::Start(uint32_t width, uint32_t height, uint32_t fps) {
    Stop();
    width_ = width;
    height_ = height;
    fps_ = fps;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        latest_.assign(Nv12Bytes(width, height), 0);
        fresh_ = false;
    }
    lastFrameTick_ = 0;
    lastReport_.clear();
    ResetEvent(stopEvent_);
    stopping_ = false;
    thread_ = std::thread([this] { Run(); });
}

void FrameReceiver::Stop() {
    if (!thread_.joinable()) return;
    stopping_ = true;  // every socket call of the thread looks at this first
    SetEvent(stopEvent_);
    // While frames arrive the thread sees the flag within a frame's time and
    // ends by itself. Its socket is closed from here only if it has not: it
    // is then waiting in a receive for a host that sends nothing. Closing the
    // socket at once could hit the moment between two of the thread's calls,
    // and its next call would then use a number that may by now belong to
    // some other socket of the camera service.
    if (WaitForSingleObject(thread_.native_handle(), kStopGraceMs) != WAIT_OBJECT_0) {
        CloseSocket(socket_);
    }
    thread_.join();
}

bool FrameReceiver::TakeFrame(uint32_t timeoutMs, std::vector<uint8_t>& frame) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!arrived_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return fresh_; })) {
        return false;
    }
    if (frame.size() != latest_.size()) return false;
    latest_.swap(frame);
    fresh_ = false;
    return true;
}

bool FrameReceiver::Live() const {
    const uint64_t last = lastFrameTick_.load();
    return last != 0 && GetTickCount64() - last < kLiveWindowMs;
}

// Logs a connection state once, not once per retry.
void FrameReceiver::Report(const std::string& state) {
    if (state == lastReport_) return;
    lastReport_ = state;
    Log("receiver: %s", state.c_str());
}

void FrameReceiver::Run() {
    WinsockSession winsock;
    std::vector<uint8_t> back(Nv12Bytes(width_, height_));

    while (WaitForSingleObject(stopEvent_, 0) == WAIT_TIMEOUT) {
        const SOCKET s = winsock.ok() ? VmciConnect(kVmciHostCid, kVmciPort, kSocketBufferBytes)
                                      : INVALID_SOCKET;
        if (s == INVALID_SOCKET) {
            Report("host program not reachable (WSA error " + std::to_string(WSAGetLastError()) +
                   ", VMCI family " + std::to_string(VmciFamily()) + "); retrying every second");
        } else {
            socket_ = s;
            // Stop() sets the event before closing the socket, so either it
            // saw this socket or this check sees the event.
            if (WaitForSingleObject(stopEvent_, 0) == WAIT_TIMEOUT) Stream(s, back);
            CloseSocket(socket_);
        }
        if (WaitForSingleObject(stopEvent_, kRetryMs) != WAIT_TIMEOUT) break;
    }
}

// Runs one connection until it ends for any reason.
void FrameReceiver::Stream(SOCKET s, std::vector<uint8_t>& back) {
    const Hello hello{kMagic, kProtocolVersion, width_, height_, fps_};
    Format format{};
    if (!SendAll(s, &hello, sizeof hello, &stopping_) ||
        !RecvAll(s, &format, sizeof format, &stopping_) ||
        format.magic != kMagic) {
        Report("connected to the host but got no valid reply");
        return;
    }
    switch (static_cast<Status>(format.status)) {
        case Status::Ok:
            break;
        case Status::BadVersion:
            Report("the host program is a different version; update both sides");
            return;
        case Status::UnsupportedFormat:
            Report("the host camera cannot do " + std::to_string(width_) + "x" +
                   std::to_string(height_));
            return;
        case Status::CameraUnavailable:
            Report("the host could not open its camera (is NVIDIA Broadcast running?)");
            return;
        case Status::Paused:
            Report("the camera is paused on the host; waiting for it to be resumed");
            return;
        default:
            Report("the host refused with status " + std::to_string(format.status));
            return;
    }
    if (format.width != width_ || format.height != height_ || format.fourcc != kFourccNV12) {
        Report("the host offered a different format than requested");
        return;
    }
    Report("receiving " + std::to_string(width_) + "x" + std::to_string(height_) +
           " from the host");

    const uint32_t frameBytes = Nv12Bytes(width_, height_);
    for (;;) {
        FrameHeader header{};
        if (!RecvAll(s, &header, sizeof header, &stopping_)) break;
        if (header.magic != kMagic || header.payloadBytes != frameBytes) {
            Report("bad frame header from the host; reconnecting");
            return;
        }
        if (!RecvAll(s, back.data(), frameBytes, &stopping_)) break;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            latest_.swap(back);
            fresh_ = true;
        }
        lastFrameTick_ = GetTickCount64();
        arrived_.notify_one();
    }
    if (WaitForSingleObject(stopEvent_, 0) == WAIT_TIMEOUT) {
        Report("connection to the host ended; reconnecting");
    }
}

}  // namespace cameratunnel
