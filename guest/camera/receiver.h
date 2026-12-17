// Receives frames from the host over VMCI on its own thread.
#pragma once

#include "common/vmci_socket.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cameratunnel {

class FrameReceiver {
public:
    FrameReceiver();
    ~FrameReceiver();
    FrameReceiver(const FrameReceiver&) = delete;
    FrameReceiver& operator=(const FrameReceiver&) = delete;

    // Starts connecting to the host and asking for this format. It keeps
    // retrying once a second for as long as the host is unreachable.
    void Start(uint32_t width, uint32_t height, uint32_t fps);

    // Closes the connection (which lets the host release the camera) and
    // stops the thread.
    void Stop();

    // Waits up to timeoutMs for a frame that has not been taken yet. On
    // success the NV12 frame is swapped into `frame`, which must already be
    // sized for the format.
    bool TakeFrame(uint32_t timeoutMs, std::vector<uint8_t>& frame);

    // True while frames have been arriving within the last second.
    bool Live() const;

private:
    void Run();
    void Stream(SOCKET s, std::vector<uint8_t>& back);
    void Report(const std::string& state);

    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t fps_ = 0;
    std::thread thread_;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> stopping_{false};  // set by Stop; ends the thread's socket calls
    std::atomic<SOCKET> socket_{INVALID_SOCKET};
    std::string lastReport_;

    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<uint8_t> latest_;
    bool fresh_ = false;
    std::atomic<uint64_t> lastFrameTick_{0};
};

}  // namespace cameratunnel
