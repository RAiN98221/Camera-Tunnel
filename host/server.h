// VMCI listener: streams the camera to one guest connection at a time.
#pragma once

#include "common/vmci_socket.h"

#include <atomic>
#include <string>
#include <thread>

namespace cameratunnel {

class Server {
public:
    explicit Server(std::wstring cameraName);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Starts listening on kVmciPort. False if the VMCI socket cannot be opened.
    bool Start();
    void Stop();

private:
    void AcceptLoop();
    void RunSession(SOCKET client);
    void EndSession();

    std::wstring cameraName_;
    std::atomic<SOCKET> listener_{INVALID_SOCKET};
    std::thread acceptThread_;

    // One session at a time. A new connection replaces the current one, so a
    // connection the guest abandoned (VM reset, crashed app) cannot block it.
    std::thread sessionThread_;
    std::atomic<SOCKET> sessionSocket_{INVALID_SOCKET};
    std::atomic<bool> endSession_{false};
};

}  // namespace cameratunnel
