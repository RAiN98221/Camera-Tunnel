// VMCI listener: streams the camera to one guest connection at a time.
#pragma once

#include "common/log.h"
#include "common/vmci_socket.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace cameratunnel {

class HostStatus;

class Server {
public:
    // Reports what it does to status, which must outlive it.
    Server(HostStatus& status, std::wstring cameraName, bool paused);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Starts listening on kVmciPort. False if the VMCI socket cannot be opened.
    bool Start();
    void Stop();

    // While paused every request from the VM is refused with Status::Paused.
    // Pausing ends the current stream and waits for the camera to close, but
    // not for ever: if the camera driver does not answer within a few seconds
    // the call returns anyway and the camera closes as soon as the driver does.
    void SetPaused(bool paused);

    // Ends the current stream; the guest reconnects within a second and gets
    // the new camera.
    void SetCamera(const std::wstring& cameraName);

private:
    void AcceptLoop();
    void StartSession(SOCKET client);
    void WatchSession();
    void RunSession(SOCKET client);
    bool EndSession(DWORD waitMs);
    bool EndSessionLocked(DWORD waitMs);
    bool Rest(DWORD ms);

    // Runs one blocking socket operation of the session thread. Returns false
    // without running it once the session has been told to end. limitMs is
    // how long it may take: the VM decides how fast it reads and whether it
    // sends its request at all, so an operation that runs longer is taken as
    // a VM that has stopped, and the accept thread ends the session
    // (WatchSession). Without that a VM could keep the camera open, and the
    // icon green, for as long as it liked by asking for the stream and never
    // reading it.
    template <typename Io>
    bool SessionIo(DWORD limitMs, Io io) {
        {
            std::lock_guard<std::mutex> lock(ioMutex_);
            if (endSession_) return false;
            inIo_ = true;
            ioStartedMs_ = GetTickCount64();
            ioLimitMs_ = limitMs;
        }
        const bool ok = io();
        std::lock_guard<std::mutex> lock(ioMutex_);
        inIo_ = false;
        return ok;
    }

    HostStatus& status_;
    std::mutex cameraMutex_;  // guards cameraName_
    std::wstring cameraName_;
    std::atomic<bool> paused_;

    // The accept thread opens, uses and closes the listening socket (Start
    // opens the first one, before the thread exists). Stopping only sets the
    // flag; every wait of that thread looks at it.
    SOCKET listener_ = INVALID_SOCKET;
    std::atomic<bool> stop_{false};
    std::thread acceptThread_;

    // What the VM decides the frequency of is logged at most once a minute.
    LogLimiter badRequestLog_;
    LogLimiter stalledLog_;
    LogLimiter listenLog_;

    // One session at a time. A new connection replaces the current one, so a
    // connection the guest abandoned (VM reset, crashed app) cannot block it.
    // sessionMutex_ guards starting and joining sessionThread_, which the
    // accept thread and the callers of SetPaused and SetCamera all do.
    std::mutex sessionMutex_;
    std::thread sessionThread_;
    HANDLE sessionDone_ = nullptr;  // manual-reset event: no session thread is running
    std::atomic<SOCKET> sessionSocket_{INVALID_SOCKET};

    // Ending a session. Closing the socket is what unblocks a send or receive,
    // but a closed socket's number can be given to the very next connection,
    // so the session thread must never touch it again afterwards. Hence:
    //  - every socket operation of the session goes through SessionIo, and the
    //    session notices endSession_ before its next one and closes the socket
    //    itself, which is how nearly every session ends;
    //  - the socket is closed from outside only as a last resort: when the
    //    session is still inside one operation half a second after it was asked
    //    to end, which means it is blocked there (a guest that stopped reading);
    //  - an operation can be several socket calls, and each of them looks at
    //    endSession_ first (the cancel flag of SendAll and RecvAll). By the time
    //    the socket is closed that flag has been set for half a second, so the
    //    call the session is blocked in is the last one it ever makes.
    // ioMutex_ guards inIo_, ioStartedMs_, ioLimitMs_, endAskedMs_ and the
    // setting of endSession_.
    std::mutex ioMutex_;
    bool inIo_ = false;
    ULONGLONG ioStartedMs_ = 0;  // when the operation the session is in began
    DWORD ioLimitMs_ = 0;        // how long it may take
    ULONGLONG endAskedMs_ = 0;
    std::atomic<bool> endSession_{false};
};

}  // namespace cameratunnel
