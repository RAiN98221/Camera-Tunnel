#include "guest/app/monitor.h"

#include <mfapi.h>
#include <objbase.h>

#include <cstring>

namespace cameratunnel {

namespace {

constexpr DWORD kLookEveryMs = 2000;
constexpr DWORD kHostAnswerWithinMs = 1500;

// Windows' camera list is read less often than the rest: it changes only on
// an install or a removal, and those ask for a look themselves.
constexpr int kListEveryLooks = 5;

}  // namespace

bool operator==(const GuestSnapshot& a, const GuestSnapshot& b) {
    return a.checked == b.checked && a.camera == b.camera &&
           a.installedVersion == b.installedVersion && a.answer == b.answer &&
           std::memcmp(&a.host, &b.host, sizeof a.host) == 0;
}

Monitor::~Monitor() {
    Stop();
}

void Monitor::Start(HWND notify, UINT message) {
    if (thread_.joinable()) return;
    notify_ = notify;
    message_ = message;
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void Monitor::Stop() {
    stop_ = true;
    if (wake_) SetEvent(wake_);
    if (thread_.joinable()) thread_.join();
    if (wake_) CloseHandle(wake_);
    wake_ = nullptr;
}

void Monitor::LookNow() {
    if (wake_) SetEvent(wake_);
}

GuestSnapshot Monitor::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

void Monitor::Run() {
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    const bool mediaFoundation = com && SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));

    bool listed = false;
    bool listKnown = false;
    int looksSinceList = kListEveryLooks;  // read the list on the first look
    bool woken = true;
    while (!stop_) {
        GuestSnapshot fresh;
        const InstalledParts parts = ReadInstalledParts();
        if (mediaFoundation && (woken || ++looksSinceList >= kListEveryLooks)) {
            listKnown = CameraListed(listed);
            looksSinceList = 0;
        }
        // If the list cannot be read, no problem is claimed on its account.
        const bool inList = listKnown ? listed : (parts.registered && parts.dllPresent);
        if (parts.registered && parts.dllPresent && inList) {
            fresh.camera = CameraState::Installed;
        } else if (parts.registered || parts.dllPresent || (listKnown && listed)) {
            fresh.camera = CameraState::Incomplete;
        } else {
            fresh.camera = CameraState::NotInstalled;
        }
        fresh.installedVersion = parts.version;
        fresh.answer = QueryHostStatus(fresh.host, kHostAnswerWithinMs, &stop_);
        fresh.checked = true;
        if (stop_) break;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot_ = fresh;
        }
        if (notify_) PostMessageW(notify_, message_, 0, 0);
        woken = WaitForSingleObject(wake_, kLookEveryMs) == WAIT_OBJECT_0;
    }

    if (mediaFoundation) MFShutdown();
    if (com) CoUninitialize();
}

}  // namespace cameratunnel
