// Camera Tunnel wire format, shared by the host program and the guest camera.
//
// Transport: VMCI stream socket. The guest connects to the host (CID 2) on
// kVmciPort. One connection carries one video stream:
//
//   guest -> host   Hello        the size and rate the guest wants
//   host  -> guest  Format       what the host will send, or a refusal
//   host  -> guest  FrameHeader + NV12 payload, repeated
//
// The guest closes the socket to stop the stream. All fields are
// little-endian; both ends are x64 Windows, so structs are sent as they are.
#pragma once

#include <cstdint>

namespace cameratunnel {

inline constexpr uint32_t kMagic = 0x4E545443;       // bytes "CTTN"
inline constexpr uint32_t kProtocolVersion = 1;
inline constexpr uint32_t kVmciPort = 47000;
inline constexpr uint32_t kFourccNV12 = 0x3231564E;  // bytes "NV12"

// Upper bound on a frame payload (3840x2160 NV12); larger sizes are a
// protocol error and the receiver drops the connection.
inline constexpr uint32_t kMaxPayloadBytes = 3840u * 2160u * 3u / 2u;

enum class Status : uint32_t {
    Ok = 0,
    BadVersion = 1,         // protocol versions differ
    UnsupportedFormat = 2,  // the camera cannot produce the requested size or rate
    CameraUnavailable = 3,  // NVIDIA Broadcast camera could not be opened; retry later
};

#pragma pack(push, 1)

// guest -> host, once, straight after connecting.
struct Hello {
    uint32_t magic;    // kMagic
    uint32_t version;  // kProtocolVersion
    uint32_t width;
    uint32_t height;
    uint32_t fps;
};

// host -> guest, once, in reply to Hello. If status is not Ok the host
// closes the connection after sending it and the other fields are zero.
struct Format {
    uint32_t magic;   // kMagic
    uint32_t status;  // Status
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t fourcc;  // kFourccNV12
};

// host -> guest, before every frame. payloadBytes of NV12 follow: the Y
// plane (width x height), then the interleaved UV plane (width x height/2),
// both top-down with no row padding. Colour is BT.601, limited range.
struct FrameHeader {
    uint32_t magic;         // kMagic
    uint32_t payloadBytes;  // Nv12Bytes(width, height)
    uint64_t sequence;      // counts captured frames, so gaps show dropped ones
    int64_t hostTime100ns;  // host capture time; diagnostic only, clocks differ
};

#pragma pack(pop)

static_assert(sizeof(Hello) == 20);
static_assert(sizeof(Format) == 24);
static_assert(sizeof(FrameHeader) == 24);

constexpr uint32_t Nv12Bytes(uint32_t width, uint32_t height) {
    return width * height * 3u / 2u;
}

}  // namespace cameratunnel
