#include "linux/usage.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>

#include <linux/videodev2.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace cameratunnel {

namespace {

// The event's number is not in any installed header. The first is the one of
// v4l2loopback 0.13 and later; the second was used by Ubuntu's own patch of
// 2021 (Launchpad bug 1921474).
constexpr uint32_t kClientUsageEvents[] = {V4L2_EVENT_PRIVATE_START + 0x08E00000 + 1,
                                           V4L2_EVENT_PRIVATE_START};

}  // namespace

int64_t NowMs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1'000'000;
}

// ---- UsageCounter --------------------------------------------------------------

void UsageCounter::Opened(int64_t nowMs) {
    if (openers_++ == 0) openSinceMs_ = nowMs;
}

void UsageCounter::Closed(int64_t) {
    // An app that had the device open before the watch began closes it without
    // ever having been counted.
    if (openers_ > 0) --openers_;
}

void UsageCounter::Streaming(uint32_t apps) {
    counted_ = true;
    streaming_ = apps;
}

void UsageCounter::Reset() {
    openers_ = 0;
}

bool UsageCounter::InUse(int64_t nowMs) const {
    if (counted_) return streaming_ > 0;
    return openers_ > 0 && nowMs - openSinceMs_ >= settleMs_;
}

int64_t UsageCounter::ChangesInMs(int64_t nowMs) const {
    if (counted_ || openers_ == 0 || InUse(nowMs)) return -1;
    return settleMs_ - (nowMs - openSinceMs_);
}

// ---- UsageWatcher --------------------------------------------------------------

UsageWatcher::~UsageWatcher() {
    if (inotify_ != -1) close(inotify_);
}

UsageWatcher::Method UsageWatcher::Start(int deviceFd, const std::string& path) {
    deviceFd_ = deviceFd;
    for (const uint32_t type : kClientUsageEvents) {
        v4l2_event_subscription wanted{};
        wanted.type = type;
        wanted.flags = V4L2_EVENT_SUB_FL_SEND_INITIAL;
        if (ioctl(deviceFd, VIDIOC_SUBSCRIBE_EVENT, &wanted) == 0) {
            eventType_ = type;
            return method_ = Method::DriverEvent;
        }
    }
    inotify_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotify_ != -1 &&
        inotify_add_watch(inotify_, path.c_str(), IN_OPEN | IN_CLOSE_WRITE | IN_CLOSE_NOWRITE) != -1) {
        return method_ = Method::OpenAndClose;
    }
    return method_ = Method::None;
}

bool UsageWatcher::Wait(int timeoutMs) {
    const int64_t settles = counter_.ChangesInMs(NowMs());
    if (settles >= 0) timeoutMs = static_cast<int>(std::min<int64_t>(timeoutMs, settles));

    pollfd wait{};
    if (method_ == Method::DriverEvent) {
        wait.fd = deviceFd_;
        wait.events = POLLPRI;
    } else {
        wait.fd = inotify_;  // -1 is allowed: then this only waits
        wait.events = POLLIN;
    }
    if (poll(&wait, 1, timeoutMs) > 0) {
        if (method_ == Method::DriverEvent) {
            if (wait.revents & POLLPRI) {
                ReadDriverEvents();
            } else {
                usleep(20'000);  // an error state of the device: never spin on it
            }
        } else {
            ReadOpensAndCloses();
        }
    }
    return counter_.InUse(NowMs());
}

void UsageWatcher::ReadDriverEvents() {
    v4l2_event event{};
    while (ioctl(deviceFd_, VIDIOC_DQEVENT, &event) == 0) {
        if (event.type == eventType_) {
            uint32_t apps = 0;
            memcpy(&apps, event.u.data, sizeof apps);
            counter_.Streaming(apps);
            Tell(apps > 0 ? "driver: apps are streaming" : "driver: no app is streaming", NowMs());
        }
        // The device is blocking, and so is asking it for an event that is not there.
        if (event.pending == 0) break;
    }
}

void UsageWatcher::ReadOpensAndCloses() {
    alignas(inotify_event) char buffer[4096];
    for (;;) {
        const ssize_t size = read(inotify_, buffer, sizeof buffer);
        if (size <= 0) return;
        const int64_t now = NowMs();
        for (ssize_t at = 0; at + static_cast<ssize_t>(sizeof(inotify_event)) <= size;) {
            const auto* event = reinterpret_cast<const inotify_event*>(buffer + at);
            if (event->mask & IN_Q_OVERFLOW) {
                counter_.Reset();
                Tell("opens and closes were lost", now);
            } else if (event->mask & IN_OPEN) {
                counter_.Opened(now);
                Tell("opened", now);
            } else if (event->mask & (IN_CLOSE_WRITE | IN_CLOSE_NOWRITE)) {
                counter_.Closed(now);
                Tell("closed", now);
            }
            at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
        }
    }
}

}  // namespace cameratunnel
