// The VM's icon next to the clock (cameratunnel-guest.exe --tray): shows
// whether the tunnel is working, by asking the host program every two
// seconds. It only shows; the camera works the same with or without it.
#pragma once

#include "guest/app/paths.h"

namespace cameratunnel {

// Runs the tray icon until it is told to exit. atSignIn is set when Windows
// started it at sign-in: it then ends at once if the user has switched the
// icon off. One icon per session; a later start replaces the running one, so
// that an update takes over from the old version.
int RunTray(HINSTANCE instance, bool atSignIn);

}  // namespace cameratunnel
