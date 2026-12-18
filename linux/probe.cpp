// Test program for increment 1 of the Ubuntu round (docs/PLAN-LINUX.md). It
// behaves as the real service will: at rest the camera exists but nothing is
// sent, and while an app uses it there is a moving picture. It prints
// everything it notices, to show whether use can be told from a mere look at
// the list of cameras. It has nothing to do with the host and turns no real
// camera on.
#include "linux/loopback.h"
#include "linux/usage.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include <dirent.h>
#include <linux/videodev2.h>
#include <sys/utsname.h>
#include <unistd.h>

using namespace cameratunnel;

namespace {

constexpr uint32_t kWidth = 1920;
constexpr uint32_t kHeight = 1080;
constexpr uint32_t kFps = 30;
constexpr int64_t kSettleMs = 500;

volatile std::sig_atomic_t stopped = 0;
int64_t startedMs = 0;

void Say(const std::string& text) {
    const int64_t ms = NowMs() - startedMs;
    std::printf("%6lld.%03lld  %s\n", static_cast<long long>(ms / 1000),
                static_cast<long long>(ms % 1000), text.c_str());
    std::fflush(stdout);
}

std::string FirstLine(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    return std::getline(file, line) ? line : "(not there)";
}

// The programs that have the device open, as far as this user may see it.
std::string Holders(const std::string& device) {
    std::set<std::string> names;
    DIR* proc = opendir("/proc");
    if (!proc) return "";
    while (const dirent* process = readdir(proc)) {
        const int pid = std::atoi(process->d_name);
        if (pid <= 0 || pid == getpid()) continue;
        const std::string root = "/proc/" + std::to_string(pid);
        DIR* files = opendir((root + "/fd").c_str());
        if (!files) continue;
        while (const dirent* file = readdir(files)) {
            char target[256];
            const ssize_t length =
                readlink((root + "/fd/" + file->d_name).c_str(), target, sizeof target);
            if (length > 0 && device == std::string(target, static_cast<size_t>(length))) {
                names.insert(FirstLine(root + "/comm"));
                break;
            }
        }
        closedir(files);
    }
    closedir(proc);
    std::string all;
    for (const std::string& name : names) all += (all.empty() ? "" : ", ") + name;
    return all.empty() ? "(cannot see who)" : all;
}

std::string devicePath;
int noticed = 0;

void News(const char* what, int64_t) {
    ++noticed;
    // Closing comes after the fact: nobody is left to name.
    const bool naming = std::strcmp(what, "opened") == 0;
    Say(std::string("  ") + what + (naming ? " by " + Holders(devicePath) : ""));
}

// A slow colour gradient with a white bar that moves across once in two seconds.
void Draw(std::vector<uint8_t>& frame, uint64_t number) {
    const uint32_t bar = static_cast<uint32_t>(number * 32 % kWidth);
    for (uint32_t y = 0; y < kHeight; ++y) {
        uint8_t* row = frame.data() + y * kWidth;
        std::memset(row, static_cast<int>(60 + y * 100 / kHeight), kWidth);
        std::memset(row + bar, 235, std::min(60u, kWidth - bar));
    }
    uint8_t* colour = frame.data() + kWidth * kHeight;
    for (uint32_t y = 0; y < kHeight / 2; ++y) {
        for (uint32_t x = 0; x < kWidth; x += 2) {
            *colour++ = static_cast<uint8_t>(80 + x * 96 / kWidth);
            *colour++ = static_cast<uint8_t>(80 + y * 2 * 96 / kHeight);
        }
    }
}

void DrawDark(std::vector<uint8_t>& frame) {
    std::memset(frame.data(), 16, kWidth * kHeight);
    std::memset(frame.data() + kWidth * kHeight, 128, kWidth * kHeight / 2);
}

}  // namespace

int main(int argc, char** argv) {
    const int seconds = argc > 1 ? std::atoi(argv[1]) : 0;  // 0: until Ctrl+C
    struct sigaction stop{};
    stop.sa_handler = [](int) { stopped = 1; };
    sigaction(SIGINT, &stop, nullptr);
    sigaction(SIGTERM, &stop, nullptr);
    startedMs = NowMs();

    utsname system{};
    uname(&system);
    const std::string module = "/sys/module/v4l2loopback/";
    std::printf("Camera Tunnel probe\n");
    std::printf("kernel          %s\n", system.release);
    std::printf("exclusive_caps  %s\n", FirstLine(module + "parameters/exclusive_caps").c_str());

    std::vector<std::string> seen;
    devicePath = FindLoopback(kCameraName, &seen);
    for (const std::string& line : seen) std::printf("found           %s\n", line.c_str());
    if (devicePath.empty()) {
        std::printf("There is no camera device named \"%s\". Is the v4l2loopback module loaded?\n",
                    kCameraName);
        return 1;
    }
    std::printf("device          %s\n", devicePath.c_str());

    Loopback camera;
    if (!camera.Open(devicePath, kWidth, kHeight, kFps)) {
        std::printf("FAILED: %s\n", camera.error().c_str());
        return 1;
    }
    std::vector<uint8_t> frame(kWidth * kHeight * 3 / 2);
    DrawDark(frame);
    if (!camera.Write(frame)) {
        std::printf("FAILED: %s\n", camera.error().c_str());
        return 1;
    }
    std::printf("format          %ux%u NV12 accepted\n", kWidth, kHeight);

    UsageWatcher watcher(kSettleMs);
    watcher.onNews = News;
    const UsageWatcher::Method method = watcher.Start(camera.fd(), devicePath);
    std::printf("notices use by  %s\n\n",
                method == UsageWatcher::Method::DriverEvent
                    ? watcher.eventType() == V4L2_EVENT_PRIVATE_START
                          ? "the driver's own event (Ubuntu's number)"
                          : "the driver's own event (upstream's number)"
                : method == UsageWatcher::Method::OpenAndClose ? "opens and closes"
                                                               : "NOTHING: neither way works");
    Say("ready; the camera is at rest. Ctrl+C ends the test");

    bool inUse = false;
    uint64_t frames = 0;
    int uses = 0;
    int64_t sinceMs = 0;
    int64_t nextFrameMs = 0;
    while (!stopped && (seconds == 0 || NowMs() - startedMs < seconds * 1000LL)) {
        const int64_t now = NowMs();
        const int wait = inUse ? static_cast<int>(std::max<int64_t>(0, nextFrameMs - now)) : 1000;
        const bool uses_it = watcher.Wait(wait);
        if (uses_it != inUse) {
            inUse = uses_it;
            if (inUse) {
                ++uses;
                frames = 0;
                sinceMs = nextFrameMs = NowMs();
                Say("IN USE by " + Holders(devicePath) + ": the host camera would turn on now");
            } else {
                const int64_t lasted = std::max<int64_t>(1, NowMs() - sinceMs);
                Say("AT REST: the host camera would turn off now (" + std::to_string(frames) +
                    " frames in " + std::to_string(lasted / 1000) + " s)");
                DrawDark(frame);
                camera.Write(frame);  // so that the next app does not start with an old picture
            }
        }
        if (inUse && NowMs() >= nextFrameMs) {
            Draw(frame, frames);
            if (!camera.Write(frame)) {
                Say("FAILED: " + camera.error());
                return 1;
            }
            ++frames;
            nextFrameMs += 1000 / kFps;
            if (NowMs() - nextFrameMs > 1000) nextFrameMs = NowMs();  // fell behind: do not catch up
        }
    }
    Say("ended: in use " + std::to_string(uses) + " time(s), " + std::to_string(noticed) +
        " opens, closes or events noticed");
    return 0;
}
