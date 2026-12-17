// DirectShow capture of one camera as 32-bit RGB frames.
#pragma once

#include "common/protocol.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cameratunnel {

// One captured frame, 32-bit BGRX. Valid only during the callback.
struct RawFrame {
    const uint8_t* data;
    int width;
    int height;
    int stride;
    bool bottomUp;
};

// Called for every frame, always on the same thread: one that Capture owns,
// not the camera's. It may take its time; if it takes longer than a frame
// period, frames that arrive meanwhile are dropped and the newest is kept.
using FrameCallback = std::function<void(const RawFrame&)>;

// CoInitializeEx (multithreaded) for the lifetime of the object. Every thread
// that uses Capture needs one.
class ComApartment {
public:
    ComApartment();
    ~ComApartment();
    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    bool initialized_ = false;
};

// The DirectShow names of the cameras on this machine, in the system's order,
// without duplicates. The calling thread needs a ComApartment.
std::vector<std::wstring> ListCameras();

class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    // Opens the camera with that DirectShow name and starts streaming.
    // width and height are a preference only: the camera may deliver another
    // size (NVIDIA Broadcast always does), so read the size from each frame
    // or from width() and height().
    // Returns Ok, CameraUnavailable (missing, busy or failed to start) or
    // UnsupportedFormat (it cannot deliver 32-bit RGB). The reason is logged.
    Status Start(const std::wstring& deviceName, uint32_t width, uint32_t height, uint32_t fps,
                 FrameCallback callback);

    // Stops streaming and releases the camera. No callbacks run after it returns.
    void Stop();

    // The size the camera delivers; 0 when it is not running.
    int width() const;
    int height() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cameratunnel
