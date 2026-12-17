// The status channel: a second VMCI listener, on kVmciStatusPort, that tells
// the VM's tray icon what the host program is doing. One small request, one
// small reply, close (common/protocol.h). It never touches the video
// connection, and being asked never counts as the VM wanting the camera.
//
// The VM is not trusted. A query is a fixed eight bytes that must arrive
// within a fraction of a second; nothing in it is used except to check that
// it is a query. Queries are answered one at a time, so a program in the VM
// that keeps opening connections can delay the VM's own tray icon. It cannot
// affect the camera or anything on the host.
// The reply carries the state, the stream's size and rate, and the program
// version: what the VM's tooltip shows, and nothing else about the host.
#pragma once

#include "common/status_query.h"
#include "host/status.h"

#include <atomic>
#include <thread>

namespace cameratunnel {

// The reply for a given status. Separate from the listener so that what the
// VM is told can be read in one place.
StatusReply MakeStatusReply(const StatusSnapshot& snapshot);

class VmStatusListener {
public:
    // Reads from status, which must outlive it.
    explicit VmStatusListener(const HostStatus& status);
    ~VmStatusListener();
    VmStatusListener(const VmStatusListener&) = delete;
    VmStatusListener& operator=(const VmStatusListener&) = delete;

    // Starts the listener thread. The thread opens the port and, if that
    // fails or the socket goes wrong later, tries again every few seconds:
    // until it works the VM's tray icon shows the host program as not running.
    void Start();
    // Returns once the thread has ended, within a few tenths of a second.
    void Stop();

private:
    void Run();
    void Answer(SOCKET client);
    bool Rest(DWORD ms);
    void LogRarely(const char* what);

    // Every socket is opened, used and closed on the listener thread only.
    // Stop() just sets the flag; no wait on a socket is longer than 100 ms
    // without looking at it.
    const HostStatus& status_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    ULONGLONG lastComplaintMs_ = 0;  // used on the listener thread only
};

}  // namespace cameratunnel
