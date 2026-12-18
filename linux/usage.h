// Whether an app in the VM is using the camera. The host's real camera is
// opened only while one is, so this decides when its light is on.
//
// The v4l2loopback driver says so itself, with an event that carries the
// number of apps that are streaming. Apps that only list the cameras do not
// count. Seen to work with Ubuntu 24.04's package (0.12.7-2ubuntu5.2).
#pragma once

#include <cstdint>

namespace cameratunnel {

class UsageWatcher {
public:
    UsageWatcher() = default;
    UsageWatcher(const UsageWatcher&) = delete;
    UsageWatcher& operator=(const UsageWatcher&) = delete;

    // deviceFd is the open device and stays the caller's. False if this
    // version of the driver has no such event: use cannot be noticed then.
    bool Start(int deviceFd);

    // Waits up to timeoutMs for news and returns how many apps are streaming.
    uint32_t Wait(int timeoutMs);

    // The number the driver has given the event (see usage.cpp).
    uint32_t eventType() const { return eventType_; }

private:
    int deviceFd_ = -1;
    uint32_t eventType_ = 0;
    uint32_t apps_ = 0;
};

// Milliseconds of a clock that only goes forward.
int64_t NowMs();

}  // namespace cameratunnel
