// The VM app's window: three status lines, one line of advice, and the
// buttons to install, remove and try the camera. Laid out and worded as in
// the signed-off mockup (docs/mockups/ui.html). It runs with the rights of
// whoever started it; Install and Remove start the program again with
// administrator rights and wait for it.
#pragma once

#include "guest/app/paths.h"

#include <string>

namespace cameratunnel {

struct WindowOptions {
    // For developers, to look at the window without a VM: shows a made-up
    // state (idle, live, paused, problem, hostoff, notinstalled, incomplete,
    // older, noreply, version, checking). Nothing is read or changed, and the
    // title says "demo".
    std::wstring demo;
    int theme = -1;  // -1 as Windows is set, 0 dark, 1 light
};

int RunWindow(HINSTANCE instance, const WindowOptions& options);

}  // namespace cameratunnel
