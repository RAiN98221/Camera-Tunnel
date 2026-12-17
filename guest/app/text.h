// Every word the VM app shows about the tunnel's state, in one place: the
// window's three lines and its advice line, and the tray icon's tooltip and
// menu line. The wording is the one signed off in docs/mockups/ui.html; the
// states the mockup did not show are worded to match.
#pragma once

#include "guest/app/monitor.h"

#include <string>

namespace cameratunnel {

// Grey is "nothing to say yet"; as an icon it is the plain outline with no
// dot. Blue is only ever an icon: ready, waiting for an app to use the camera.
// The numbers pick the icon (guest/app/resource.h) and the colours.
enum class Tone { Grey, Green, Amber, Red, Blue };

struct StatusRow {
    Tone tone = Tone::Grey;
    std::wstring label;
    std::wstring value;
};

enum class MainButton { Install, Reinstall, Update };

struct WindowText {
    StatusRow rows[3];
    bool hasHint = false;
    Tone hintTone = Tone::Grey;
    std::wstring hint;
    MainButton mainButton = MainButton::Install;
    bool canRemove = false;
    bool canOpenCamera = false;
    Tone icon = Tone::Grey;  // the title bar icon: the tray icon for this state
};

// ownVersion is the version of the program showing the window, which is the
// version an install would put in place.
WindowText DescribeForWindow(const GuestSnapshot& snapshot, uint32_t ownVersion);

struct TrayText {
    Tone icon = Tone::Grey;
    std::wstring tip;   // "Camera Tunnel (VM): ..."
    std::wstring menu;  // the greyed first line of the menu
};
TrayText DescribeForTray(const GuestSnapshot& snapshot);

std::wstring VersionText(uint32_t version);  // "1.1.0"

}  // namespace cameratunnel
