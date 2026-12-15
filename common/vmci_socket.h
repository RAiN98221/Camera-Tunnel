// Thin wrapper over Winsock and VMware's VMCI stream sockets.
#pragma once

#include <winsock2.h>
#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace cameratunnel {

inline constexpr unsigned int kVmciHostCid = 2;  // the host, as seen from a guest

// WSAStartup for the lifetime of the object.
class WinsockSession {
public:
    WinsockSession();
    ~WinsockSession();
    WinsockSession(const WinsockSession&) = delete;
    WinsockSession& operator=(const WinsockSession&) = delete;
    bool ok() const { return ok_; }

private:
    bool ok_ = false;
};

// VMCI address family, or -1 if the VMCI driver is not available.
int VmciFamily();

// This machine's context ID (2 on the host), or (unsigned)-1 on failure.
unsigned int VmciLocalCid();

// bufferBytes sets the socket's queue size (0 keeps the 64 KB default). It
// must be set before listen/connect, which is why it is a parameter here.
// Both return INVALID_SOCKET on failure; WSAGetLastError() has the reason.
SOCKET VmciListen(unsigned int port, uint64_t bufferBytes);
SOCKET VmciConnect(unsigned int cid, unsigned int port, uint64_t bufferBytes);

// Queue size actually in effect, or 0 if it cannot be read.
uint64_t VmciBufferBytes(SOCKET s);

// Send or receive exactly size bytes. False on error or when the peer closed.
bool SendAll(SOCKET s, const void* data, size_t size);
bool RecvAll(SOCKET s, void* data, size_t size);

}  // namespace cameratunnel
