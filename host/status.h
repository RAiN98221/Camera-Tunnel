// What the host program is doing right now, shared between the server (which
// writes it) and the tray icon, the control pipe and the VM status channel
// (which read it). Thread-safe.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace cameratunnel {

enum class State : uint32_t {
    Idle = 0,           // ready, waiting for the VM to use the camera
    Live = 1,           // streaming to the VM, or did until a moment ago (see `recent`)
    Paused = 2,         // the user paused it; the camera is closed
    CameraProblem = 3,  // the VM wants the camera and it cannot be opened
};

// Things worth a notification. Bit flags, returned by HostStatus::TakeEvents().
inline constexpr uint32_t kEventVmUsingCamera = 1;    // an app in the VM turned the camera on
inline constexpr uint32_t kEventAskedWhilePaused = 2; // the VM asked for the camera while paused
inline constexpr uint32_t kEventCameraProblem = 4;    // the VM asked and the camera could not be opened

struct StatusSnapshot {
    State state = State::Idle;
    // The pause switch. Nearly always the same as state == Paused; the two
    // differ only while the camera is not closed yet: a stream that was
    // running when the user paused has not ended (a camera driver that does
    // not let go), or the camera was being opened at that moment. The state
    // is then still Live, because the camera is, or may be, open; in the
    // second case the figures below are zero.
    bool paused = false;
    // Live, but only just: the stream has ended and the camera is closed. The
    // state stays Live for a while after every stream so that a VM program
    // that takes a picture now and then cannot do it between two looks at the
    // icon. The figures below are zero.
    bool recent = false;
    std::wstring camera;        // the DirectShow camera being sent
    uint32_t width = 0;         // what the VM asked for; zero unless live
    uint32_t height = 0;
    uint32_t cameraWidth = 0;   // what the camera delivers; zero unless live
    uint32_t cameraHeight = 0;
    uint32_t fpsTimes10 = 0;    // frames sent in the last second, times ten
    uint32_t liveSeconds = 0;   // how long the current stream has been running
};

class HostStatus {
public:
    // Set by the engine when the user changes something.
    void SetCamera(const std::wstring& camera);
    void SetPaused(bool paused);

    // Reported by the server, in this order for every request that gets as
    // far as the camera: CameraOpening, then either StreamStarted and, once
    // the camera is closed again, StreamEnded, or one of CameraProblem and
    // CameraNotOpened.
    //
    // The camera is about to be opened. That can take a while, and with a
    // driver that has stopped answering, for ever.
    void CameraOpening();
    // The camera is open. `quiet`: no notification, because the user has just
    // paused and the camera is about to be closed again.
    void StreamStarted(uint32_t width, uint32_t height, uint32_t cameraWidth,
                       uint32_t cameraHeight, bool quiet = false);
    void StreamRate(uint32_t fpsTimes10);
    void StreamEnded();
    // The camera did not open, and that is not news: the user paused, or the
    // request was replaced, while it was being opened.
    void CameraNotOpened();
    // Both return true when this request starts a new episode (see status.cpp),
    // so the caller can log once instead of once per retry.
    bool AskedWhilePaused();
    bool CameraProblem();

    StatusSnapshot Snapshot() const;

    // The events raised since the last call, as kEvent bits.
    uint32_t TakeEvents();

private:
    mutable std::mutex mutex_;
    std::wstring camera_;
    bool paused_ = false;
    bool opening_ = false;  // the camera is being opened
    bool live_ = false;     // the camera is open
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t cameraWidth_ = 0;
    uint32_t cameraHeight_ = 0;
    uint32_t fpsTimes10_ = 0;
    uint64_t liveSinceMs_ = 0;
    uint64_t lastVmRequestMs_ = 0;  // last sign that the VM wants the camera; 0 = never
    uint64_t lastProblemMs_ = 0;    // last time the camera could not be opened; 0 = none
    uint64_t lastStreamEndMs_ = 0;  // when the last stream ended; 0 = none
    uint32_t events_ = 0;
};

}  // namespace cameratunnel
