// Resource numbers for cameratunnel-guest.exe (app.rc).
#pragma once

#define IDI_APP 1  // lowest number: the icon Explorer shows for the program

// Tray icons: IDI_TRAY_FIRST + tone * 2 + (1 for a light background), with
// the tones in the order of cameratunnel::Tone (grey = plain, no dot;
// green = live, amber = paused, red = needs attention, blue = ready).
#define IDI_TRAY_FIRST 10
#define IDI_PLAIN_ON_DARK 10
#define IDI_PLAIN_ON_LIGHT 11
#define IDI_LIVE_ON_DARK 12
#define IDI_LIVE_ON_LIGHT 13
#define IDI_PAUSED_ON_DARK 14
#define IDI_PAUSED_ON_LIGHT 15
#define IDI_PROBLEM_ON_DARK 16
#define IDI_PROBLEM_ON_LIGHT 17
#define IDI_READY_ON_DARK 18
#define IDI_READY_ON_LIGHT 19

// The camera DLL, carried inside the program so that one file is all the VM needs.
#define IDR_CAMERA_DLL 100
