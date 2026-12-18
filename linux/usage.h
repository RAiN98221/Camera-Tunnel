// Whether an app in the VM is using the camera. The host's real camera is
// opened only while one is, so this decides when its light is on.
//
// Newer versions of v4l2loopback say so with an event that counts the apps
// that are streaming. Ubuntu 24.04's (0.12.7) does not; there the opens and
// closes of the device are counted instead. Apps also open a camera for a
// moment just to list it, so an open counts as use only once it has lasted.
#pragma once

#include <cstdint>
#include <string>

namespace cameratunnel {

// The counting alone, with the time passed in, so that it can be tested.
class UsageCounter {
public:
    explicit UsageCounter(int64_t settleMs) : settleMs_(settleMs) {}

    void Opened(int64_t nowMs);
    void Closed(int64_t nowMs);
    // From the driver's own count of streaming apps: no settling needed.
    void Streaming(uint32_t apps);
    // Opens or closes were lost: nothing is known any more, so count from zero.
    void Reset();

    bool InUse(int64_t nowMs) const;
    // Milliseconds until InUse may change by itself, or -1 if it cannot.
    int64_t ChangesInMs(int64_t nowMs) const;
    int openers() const { return openers_; }

private:
    const int64_t settleMs_;
    int openers_ = 0;
    int64_t openSinceMs_ = 0;  // when openers_ last went from none to some
    bool counted_ = false;     // the driver counts, openers_ is not used
    uint32_t streaming_ = 0;
};

// Watches a device that this process already holds open. Its own open is not
// counted, because the watch starts after it.
class UsageWatcher {
public:
    enum class Method { None, DriverEvent, OpenAndClose };

    explicit UsageWatcher(int64_t settleMs) : counter_(settleMs) {}
    ~UsageWatcher();
    UsageWatcher(const UsageWatcher&) = delete;
    UsageWatcher& operator=(const UsageWatcher&) = delete;

    // deviceFd is the open device and stays the caller's. None: neither way
    // works, and the device's use cannot be noticed.
    Method Start(int deviceFd, const std::string& path);

    // Waits up to timeoutMs for news, takes it in and returns whether the
    // camera is in use.
    bool Wait(int timeoutMs);

    const UsageCounter& counter() const { return counter_; }

    // For the test program: called for every single thing noticed.
    void (*onNews)(const char* what, int64_t nowMs) = nullptr;

private:
    void ReadDriverEvents();
    void ReadOpensAndCloses();
    void Tell(const char* what, int64_t nowMs) const {
        if (onNews) onNews(what, nowMs);
    }

    UsageCounter counter_;
    Method method_ = Method::None;
    int deviceFd_ = -1;
    int inotify_ = -1;
    uint32_t eventType_ = 0;
};

// Milliseconds of a clock that only goes forward.
int64_t NowMs();

}  // namespace cameratunnel
