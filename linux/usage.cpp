#include "linux/usage.h"

#include <cstring>
#include <ctime>

#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>

namespace cameratunnel {

namespace {

// The event's number is not in any installed header. Upstream has had the
// first since 0.13; Ubuntu's own patch to 0.12 uses the second (Launchpad bug
// 1921474). Both carry the number of streaming apps as 32 bits.
constexpr uint32_t kClientUsageEvents[] = {V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1,
                                           V4L2_EVENT_PRIVATE_START};

}  // namespace

int64_t NowMs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1'000'000;
}

bool UsageWatcher::Start(int deviceFd) {
    deviceFd_ = deviceFd;
    apps_ = 0;
    for (const uint32_t type : kClientUsageEvents) {
        v4l2_event_subscription wanted{};
        wanted.type = type;
        wanted.flags = V4L2_EVENT_SUB_FL_SEND_INITIAL;  // apps that are streaming already
        if (ioctl(deviceFd, VIDIOC_SUBSCRIBE_EVENT, &wanted) == 0) {
            eventType_ = type;
            return true;
        }
    }
    return false;
}

uint32_t UsageWatcher::Wait(int timeoutMs) {
    pollfd wait{};
    wait.fd = deviceFd_;
    wait.events = POLLPRI;
    if (poll(&wait, 1, timeoutMs) <= 0) return apps_;
    if (!(wait.revents & POLLPRI)) {
        poll(nullptr, 0, 20);  // an error state of the device: never spin on it
        return apps_;
    }
    // Asking for an event that is not there would block, so the count of the
    // ones still waiting decides whether to ask again.
    v4l2_event event{};
    do {
        if (ioctl(deviceFd_, VIDIOC_DQEVENT, &event) != 0) break;
        if (event.type == eventType_) memcpy(&apps_, event.u.data, sizeof apps_);
    } while (event.pending > 0);
    return apps_;
}

}  // namespace cameratunnel
