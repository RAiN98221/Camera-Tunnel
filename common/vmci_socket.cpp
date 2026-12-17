#include "common/vmci_socket.h"

#include "common/log.h"

#pragma warning(push, 3)
#include <vmci_sockets.h>
#pragma warning(pop)

#include <algorithm>

namespace cameratunnel {

WinsockSession::WinsockSession() {
    WSADATA data{};
    ok_ = WSAStartup(MAKEWORD(2, 2), &data) == 0;
}

WinsockSession::~WinsockSession() {
    if (ok_) WSACleanup();
}

int VmciFamily() {
    static const int family = VMCISock_GetAFValue();
    return family;
}

unsigned int VmciLocalCid() {
    return VMCISock_GetLocalCID();
}

namespace {

SOCKET OpenStream(uint64_t bufferBytes) {
    const int family = VmciFamily();
    if (family < 0) {
        WSASetLastError(WSAEAFNOSUPPORT);
        return INVALID_SOCKET;
    }
    SOCKET s = socket(family, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return s;
    if (bufferBytes != 0) {
        // The maximum has to be raised first or the size is clamped to it.
        // Failure is not fatal: the stream still works with a small queue.
        unsigned long long value = bufferBytes;
        setsockopt(s, family, SO_VMCI_BUFFER_MAX_SIZE,
                   reinterpret_cast<const char*>(&value), sizeof value);
        setsockopt(s, family, SO_VMCI_BUFFER_SIZE,
                   reinterpret_cast<const char*>(&value), sizeof value);
    }
    return s;
}

sockaddr_vm Address(unsigned int cid, unsigned int port) {
    sockaddr_vm addr{};
    addr.svm_family = static_cast<sa_family_t>(VmciFamily());
    addr.svm_cid = cid;
    addr.svm_port = port;
    return addr;
}

void CloseKeepingError(SOCKET s) {
    const int error = WSAGetLastError();
    closesocket(s);
    WSASetLastError(error);
}

}  // namespace

SOCKET VmciListen(unsigned int port, uint64_t bufferBytes, int backlog) {
    SOCKET s = OpenStream(bufferBytes);
    if (s == INVALID_SOCKET) return s;
    sockaddr_vm addr = Address(VMADDR_CID_ANY, port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 ||
        listen(s, backlog) != 0) {
        CloseKeepingError(s);
        return INVALID_SOCKET;
    }
    return s;
}

SOCKET VmciConnect(unsigned int cid, unsigned int port, uint64_t bufferBytes) {
    SOCKET s = OpenStream(bufferBytes);
    if (s == INVALID_SOCKET) return s;
    sockaddr_vm addr = Address(cid, port);
    if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0) {
        CloseKeepingError(s);
        return INVALID_SOCKET;
    }
    return s;
}

uint64_t VmciBufferBytes(SOCKET s) {
    unsigned long long value = 0;
    int length = sizeof value;
    if (getsockopt(s, VmciFamily(), SO_VMCI_BUFFER_SIZE,
                   reinterpret_cast<char*>(&value), &length) != 0) {
        return 0;
    }
    return value;
}

bool SendAll(SOCKET s, const void* data, size_t size, const std::atomic<bool>* cancel) {
    const char* p = static_cast<const char*>(data);
    while (size > 0) {
        if (cancel && *cancel) return false;
        const int chunk = static_cast<int>(std::min<size_t>(size, 1u << 30));
        const int sent = send(s, p, chunk, 0);
        if (sent <= 0) return false;
        p += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

bool RecvAll(SOCKET s, void* data, size_t size, const std::atomic<bool>* cancel) {
    char* p = static_cast<char*>(data);
    while (size > 0) {
        if (cancel && *cancel) return false;
        const int chunk = static_cast<int>(std::min<size_t>(size, 1u << 30));
        const int got = recv(s, p, chunk, 0);
        if (got <= 0) return false;
        p += got;
        size -= static_cast<size_t>(got);
    }
    return true;
}

namespace {

SocketWait WaitReadableUntil(SOCKET s, ULONGLONG deadline, const std::atomic<bool>* cancel) {
    for (;;) {
        if (cancel && *cancel) return SocketWait::Cancelled;
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return SocketWait::TimedOut;
        const long stepMs = static_cast<long>(std::min<ULONGLONG>(deadline - now, 100));
        fd_set readable;
        FD_ZERO(&readable);
#pragma warning(suppress : 4127)  // constant condition inside the FD_SET macro
        FD_SET(s, &readable);
        timeval step{0, stepMs * 1000};
        const int ready = select(0, &readable, nullptr, nullptr, &step);
        if (ready > 0) return SocketWait::Readable;
        if (ready < 0) {
            static std::atomic<bool> logged{false};
            if (!logged.exchange(true)) {
                Log("select() failed on a socket (WSA error %d); waits with a time limit do "
                    "not work",
                    WSAGetLastError());
            }
            return SocketWait::Failed;
        }
    }
}

}  // namespace

SocketWait WaitReadable(SOCKET s, DWORD timeoutMs, const std::atomic<bool>* cancel) {
    return WaitReadableUntil(s, GetTickCount64() + timeoutMs, cancel);
}

bool RecvAllWithin(SOCKET s, void* data, size_t size, DWORD timeoutMs,
                   const std::atomic<bool>* cancel) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    char* p = static_cast<char*>(data);
    while (size > 0) {
        if (WaitReadableUntil(s, deadline, cancel) != SocketWait::Readable) return false;
        const int chunk = static_cast<int>(std::min<size_t>(size, 1u << 30));
        const int got = recv(s, p, chunk, 0);
        if (got <= 0) return false;
        p += got;
        size -= static_cast<size_t>(got);
    }
    return true;
}

bool WaitForPeerClose(SOCKET s, DWORD timeoutMs, const std::atomic<bool>* cancel) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        if (WaitReadableUntil(s, deadline, cancel) != SocketWait::Readable) return false;
        char dropped[64];
        if (recv(s, dropped, sizeof dropped, 0) <= 0) return true;
    }
}

}  // namespace cameratunnel
