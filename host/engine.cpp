#include "host/engine.h"

#include "common/log.h"
#include "host/capture.h"
#include "host/server.h"
#include "host/vmstatus.h"

#include <algorithm>

namespace cameratunnel {

Engine::Engine(HANDLE quitEvent) : quitEvent_(quitEvent) {}

Engine::~Engine() {
    Stop();
}

bool Engine::Start(const std::wstring& cameraOverride) {
    settings_ = LoadSettings();
    std::wstring camera = settings_.camera;
    if (!cameraOverride.empty()) {
        if (IsValidCameraName(cameraOverride)) {
            camera = cameraOverride;
        } else {
            Log("the camera name on the command line is not usable; using \"%s\"",
                Utf8(camera).c_str());
        }
    }
    status_.SetCamera(camera);
    status_.SetPaused(settings_.paused);
    server_ = std::make_unique<Server>(status_, camera, settings_.paused);
    if (!server_->Start()) {
        server_.reset();
        return false;
    }
    // It opens its port by itself and keeps trying: the camera works without it.
    vmStatus_ = std::make_unique<VmStatusListener>(status_);
    vmStatus_->Start();
    return true;
}

void Engine::Stop() {
    std::lock_guard<std::mutex> command(commandMutex_);
    // The video server first: until it has stopped, the VM is still served,
    // and the status channel should say so.
    if (server_) server_->Stop();
    server_.reset();
    if (vmStatus_) vmStatus_->Stop();
    vmStatus_.reset();
}

StatusSnapshot Engine::Snapshot() const {
    return status_.Snapshot();
}

uint32_t Engine::TakeEvents() {
    return status_.TakeEvents();
}

void Engine::SetPaused(bool paused) {
    std::lock_guard<std::mutex> command(commandMutex_);
    if (!server_) return;
    {
        std::lock_guard<std::mutex> lock(settingsMutex_);
        settings_.paused = paused;
        if (!SaveSettings(settings_)) Log("the pause setting could not be saved");
    }
    // The status before the server, while the stream it is about to end still
    // counts as the VM using the camera (see HostStatus::AskedWhilePaused).
    status_.SetPaused(paused);
    server_->SetPaused(paused);
}

std::vector<std::wstring> Engine::Cameras() const {
    std::vector<std::wstring> cameras = ListCameras();
    cameras.erase(std::remove_if(cameras.begin(), cameras.end(),
                                 [](const std::wstring& name) { return !IsValidCameraName(name); }),
                  cameras.end());
    return cameras;
}

bool Engine::SetCamera(const std::wstring& name) {
    std::lock_guard<std::mutex> command(commandMutex_);
    if (!server_) return false;
    const std::vector<std::wstring> cameras = Cameras();
    if (std::find(cameras.begin(), cameras.end(), name) == cameras.end()) return false;
    {
        std::lock_guard<std::mutex> lock(settingsMutex_);
        settings_.camera = name;
        if (!SaveSettings(settings_)) Log("the camera choice could not be saved");
    }
    status_.SetCamera(name);
    server_->SetCamera(name);
    return true;
}

bool Engine::Notifications() const {
    std::lock_guard<std::mutex> lock(settingsMutex_);
    return settings_.notifications;
}

void Engine::SetNotifications(bool on) {
    std::lock_guard<std::mutex> lock(settingsMutex_);
    settings_.notifications = on;
    if (!SaveSettings(settings_)) Log("the notifications setting could not be saved");
}

bool Engine::Autostart() const {
    return AutostartEnabled();
}

bool Engine::SetAutostart(bool on) {
    std::lock_guard<std::mutex> command(commandMutex_);
    // The installed copy if there is one, so that switching this on from a copy
    // run out of the build folder does not make that copy the one that starts.
    std::wstring target = InstalledExePath();
    if (target.empty() || GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
        target = OwnExePath();
    }
    const bool done = cameratunnel::SetAutostart(on, target);
    Log("start at sign-in %s%s", on ? "switched on" : "switched off", done ? "" : ": FAILED");
    return done;
}

void Engine::RequestQuit() {
    SetEvent(quitEvent_);
}

}  // namespace cameratunnel
