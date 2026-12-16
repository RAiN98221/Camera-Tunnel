#include "host/convert.h"

#include <algorithm>
#include <cmath>

namespace cameratunnel {

namespace {

inline uint8_t Luma(int b, int g, int r) {
    return static_cast<uint8_t>(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
}

}  // namespace

void BgraToNv12(const uint8_t* src, int stride, bool bottomUp, int width, int height,
                uint8_t* dst) {
    uint8_t* yPlane = dst;
    uint8_t* uvPlane = dst + static_cast<size_t>(width) * height;

    for (int y = 0; y < height; y += 2) {
        const int srcRow0 = bottomUp ? height - 1 - y : y;
        const int srcRow1 = bottomUp ? srcRow0 - 1 : srcRow0 + 1;
        const uint8_t* p0 = src + static_cast<size_t>(srcRow0) * stride;
        const uint8_t* p1 = src + static_cast<size_t>(srcRow1) * stride;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * width;
        uint8_t* y1 = y0 + width;
        uint8_t* uv = uvPlane + static_cast<size_t>(y / 2) * width;

        for (int x = 0; x < width; x += 2) {
            const int b00 = p0[0], g00 = p0[1], r00 = p0[2];
            const int b01 = p0[4], g01 = p0[5], r01 = p0[6];
            const int b10 = p1[0], g10 = p1[1], r10 = p1[2];
            const int b11 = p1[4], g11 = p1[5], r11 = p1[6];

            y0[0] = Luma(b00, g00, r00);
            y0[1] = Luma(b01, g01, r01);
            y1[0] = Luma(b10, g10, r10);
            y1[1] = Luma(b11, g11, r11);

            // One chroma sample per 2x2 block, from the block's average colour.
            const int b = (b00 + b01 + b10 + b11 + 2) >> 2;
            const int g = (g00 + g01 + g10 + g11 + 2) >> 2;
            const int r = (r00 + r01 + r10 + r11 + 2) >> 2;
            uv[0] = static_cast<uint8_t>(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128);
            uv[1] = static_cast<uint8_t>(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128);

            p0 += 8;
            p1 += 8;
            y0 += 2;
            y1 += 2;
            uv += 2;
        }
    }
}

FrameScaler::Axis FrameScaler::BuildAxis(int srcSize, int dstSize, double cropStart,
                                         double cropSize) {
    Axis axis;
    axis.spans.reserve(static_cast<size_t>(dstSize));
    const double scale = cropSize / dstSize;  // source pixels per output pixel
    std::vector<double> exact;

    for (int i = 0; i < dstSize; ++i) {
        int first = 0;
        exact.clear();
        if (scale > 1.0) {
            // Shrinking: every source pixel the output pixel covers, weighted
            // by how much of it is covered.
            const double low = cropStart + i * scale;
            const double high = low + scale;
            first = std::clamp(static_cast<int>(std::floor(low)), 0, srcSize - 1);
            const int last = std::clamp(static_cast<int>(std::ceil(high)) - 1, first, srcSize - 1);
            for (int p = first; p <= last; ++p) {
                exact.push_back(std::max(0.0, std::min(high, p + 1.0) - std::max(low, double(p))));
            }
        } else {
            // Same size or enlarging: blend the two pixels around the centre.
            const double centre = cropStart + (i + 0.5) * scale - 0.5;
            const double base = std::floor(centre);
            const double fraction = centre - base;
            first = std::clamp(static_cast<int>(base), 0, srcSize - 1);
            const int second = std::clamp(static_cast<int>(base) + 1, 0, srcSize - 1);
            if (second == first) {
                exact.push_back(1.0);
            } else {
                exact.push_back(1.0 - fraction);
                exact.push_back(fraction);
            }
        }

        // Whole-number weights that sum to exactly 256, so a flat colour stays
        // exactly that colour. The rounding error goes to the largest weight.
        double total = 0;
        for (const double w : exact) total += w;
        if (total <= 0) {
            exact.assign(1, 1.0);
            total = 1.0;
        }
        const int offset = static_cast<int>(axis.weights.size());
        int sum = 0;
        int largest = 0;
        for (size_t k = 0; k < exact.size(); ++k) {
            const int w = static_cast<int>(std::lround(exact[k] / total * 256.0));
            axis.weights.push_back(static_cast<uint16_t>(w));
            sum += w;
            if (w > axis.weights[static_cast<size_t>(offset + largest)]) {
                largest = static_cast<int>(k);
            }
        }
        axis.weights[static_cast<size_t>(offset + largest)] =
            static_cast<uint16_t>(axis.weights[static_cast<size_t>(offset + largest)] + 256 - sum);
        axis.spans.push_back(Span{first, static_cast<int>(exact.size()), offset});
    }
    return axis;
}

void FrameScaler::Prepare(int srcWidth, int srcHeight, int dstWidth, int dstHeight) {
    if (srcWidth == srcWidth_ && srcHeight == srcHeight_ && dstWidth == dstWidth_ &&
        dstHeight == dstHeight_) {
        return;
    }
    srcWidth_ = srcWidth;
    srcHeight_ = srcHeight;
    dstWidth_ = dstWidth;
    dstHeight_ = dstHeight;

    // The largest centred part of the source with the output's shape.
    double cropWidth = srcWidth;
    double cropHeight = srcHeight;
    if (static_cast<int64_t>(srcWidth) * dstHeight > static_cast<int64_t>(srcHeight) * dstWidth) {
        cropWidth = static_cast<double>(srcHeight) * dstWidth / dstHeight;  // source is wider
    } else {
        cropHeight = static_cast<double>(srcWidth) * dstHeight / dstWidth;  // source is taller
    }
    horizontal_ = BuildAxis(srcWidth, dstWidth, (srcWidth - cropWidth) / 2, cropWidth);
    vertical_ = BuildAxis(srcHeight, dstHeight, (srcHeight - cropHeight) / 2, cropHeight);

    row_.assign(static_cast<size_t>(dstWidth) * 3, 0);
    sum_.assign(static_cast<size_t>(dstWidth) * 3, 0);
    scaled_.assign(static_cast<size_t>(dstWidth) * dstHeight * 4, 0);
}

void FrameScaler::ScaleRowHorizontally(const uint8_t* srcRow) {
    const uint16_t* weights = horizontal_.weights.data();
    uint16_t* out = row_.data();
    for (const Span& span : horizontal_.spans) {
        const uint8_t* p = srcRow + static_cast<size_t>(span.first) * 4;
        const uint16_t* w = weights + span.weight;
        uint32_t b = 0, g = 0, r = 0;
        for (int k = 0; k < span.count; ++k) {
            b += p[0] * w[k];
            g += p[1] * w[k];
            r += p[2] * w[k];
            p += 4;
        }
        out[0] = static_cast<uint16_t>(b);
        out[1] = static_cast<uint16_t>(g);
        out[2] = static_cast<uint16_t>(r);
        out += 3;
    }
}

void FrameScaler::Convert(const uint8_t* src, int stride, bool bottomUp, int srcWidth,
                          int srcHeight, int dstWidth, int dstHeight, uint8_t* dst) {
    if (srcWidth == dstWidth && srcHeight == dstHeight) {
        BgraToNv12(src, stride, bottomUp, srcWidth, srcHeight, dst);
        return;
    }
    Prepare(srcWidth, srcHeight, dstWidth, dstHeight);

    const size_t values = static_cast<size_t>(dstWidth) * 3;
    int rowInBuffer = -1;  // which source row row_ holds; rows are visited in order
    for (int y = 0; y < dstHeight; ++y) {
        const Span& span = vertical_.spans[static_cast<size_t>(y)];
        std::fill(sum_.begin(), sum_.end(), 0u);
        for (int k = 0; k < span.count; ++k) {
            const int srcY = span.first + k;
            if (srcY != rowInBuffer) {
                const int stored = bottomUp ? srcHeight - 1 - srcY : srcY;
                ScaleRowHorizontally(src + static_cast<size_t>(stored) * stride);
                rowInBuffer = srcY;
            }
            const uint32_t weight = vertical_.weights[static_cast<size_t>(span.weight + k)];
            const uint16_t* in = row_.data();
            uint32_t* sum = sum_.data();
            for (size_t i = 0; i < values; ++i) sum[i] += in[i] * weight;
        }
        uint8_t* out = scaled_.data() + static_cast<size_t>(y) * dstWidth * 4;
        const uint32_t* sum = sum_.data();
        for (int x = 0; x < dstWidth; ++x) {
            out[0] = static_cast<uint8_t>((sum[0] + 32768) >> 16);
            out[1] = static_cast<uint8_t>((sum[1] + 32768) >> 16);
            out[2] = static_cast<uint8_t>((sum[2] + 32768) >> 16);
            out += 4;
            sum += 3;
        }
    }
    BgraToNv12(scaled_.data(), dstWidth * 4, false, dstWidth, dstHeight, dst);
}

}  // namespace cameratunnel
