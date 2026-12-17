// The running host program as the tray icon and the control pipe see it: the
// server, its status and the saved settings behind one set of calls. Thread-safe.
#pragma once

#include "host/settings.h"
#include "host/status.h"

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cameratunnel {

class Server;
class VmStatusListener;

class Engine {
public:
    // quitEvent is set by RequestQuit; the owner waits on it and then calls Stop.
    explicit Engine(HANDLE quitEvent);
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Loads the settings and starts serving the VM. cameraOverride (from the
    // command line) replaces the saved camera for this run without saving it.
    // False if the VMCI socket cannot be opened.
    bool Start(const std::wstring& cameraOverride);
    void Stop();

    StatusSnapshot Snapshot() const;
    uint32_t TakeEvents();

    // Pausing closes the camera before it returns. Saved, so it survives a restart.
    void SetPaused(bool paused);

    // The cameras on this machine. The calling thread needs a ComApartment.
    std::vector<std::wstring> Cameras() const;

    // Accepts only a name that is in Cameras() right now; false otherwise.
    // The calling thread needs a ComApartment.
    bool SetCamera(const std::wstring& name);

    bool Notifications() const;
    void SetNotifications(bool on);

    bool Autostart() const;
    bool SetAutostart(bool on);

    void RequestQuit();

    // Whether the control pipe exists, which is the only way a panel can talk
    // to this program. Set by the control pipe. While it does not (another
    // program holds the pipe's name), a panel would only say "not running",
    // or talk to that other program, so none is started.
    void SetPanelReachable(bool reachable) { panelReachable_ = reachable; }
    bool PanelReachable() const { return panelReachable_; }

private:
    HANDLE quitEvent_;
    std::atomic<bool> panelReachable_{false};
    HostStatus status_;
    std::unique_ptr<Server> server_;
    std::unique_ptr<VmStatusListener> vmStatus_;  // answers the VM's tray icon; optional

    std::mutex commandMutex_;          // one change at a time, so settings and server agree
    mutable std::mutex settingsMutex_; // guards settings_
    Settings settings_;
};

}  // namespace cameratunnel
