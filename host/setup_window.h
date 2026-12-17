// The host program's two windows, as signed off in docs/mockups/ui.html:
//
//   the setup window (no switch on a copy that is not installed, --setup):
//     what is installed and running, Install / Update / Reinstall, Remove,
//     Open or Start, "Get the runtimes…" and the sign-in check box;
//   the "Runtimes for the panel" dialog (--runtimes): which of the panel's two
//     Microsoft runtimes is missing, with a button per runtime that opens
//     Microsoft's page for it in the browser.
//
// Each is one per session: a second start brings the open one to the front.
// Neither ever runs with more rights than the desktop's (main.cpp refuses to
// start so), and both start programs only by full path: this program's own
// file and the installed one, and the panel beside it.
#pragma once

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>

#include <string>

namespace cameratunnel {

struct WindowOptions {
    // With --demo: a made-up state, shown without taking the focus, and no
    // button does anything. The setup window takes words separated by commas
    // (see SetupDemoKnown); the dialog takes ok, missing, net or war.
    std::wstring demo;
    int theme = -1;  // 0 dark, 1 light, -1 as Windows is set (--theme dark|light)
};

int RunSetupWindow(HINSTANCE instance, const WindowOptions& options);
int RunRuntimesWindow(HINSTANCE instance, const WindowOptions& options);

// Whether --demo names a state these windows can show.
bool SetupDemoKnown(const std::wstring& demo);
bool RuntimesDemoKnown(const std::wstring& demo);

}  // namespace cameratunnel
