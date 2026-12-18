#include "linux/loopback.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace cameratunnel {

namespace {

int Ioctl(int fd, unsigned long request, void* argument) {
    int result;
    do {
        result = ioctl(fd, request, argument);
    } while (result == -1 && errno == EINTR);
    return result;
}

// A fixed-size field that need not end in a zero.
template <size_t N>
std::string Text(const __u8 (&field)[N]) {
    const char* start = reinterpret_cast<const char*>(field);
    return std::string(start, strnlen(start, N));
}

}  // namespace

std::string FindLoopback(const std::string& name, std::vector<std::string>* seen) {
    std::string found;
    DIR* dev = opendir("/dev");
    if (!dev) return found;
    while (const dirent* entry = readdir(dev)) {
        if (strncmp(entry->d_name, "video", 5) != 0) continue;
        const std::string path = std::string("/dev/") + entry->d_name;
        const int fd = open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd == -1) {
            if (seen) seen->push_back(path + ": cannot be opened: " + strerror(errno));
            continue;
        }
        v4l2_capability capability{};
        const bool answered = Ioctl(fd, VIDIOC_QUERYCAP, &capability) == 0;
        close(fd);
        const std::string driver = Text(capability.driver);
        const std::string card = Text(capability.card);
        if (seen) seen->push_back(path + ": driver \"" + driver + "\", name \"" + card + "\"");
        const bool ours = answered && driver == "v4l2 loopback" && card == name;
        if (ours) {
            found = path;
            break;
        }
    }
    closedir(dev);
    return found;
}

Loopback::~Loopback() {
    Close();
}

bool Loopback::Fail(const char* what) {
    error_ = std::string(what) + ": " + strerror(errno);
    Close();
    return false;
}

bool Loopback::Open(const std::string& path, uint32_t width, uint32_t height, uint32_t fps) {
    Close();
    error_.clear();
    fd_ = open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ == -1) return Fail("cannot open the device");

    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    v4l2_pix_format& picture = format.fmt.pix;
    picture.width = width;
    picture.height = height;
    picture.pixelformat = V4L2_PIX_FMT_NV12;
    picture.field = V4L2_FIELD_NONE;
    picture.bytesperline = width;
    picture.sizeimage = width * height * 3 / 2;
    picture.colorspace = V4L2_COLORSPACE_SMPTE170M;  // BT.601, limited range
    if (Ioctl(fd_, VIDIOC_S_FMT, &format) == -1) return Fail("the device refused the format");
    // The driver may change what it is asked for, and may have been left with
    // another program's format.
    if (picture.width != width || picture.height != height ||
        picture.pixelformat != V4L2_PIX_FMT_NV12) {
        errno = EINVAL;
        return Fail("the device chose another format");
    }

    v4l2_streamparm rate{};
    rate.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    rate.parm.output.timeperframe.numerator = 1;
    rate.parm.output.timeperframe.denominator = fps;
    Ioctl(fd_, VIDIOC_S_PARM, &rate);  // only what apps are told; not needed for the picture

    if (!MapBuffers(width * height * 3 / 2)) return Fail("no buffers for the picture");
    int type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    if (Ioctl(fd_, VIDIOC_STREAMON, &type) == -1) return Fail("the device does not start");
    return true;
}

bool Loopback::MapBuffers(size_t frameBytes) {
    v4l2_requestbuffers request{};
    // As many as the driver was loaded with (max_buffers), so that the one being
    // filled is never the one an app is reading. Asking for fewer would make
    // the driver use fewer for everyone, until it is loaded again.
    request.count = 8;
    request.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    request.memory = V4L2_MEMORY_MMAP;
    if (Ioctl(fd_, VIDIOC_REQBUFS, &request) == -1) return false;
    for (uint32_t i = 0; i < request.count; ++i) {
        v4l2_buffer buffer{};
        buffer.type = request.type;
        buffer.memory = request.memory;
        buffer.index = i;
        if (Ioctl(fd_, VIDIOC_QUERYBUF, &buffer) == -1) return false;
        if (buffer.length < frameBytes) {
            errno = ENOBUFS;
            return false;
        }
        void* start = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_,
                           static_cast<off_t>(buffer.m.offset));
        if (start == MAP_FAILED) return false;
        buffers_.push_back({start, buffer.length, buffer.m.offset});
    }
    if (buffers_.empty()) errno = ENOBUFS;
    return !buffers_.empty();
}

// The device counts as closed only once nothing of it is mapped any more.
void Loopback::Close() {
    for (const Buffer& buffer : buffers_) munmap(buffer.start, buffer.size);
    buffers_.clear();
    shown_ = 0;
    if (fd_ != -1) close(fd_);
    fd_ = -1;
}

bool Loopback::Write(const std::vector<uint8_t>& frame) {
    const auto failed = [this] {
        error_ = std::string("cannot show a frame: ") + strerror(errno);
        return false;
    };
    v4l2_buffer buffer{};
    buffer.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    buffer.memory = V4L2_MEMORY_MMAP;
    // Take one back first, once all have been given away. The 0.12 driver
    // answers with the newest, which an app may be reading at this moment, so
    // its answer is not used: the buffers simply take turns. With a driver
    // that answers with the oldest that is the same one.
    if (shown_ >= buffers_.size() && Ioctl(fd_, VIDIOC_DQBUF, &buffer) == -1) return failed();
    const uint32_t turn = static_cast<uint32_t>(shown_ % buffers_.size());
    // Which memory belongs to that number can change: in the 0.12 driver an
    // app that asks for fewer buffers makes several numbers share one.
    buffer = {};
    buffer.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = turn;
    if (Ioctl(fd_, VIDIOC_QUERYBUF, &buffer) == -1) return failed();
    const auto mapped = std::find_if(buffers_.begin(), buffers_.end(), [&](const Buffer& one) {
        return one.offset == buffer.m.offset;
    });
    if (mapped == buffers_.end() || frame.size() > mapped->size) {
        errno = ENOBUFS;
        return failed();
    }
    memcpy(mapped->start, frame.data(), frame.size());
    buffer = {};
    buffer.type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = turn;
    buffer.bytesused = static_cast<uint32_t>(frame.size());
    buffer.field = V4L2_FIELD_NONE;  // no time given: the driver puts its own
    if (Ioctl(fd_, VIDIOC_QBUF, &buffer) == -1) return failed();
    ++shown_;
    return true;
}

}  // namespace cameratunnel
