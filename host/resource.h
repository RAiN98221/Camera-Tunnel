// Resource numbers for cameratunnel-host.exe (host.rc).
#pragma once

#define IDI_APP 1  // lowest number: the icon Explorer shows for the program

// Tray icons: IDI_TRAY_FIRST + state * 2 + (1 for a light taskbar), with the
// states in the order of cameratunnel::State (ready, live, paused, problem).
// Ready has a blue dot since 1.2.
#define IDI_TRAY_FIRST 10
#define IDI_READY_ON_DARK 10
#define IDI_READY_ON_LIGHT 11
#define IDI_LIVE_ON_DARK 12
#define IDI_LIVE_ON_LIGHT 13
#define IDI_PAUSED_ON_DARK 14
#define IDI_PAUSED_ON_LIGHT 15
#define IDI_PROBLEM_ON_DARK 16
#define IDI_PROBLEM_ON_LIGHT 17
// The outline with no dot, for a title bar with no state to show (the setup
// window while nothing runs, and the runtimes dialog).
#define IDI_PLAIN_ON_DARK 18
#define IDI_PLAIN_ON_LIGHT 19
