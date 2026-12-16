#pragma once

#include <cstdint>
#include <vector>

namespace cameratunnel {

// Converts 32-bit BGRX to NV12 (BT.601, limited range: Y 16-235, UV 16-240).
// width and height must be even. dst receives width*height*3/2 bytes: the Y
// plane, then interleaved UV, both top-down with no row padding. bottomUp
// says the source rows are stored last row first, as DirectShow RGB usually is.
void BgraToNv12(const uint8_t* src, int stride, bool bottomUp, int width, int height,
                uint8_t* dst);

// Converts BGRX frames of one size to NV12 of another. The camera decides the
// size it delivers (NVIDIA Broadcast ignores the size it is asked for), so the
// size an app wants is produced here.
//
// A different aspect ratio is handled by cropping the source around its
// centre, never by stretching. Shrinking averages every source pixel under
// each output pixel; enlarging interpolates between the two nearest.
//
// Not thread-safe: use one object per capture callback. It keeps its tables and
// work buffers between calls and rebuilds them only when a size changes.
class FrameScaler {
public:
    // dstWidth and dstHeight must be even. dst receives dstWidth*dstHeight*3/2
    // bytes laid out as BgraToNv12 describes.
    void Convert(const uint8_t* src, int stride, bool bottomUp, int srcWidth, int srcHeight,
                 int dstWidth, int dstHeight, uint8_t* dst);

private:
    // The source pixels that make up one output pixel along one axis: `count`
    // pixels from `first`, with weights (summing to 256) at `weight`.
    struct Span {
        int first;
        int count;
        int weight;
    };
    struct Axis {
        std::vector<Span> spans;
        std::vector<uint16_t> weights;
    };

    static Axis BuildAxis(int srcSize, int dstSize, double cropStart, double cropSize);
    void Prepare(int srcWidth, int srcHeight, int dstWidth, int dstHeight);
    void ScaleRowHorizontally(const uint8_t* srcRow);

    int srcWidth_ = 0;
    int srcHeight_ = 0;
    int dstWidth_ = 0;
    int dstHeight_ = 0;
    Axis horizontal_;
    Axis vertical_;
    std::vector<uint16_t> row_;      // one source row scaled across, x256, 3 per pixel
    std::vector<uint32_t> sum_;      // weighted sum of such rows, x65536
    std::vector<uint8_t> scaled_;    // the scaled picture, BGRX, top-down
};

}  // namespace cameratunnel
