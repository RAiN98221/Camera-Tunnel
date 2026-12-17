// Keeps an up-to-date picture of the tunnel as seen from the VM: what is
// installed here, and what the host program says it is doing (asked over the
// status channel, common/status_query.h). A thread of its own, so that a host
// that does not answer never holds up the window or the tray icon.
#pragma once

#include "common/status_query.h"
#include "guest/app/state.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace cameratunnel {

enum class CameraState {
    NotInstalled,
    Incomplete,  // some of it is there: files, registration or the camera in Windows' list
    Installed,
};

struct GuestSnapshot {
    bool checked = false;  // false until the first look has finished
    CameraState camera = CameraState::NotInstalled;
    uint32_t installedVersion = 0;  // VersionNumber(); zero if the installed camera has none
    StatusAnswer answer = StatusAnswer::NotRunning;
    StatusReply host{};  // filled in when answer is Ok; only version when DifferentVersion
};
bool operator==(const GuestSnapshot& a, const GuestSnapshot& b);

class Monitor {
public:
    Monitor() = default;
    ~Monitor();
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;

    // Starts looking every two seconds. After each look `message` is posted
    // to `notify`.
    void Start(HWND notify, UINT message);
    void Stop();

    // Look again now, for instance after an install.
    void LookNow();

    GuestSnapshot Snapshot() const;

private:
    void Run();

    mutable std::mutex mutex_;
    GuestSnapshot snapshot_;
    HWND notify_ = nullptr;
    UINT message_ = 0;
    HANDLE wake_ = nullptr;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};

}  // namespace cameratunnel
