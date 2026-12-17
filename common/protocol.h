// Camera Tunnel wire format, shared by the host program and the guest camera.
//
// Transport: VMCI stream socket. The guest connects to the host (CID 2) on
// kVmciPort. One connection carries one video stream:
//
//   guest -> host   Hello        the size and rate the guest wants
//   host  -> guest  Format       what the host will send, or a refusal
//   host  -> guest  FrameHeader + NV12 payload, repeated
//
// The guest closes the socket to stop the stream.
//
// A second, separate kind of connection, on kVmciStatusPort, is how the VM's
// tray icon learns what the host program is doing, without touching the video
// connection. One exchange per connection:
//
//   guest -> host   StatusQuery
//   host  -> guest  StatusReply
//
// The guest closes after reading the reply; the host closes shortly after
// sending it in any case. Asking for the status never counts as the VM
// wanting the camera.
//
// All fields are little-endian; both ends are x64 Windows, so structs are
// sent as they are.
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

// The picture sizes there are, all at kVideoFps. The guest camera offers
// exactly these to the apps in the VM (the first is the default), asks the
// host for nothing else and accepts nothing else from the camera service; the
// host refuses any other size. Each is one the host's NVIDIA Broadcast camera
// offers itself.
struct VideoSize {
    uint32_t width;
    uint32_t height;
};
inline constexpr VideoSize kVideoSizes[] = {
    {1920, 1080}, {1280, 720}, {960, 540}, {640, 480}, {640, 360}};
inline constexpr uint32_t kVideoFps = 30;

constexpr bool IsVideoSize(uint32_t width, uint32_t height) {
    for (const VideoSize& size : kVideoSizes) {
        if (size.width == width && size.height == height) return true;
    }
    return false;
}

enum class Status : uint32_t {
    Ok = 0,
    BadVersion = 1,         // protocol versions differ
    UnsupportedFormat = 2,  // the camera cannot produce the requested size or rate
    CameraUnavailable = 3,  // NVIDIA Broadcast camera could not be opened; retry later
    Paused = 4,             // the user paused the camera on the host; retry later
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

// ---- status channel ---------------------------------------------------------

inline constexpr uint32_t kVmciStatusPort = 47001;

// Version of the two structs below, separate from the video stream's. A later
// version may only add fields at the end of StatusReply, so the first
// sizeof(StatusReply) bytes of any reply can always be read and its version
// checked.
inline constexpr uint32_t kStatusVersion = 1;

// The largest size and the highest rate a reply states: the limits of a
// stream, so a reply outside them is not from a host program that works. The
// rate is measured, and with a 60 fps camera can come out a little above 60;
// the host caps what it reports at these.
inline constexpr uint32_t kMaxStatusWidth = 3840;
inline constexpr uint32_t kMaxStatusHeight = 2160;
inline constexpr uint32_t kMaxStatusFpsTimes10 = 600;

// What the host program is doing, as far as the VM is told. No names, paths
// or anything else about the host: only what the VM's tray icon shows.
enum class HostState : uint32_t {
    Ready = 0,          // running, waiting for the VM to use the camera
    Live = 1,           // streaming to the VM
    Paused = 2,         // the user paused the camera on the host
    CameraProblem = 3,  // the VM asked for the camera and the host could not open it
};

// guest -> host, once, straight after connecting.
struct StatusQuery {
    uint32_t magic;    // kMagic
    uint32_t version;  // kStatusVersion
};

// host -> guest, once. Sent whatever version the query had, always in the
// host's own version, so the guest can tell "different version" from "not
// running". If the versions differ the guest trusts only magic and version.
struct StatusReply {
    uint32_t magic;        // kMagic
    uint32_t version;      // kStatusVersion
    uint32_t state;        // HostState
    uint32_t width;        // of the stream, at most kMaxStatusWidth; zero unless Live
    uint32_t height;       // at most kMaxStatusHeight; zero unless Live
    uint32_t fpsTimes10;   // frames sent in the last second, times ten, at most
                           // kMaxStatusFpsTimes10; zero unless Live
    uint32_t hostVersion;  // VersionNumber() of the host program
};

#pragma pack(pop)

static_assert(sizeof(Hello) == 20);
static_assert(sizeof(Format) == 24);
static_assert(sizeof(FrameHeader) == 24);
static_assert(sizeof(StatusQuery) == 8);
static_assert(sizeof(StatusReply) == 28);

// A program version as one number, for StatusReply::hostVersion: 1.1.0 is 0x010100.
constexpr uint32_t VersionNumber(uint32_t major, uint32_t minor, uint32_t patch) {
    return (major & 0xFF) << 16 | (minor & 0xFF) << 8 | (patch & 0xFF);
}

constexpr uint32_t Nv12Bytes(uint32_t width, uint32_t height) {
    return width * height * 3u / 2u;
}

}  // namespace cameratunnel
