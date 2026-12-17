// Thin wrapper over Winsock and VMware's VMCI stream sockets.
#pragma once

#include <winsock2.h>
#include <windows.h>

#include <atomic>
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
// backlog is how many connections may wait to be accepted.
SOCKET VmciListen(unsigned int port, uint64_t bufferBytes, int backlog = 4);
SOCKET VmciConnect(unsigned int cid, unsigned int port, uint64_t bufferBytes);

// Queue size actually in effect, or 0 if it cannot be read.
uint64_t VmciBufferBytes(SOCKET s);

// Send or receive exactly size bytes. False on error or when the peer closed.
// They may take several socket calls. cancel, if given, is looked at before
// each one: once it is true no further call is made and the result is false.
// That is for a socket another thread may close: set the flag well before
// closing, and this thread never uses the socket's number again afterwards.
bool SendAll(SOCKET s, const void* data, size_t size, const std::atomic<bool>* cancel = nullptr);
bool RecvAll(SOCKET s, void* data, size_t size, const std::atomic<bool>* cancel = nullptr);

// Waits until the socket has something to read: data, a close by the peer,
// or, for a listening socket, a connection to accept. It waits with select()
// in steps of at most 100 ms and looks at cancel between them. Failed means
// select() itself failed, which is logged (once per process).
enum class SocketWait { Readable, TimedOut, Cancelled, Failed };
SocketWait WaitReadable(SOCKET s, DWORD timeoutMs, const std::atomic<bool>* cancel = nullptr);

// RecvAll with a limit on the whole wait, for a peer that may send nothing.
// False on timeout as well. The limit is never dropped: if the wait itself
// fails, so does this.
bool RecvAllWithin(SOCKET s, void* data, size_t size, DWORD timeoutMs,
                   const std::atomic<bool>* cancel = nullptr);

// Waits up to timeoutMs for the peer to close its end, reading and dropping
// anything it still sends. True if it closed. Closing straight after a send
// can lose the data on some transports; waiting for the reader first cannot.
bool WaitForPeerClose(SOCKET s, DWORD timeoutMs, const std::atomic<bool>* cancel = nullptr);

}  // namespace cameratunnel
