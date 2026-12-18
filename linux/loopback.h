// The camera that apps in the Ubuntu VM see: a v4l2loopback device. Whatever
// is put into it comes out at the other end as a camera picture.
//
// Frames go in through mapped buffers (REQBUFS, STREAMON, QBUF), never through
// write(). With write() the 0.12 driver does not notice that the writer has
// gone: with exclusive_caps it then never takes another one until the module
// is loaded again (seen on 2026-12-18: the second start was refused).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cameratunnel {

// The name the device is given when the module is loaded (card_label), and so
// the name apps show. The same as in the Windows VM (guest/ids.h).
inline constexpr char kCameraName[] = "NVIDIA Broadcast (Host)";

// The path of the v4l2loopback device with that name, or an empty string.
// Looks at every /dev/video*; opens each for a moment. `seen`, if given, gets
// one line per device saying what it is or why it could not be opened.
std::string FindLoopback(const std::string& name, std::vector<std::string>* seen = nullptr);

class Loopback {
public:
    Loopback() = default;
    ~Loopback();
    Loopback(const Loopback&) = delete;
    Loopback& operator=(const Loopback&) = delete;

    // Opens the device for writing and fixes its format: NV12, BT.601 limited
    // range, no row padding, the same as on the wire (common/protocol.h). As
    // long as it stays open, and has been written to once, apps see a camera.
    // On failure the result is false and error() says what went wrong.
    bool Open(const std::string& path, uint32_t width, uint32_t height, uint32_t fps);
    void Close();

    // Shows one whole frame, sized for the format. Does not wait for a reader.
    bool Write(const std::vector<uint8_t>& frame);

    int fd() const { return fd_; }
    const std::string& error() const { return error_; }

private:
    struct Buffer {
        void* start;
        size_t size;
        uint32_t offset;  // how the driver names it
    };

    bool Fail(const char* what);
    bool MapBuffers(size_t frameBytes);

    int fd_ = -1;
    std::vector<Buffer> buffers_;  // the driver's, mapped into this process
    uint64_t shown_ = 0;           // frames so far
    std::string error_;
};

}  // namespace cameratunnel
