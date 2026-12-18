#include "linux/loopback.h"

#include <cerrno>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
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
    return true;
}

void Loopback::Close() {
    if (fd_ != -1) close(fd_);
    fd_ = -1;
}

bool Loopback::Write(const std::vector<uint8_t>& frame) {
    ssize_t written;
    do {
        written = write(fd_, frame.data(), frame.size());
    } while (written == -1 && errno == EINTR);
    if (written == static_cast<ssize_t>(frame.size())) return true;
    if (written != -1) errno = EIO;  // a part of a frame: the sizes do not agree
    error_ = std::string("cannot write a frame: ") + strerror(errno);
    return false;
}

}  // namespace cameratunnel
