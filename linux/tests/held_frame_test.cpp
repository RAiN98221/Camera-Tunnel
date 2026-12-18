// An app that takes its time: it takes a picture from the camera, keeps it for
// longer than it takes the next one to arrive, and looks whether it changed in
// the meantime. It must not, or apps would show torn pictures. Run while the
// probe is showing its own. Usage: held-frame-test <device>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr int kWidth = 1920;
constexpr int kHeight = 1080;

// One row from the top, the middle and the bottom: the bar crosses them all.
std::vector<uint8_t> Sample(const uint8_t* picture) {
    std::vector<uint8_t> rows;
    for (const int row : {10, kHeight / 2, kHeight - 10}) {
        rows.insert(rows.end(), picture + row * kWidth, picture + (row + 1) * kWidth);
    }
    return rows;
}

int Fail(const char* what) {
    std::perror(what);
    return 1;
}

}  // namespace

int main(int argc, char** argv) {
    const int fd = argc > 1 ? open(argv[1], O_RDWR) : -1;
    if (fd == -1) return Fail("open");
    v4l2_requestbuffers request{};
    request.count = 4;
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &request) == -1) return Fail("REQBUFS");
    std::vector<uint8_t*> pictures;
    for (uint32_t i = 0; i < request.count; ++i) {
        v4l2_buffer buffer{};
        buffer.type = request.type;
        buffer.memory = request.memory;
        buffer.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &buffer) == -1) return Fail("QUERYBUF");
        void* start = mmap(nullptr, buffer.length, PROT_READ, MAP_SHARED, fd,
                           static_cast<off_t>(buffer.m.offset));
        if (start == MAP_FAILED) return Fail("mmap");
        pictures.push_back(static_cast<uint8_t*>(start));
        if (ioctl(fd, VIDIOC_QBUF, &buffer) == -1) return Fail("QBUF");
    }
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &type) == -1) return Fail("STREAMON");

    int changed = 0;
    constexpr int kPictures = 25;
    for (int i = 0; i < kPictures + 2; ++i) {
        v4l2_buffer buffer{};
        buffer.type = request.type;
        buffer.memory = request.memory;
        if (ioctl(fd, VIDIOC_DQBUF, &buffer) == -1) return Fail("DQBUF");
        if (buffer.index >= pictures.size()) return 1;
        const std::vector<uint8_t> before = Sample(pictures[buffer.index]);
        usleep(50'000);  // the next picture comes after 33 ms, the one after that after 67
        if (i >= 2 && Sample(pictures[buffer.index]) != before) ++changed;
        if (ioctl(fd, VIDIOC_QBUF, &buffer) == -1) return Fail("QBUF");
    }
    std::printf("%d pictures held for 50 ms: %d changed meanwhile\n", kPictures, changed);
    return changed == 0 ? 0 : 1;
}
