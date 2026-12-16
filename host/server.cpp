#include "host/server.h"

#include "common/protocol.h"
#include "host/capture.h"
#include "host/convert.h"
#include "common/log.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>
#include <vector>

namespace cameratunnel {

namespace {

// Room for a few 1080p frames in the socket queue.
constexpr uint64_t kSocketBufferBytes = 4ull * 1920 * 1080 * 3 / 2;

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
bool PeerClosed(SOCKET s) {
    fd_set readable;
    FD_ZERO(&readable);
#pragma warning(suppress : 4127)  // constant condition inside the FD_SET macro
    FD_SET(s, &readable);
    timeval noWait{0, 0};
    const int ready = select(0, &readable, nullptr, nullptr, &noWait);
    if (ready == 0) return false;
    if (ready < 0) return true;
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

Server::Server(std::wstring cameraName) : cameraName_(std::move(cameraName)) {}

Server::~Server() {
    Stop();
}

bool Server::Start() {
    const SOCKET listener = VmciListen(kVmciPort, kSocketBufferBytes);
    if (listener == INVALID_SOCKET) {
        Log("cannot listen on VMCI port %u (WSA error %d, VMCI family %d)", kVmciPort,
            WSAGetLastError(), VmciFamily());
        return false;
    }
    listener_ = listener;
    Log("listening on VMCI port %u for the VM; camera \"%ls\"", kVmciPort, cameraName_.c_str());
    acceptThread_ = std::thread([this] { AcceptLoop(); });
    return true;
}

void Server::Stop() {
    CloseSocket(listener_);  // unblocks accept()
    if (acceptThread_.joinable()) acceptThread_.join();
    EndSession();
}

void Server::AcceptLoop() {
    for (;;) {
        const SOCKET listener = listener_.load();
        if (listener == INVALID_SOCKET) return;
        const SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            if (listener_.load() == INVALID_SOCKET) return;  // Stop() closed it
            Log("accept failed (WSA error %d)", WSAGetLastError());
            Sleep(1000);
            continue;
        }
        EndSession();
        endSession_ = false;
        sessionSocket_ = client;
        sessionThread_ = std::thread([this, client] {
            RunSession(client);
            CloseSocket(sessionSocket_);
        });
    }
}

void Server::EndSession() {
    endSession_ = true;
    CloseSocket(sessionSocket_);  // unblocks a send or receive in progress
    if (sessionThread_.joinable()) sessionThread_.join();
}

void Server::RunSession(SOCKET client) {
    ComApartment com;

    Hello hello{};
    if (!RecvAll(client, &hello, sizeof hello) || hello.magic != kMagic) {
        Log("VM connected but sent no valid request; dropped");
        return;
    }
    Format reply{kMagic, 0, 0, 0, 0, 0};
    const auto refuse = [&](Status status, const char* why) {
        Log("request for %ux%u at %u fps refused: %s", hello.width, hello.height, hello.fps, why);
        reply.status = static_cast<uint32_t>(status);
        SendAll(client, &reply, sizeof reply);
    };
    if (hello.version != kProtocolVersion) {
        refuse(Status::BadVersion, "protocol version mismatch; update both sides");
        return;
    }
    const uint32_t width = hello.width;
    const uint32_t height = hello.height;
    const uint32_t fps = hello.fps;
    if (width < 2 || height < 2 || width % 2 != 0 || height % 2 != 0 || width > 3840 ||
        height > 2160 || fps < 1 || fps > 60) {
        refuse(Status::UnsupportedFormat, "size or rate out of range");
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

    Capture capture;  // declared after the buffers so it stops before they go
    const Status started = capture.Start(cameraName_, width, height, fps,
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
        refuse(started, started == Status::UnsupportedFormat
                            ? "the camera does not deliver 32-bit RGB"
                            : "the camera could not be opened");
        return;
    }

    reply = Format{kMagic, static_cast<uint32_t>(Status::Ok), width, height, fps, kFourccNV12};
    if (!SendAll(client, &reply, sizeof reply)) {
        Log("VM disconnected before the stream started");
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
    while (!endSession_) {
        FrameHeader header{kMagic, static_cast<uint32_t>(frameBytes), 0, 0};
        {
            std::unique_lock<std::mutex> lock(slot.mutex);
            const bool fresh = slot.arrived.wait_for(lock, std::chrono::seconds(1),
                                                     [&] { return slot.fresh; });
            captured = slot.sequence;
            if (!fresh) {
                lock.unlock();
                if (PeerClosed(client)) break;
                continue;  // camera stalled; keep waiting
            }
            slot.frame.swap(outgoing);
            slot.fresh = false;
            header.sequence = slot.sequence;
            header.hostTime100ns = slot.time100ns;
        }
        if (!SendAll(client, &header, sizeof header) ||
            !SendAll(client, outgoing.data(), outgoing.size())) {
            break;
        }
        ++sent;
    }

    capture.Stop();
    Log("stream ended; camera closed (sent %llu of %llu captured frames)",
        static_cast<unsigned long long>(sent), static_cast<unsigned long long>(captured));
}

}  // namespace cameratunnel
