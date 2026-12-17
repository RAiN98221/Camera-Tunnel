#include "host/status.h"

#include "common/log.h"

#include <windows.h>

namespace cameratunnel {

namespace {

// Notifications are shown once per episode, never once per retry. The guest
// retries every second while an app in the VM wants the camera, and apps
// reopen the camera when they change its size, so an episode only ends when
// the VM has not asked for the camera for this long.
constexpr uint64_t kEpisodeMs = 10'000;

// How long after a failed attempt the state stays "camera problem". Longer
// than the guest's one-second retry, so the state does not flicker.
constexpr uint64_t kProblemShownMs = 5'000;

// How long the state stays Live after a stream has ended. The icon is looked
// at once a second and a notification comes once per episode, so without this
// a program in the VM could take one picture every few seconds and show
// little more than a flicker. As long as an episode, so that in such a case
// the icon stays green throughout. Decided by the user on 2026-12-17.
constexpr uint64_t kLiveHoldMs = 10'000;

uint64_t NowMs() {
    const uint64_t now = GetTickCount64();
    return now == 0 ? 1 : now;  // zero means "never" in the fields below
}

bool Within(uint64_t now, uint64_t then, uint64_t ms) {
    return then != 0 && now - then < ms;
}

}  // namespace

void HostStatus::SetCamera(const std::wstring& camera) {
    std::lock_guard<std::mutex> lock(mutex_);
    camera_ = camera;
    lastProblemMs_ = 0;  // a problem with the previous camera says nothing about this one
}

void HostStatus::SetPaused(bool paused) {
    std::lock_guard<std::mutex> lock(mutex_);
    paused_ = paused;
    if (paused) lastProblemMs_ = 0;
}

void HostStatus::CameraOpening() {
    std::lock_guard<std::mutex> lock(mutex_);
    opening_ = true;
}

void HostStatus::CameraNotOpened() {
    std::lock_guard<std::mutex> lock(mutex_);
    opening_ = false;
    // The guest asks again within a second; that request continues this
    // episode and is not news either.
    lastVmRequestMs_ = NowMs();
}

void HostStatus::StreamStarted(uint32_t width, uint32_t height, uint32_t cameraWidth,
                               uint32_t cameraHeight, bool quiet) {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t now = NowMs();
    opening_ = false;
    // No notification when the VM was already asking: the stream resuming after
    // a pause, a camera problem or a change of size is not news.
    if (!quiet && !Within(now, lastVmRequestMs_, kEpisodeMs)) {
        events_ |= kEventVmUsingCamera;
        Log("status: the VM started using the camera");
    }
    lastVmRequestMs_ = now;
    lastProblemMs_ = 0;
    lastStreamEndMs_ = 0;
    live_ = true;
    width_ = width;
    height_ = height;
    cameraWidth_ = cameraWidth;
    cameraHeight_ = cameraHeight;
    fpsTimes10_ = 0;
    liveSinceMs_ = now;
}

void HostStatus::StreamRate(uint32_t fpsTimes10) {
    std::lock_guard<std::mutex> lock(mutex_);
    fpsTimes10_ = fpsTimes10;
    lastVmRequestMs_ = NowMs();
}

void HostStatus::StreamEnded() {
    std::lock_guard<std::mutex> lock(mutex_);
    live_ = false;
    width_ = height_ = cameraWidth_ = cameraHeight_ = fpsTimes10_ = 0;
    liveSinceMs_ = 0;
    lastVmRequestMs_ = NowMs();
    lastStreamEndMs_ = lastVmRequestMs_;
}

bool HostStatus::AskedWhilePaused() {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t now = NowMs();
    // Pausing a live stream makes the guest ask again within a second; that
    // request continues the same episode, so the user who just pressed Pause
    // is not told that the camera is paused.
    const bool newEpisode = !Within(now, lastVmRequestMs_, kEpisodeMs);
    if (newEpisode) events_ |= kEventAskedWhilePaused;
    lastVmRequestMs_ = now;
    return newEpisode;
}

bool HostStatus::CameraProblem() {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t now = NowMs();
    opening_ = false;
    const bool newEpisode = !Within(now, lastProblemMs_, kEpisodeMs);
    if (newEpisode) events_ |= kEventCameraProblem;
    lastProblemMs_ = now;
    lastVmRequestMs_ = now;
    // lastStreamEndMs_ stays: the problem is shown first, and what is left
    // of the time after a stream comes back after it. A VM that can make an
    // attempt fail must not be able to cut that time short with it.
    return newEpisode;
}

StatusSnapshot HostStatus::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint64_t now = NowMs();
    StatusSnapshot snapshot;
    snapshot.paused = paused_;
    snapshot.camera = camera_;
    if (live_) {
        // Also when paused: until the stream has really ended the camera is
        // open, and "paused, the camera is off" would not be true.
        snapshot.state = State::Live;
        snapshot.width = width_;
        snapshot.height = height_;
        snapshot.cameraWidth = cameraWidth_;
        snapshot.cameraHeight = cameraHeight_;
        snapshot.fpsTimes10 = fpsTimes10_;
        snapshot.liveSeconds = static_cast<uint32_t>((now - liveSinceMs_) / 1000);
    } else if (paused_) {
        // "Paused, the camera is off" only when it is: a camera that was
        // being opened when the user paused may be open, and stays so for as
        // long as its driver takes to answer.
        snapshot.state = opening_ ? State::Live : State::Paused;
    } else if (Within(now, lastProblemMs_, kProblemShownMs)) {
        snapshot.state = State::CameraProblem;
    } else if (Within(now, lastStreamEndMs_, kLiveHoldMs)) {
        snapshot.state = State::Live;
        snapshot.recent = true;
    }
    return snapshot;
}

uint32_t HostStatus::TakeEvents() {
    std::lock_guard<std::mutex> lock(mutex_);
    const uint32_t events = events_;
    events_ = 0;
    return events;
}

}  // namespace cameratunnel
