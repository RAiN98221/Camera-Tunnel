// Transport test for Camera Tunnel (plan step 2). Throwaway.
//
//   vmci-spike host [seconds]    on the host: accept guests and push fake
//                                1080p NV12 frames at full speed
//   vmci-spike guest [logfile]   in the VM: connect to the host, receive,
//                                report MB/s (also appended to logfile)
//
// It answers two questions: is the channel fast enough for 1080p30
// (93 MB/s), and can the LOCAL SERVICE account open a VMCI socket?
#include "common/protocol.h"
#include "common/vmci_socket.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace cameratunnel;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t kWidth = 1920;
constexpr uint32_t kHeight = 1080;
constexpr uint64_t kBufferBytes = 4ull * Nv12Bytes(kWidth, kHeight);

FILE* g_log = nullptr;

void Say(const char* format, ...) {
    char line[512];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    printf("%s\n", line);
    fflush(stdout);
    if (g_log) {
        fprintf(g_log, "%s\n", line);
        fflush(g_log);
    }
}

double SecondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

void SayWhoAmI() {
    char user[256] = "?";
    DWORD size = sizeof user;
    GetUserNameA(user, &size);
    Say("user: %s, VMCI family: %d, local CID: %u", user, VmciFamily(), VmciLocalCid());
}

int RunHost(double seconds) {
    SOCKET listener = VmciListen(kVmciPort, kBufferBytes);
    if (listener == INVALID_SOCKET) {
        Say("listen failed, WSA error %d", WSAGetLastError());
        return 1;
    }
    Say("listening on VMCI port %u; stop with Ctrl+C", kVmciPort);

    std::vector<uint8_t> payload(Nv12Bytes(kWidth, kHeight), 0x80);
    for (;;) {
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            Say("accept failed, WSA error %d", WSAGetLastError());
            return 1;
        }
        Say("guest connected, queue %llu bytes; sending for %.0f s",
            static_cast<unsigned long long>(VmciBufferBytes(client)), seconds);

        FrameHeader header{kMagic, static_cast<uint32_t>(payload.size()), 0, 0};
        const auto start = Clock::now();
        while (SecondsSince(start) < seconds) {
            if (!SendAll(client, &header, sizeof header) ||
                !SendAll(client, payload.data(), payload.size())) {
                Say("send failed, WSA error %d", WSAGetLastError());
                break;
            }
            ++header.sequence;
        }
        const double elapsed = SecondsSince(start);
        const double megabytes = header.sequence * static_cast<double>(payload.size()) / 1e6;
        Say("sent %llu frames, %.0f MB in %.2f s: %.0f MB/s, %.1f frames/s",
            static_cast<unsigned long long>(header.sequence), megabytes, elapsed,
            megabytes / elapsed, header.sequence / elapsed);
        shutdown(client, SD_SEND);
        closesocket(client);
    }
}

int RunGuest() {
    SOCKET s = VmciConnect(kVmciHostCid, kVmciPort, kBufferBytes);
    if (s == INVALID_SOCKET) {
        Say("RESULT: connect FAILED, WSA error %d", WSAGetLastError());
        return 1;
    }
    Say("connected to host, queue %llu bytes",
        static_cast<unsigned long long>(VmciBufferBytes(s)));

    std::vector<uint8_t> payload(kMaxPayloadBytes);
    uint64_t frames = 0;
    uint64_t bytes = 0;
    const auto start = Clock::now();
    for (;;) {
        FrameHeader header{};
        if (!RecvAll(s, &header, sizeof header)) break;  // host finished
        if (header.magic != kMagic || header.payloadBytes > kMaxPayloadBytes) {
            Say("RESULT: bad frame header after %llu frames",
                static_cast<unsigned long long>(frames));
            closesocket(s);
            return 1;
        }
        if (!RecvAll(s, payload.data(), header.payloadBytes)) break;
        ++frames;
        bytes += header.payloadBytes;
    }
    const double elapsed = SecondsSince(start);
    closesocket(s);
    if (frames == 0) {
        Say("RESULT: connected but received nothing");
        return 1;
    }
    Say("RESULT: OK, %llu frames, %.0f MB in %.2f s: %.0f MB/s, %.1f frames/s (need 93 MB/s, 30 frames/s)",
        static_cast<unsigned long long>(frames), bytes / 1e6, elapsed,
        bytes / 1e6 / elapsed, frames / elapsed);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const bool host = argc >= 2 && strcmp(argv[1], "host") == 0;
    const bool guest = argc >= 2 && strcmp(argv[1], "guest") == 0;
    if (!host && !guest) {
        printf("usage: vmci-spike host [seconds] | vmci-spike guest [logfile]\n");
        return 2;
    }
    if (guest && argc >= 3) fopen_s(&g_log, argv[2], "a");

    WinsockSession winsock;
    if (!winsock.ok()) {
        Say("RESULT: WSAStartup failed");
        return 1;
    }
    SayWhoAmI();
    if (host) return RunHost(argc >= 3 ? atof(argv[2]) : 5.0);
    return RunGuest();
}
