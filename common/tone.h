// The colour of a state, shared by the VM app and the host program's windows.
// No Windows headers here: the VM app's text code, which has sockets in
// reach, includes this before <winsock2.h>.
#pragma once

namespace cameratunnel {

// Grey is "nothing to say yet"; as an icon it is the plain outline with no
// dot. Blue is only ever an icon: ready, waiting for an app to use the camera.
// The numbers pick the icons (guest/app/resource.h, host/resource.h) and the
// colours (common/window_kit.h).
enum class Tone { Grey, Green, Amber, Red, Blue };

inline constexpr int kToneCount = 5;

}  // namespace cameratunnel
