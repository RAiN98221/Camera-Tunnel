#include "common/vmci_socket.h"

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

SOCKET VmciListen(unsigned int port, uint64_t bufferBytes) {
    SOCKET s = OpenStream(bufferBytes);
    if (s == INVALID_SOCKET) return s;
    sockaddr_vm addr = Address(VMADDR_CID_ANY, port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 ||
        listen(s, 4) != 0) {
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

bool SendAll(SOCKET s, const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    while (size > 0) {
        const int chunk = static_cast<int>(std::min<size_t>(size, 1u << 30));
        const int sent = send(s, p, chunk, 0);
        if (sent <= 0) return false;
        p += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

bool RecvAll(SOCKET s, void* data, size_t size) {
    char* p = static_cast<char*>(data);
    while (size > 0) {
        const int chunk = static_cast<int>(std::min<size_t>(size, 1u << 30));
        const int got = recv(s, p, chunk, 0);
        if (got <= 0) return false;
        p += got;
        size -= static_cast<size_t>(got);
    }
    return true;
}

}  // namespace cameratunnel
