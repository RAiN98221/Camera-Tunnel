// Starting other programs from the VM app: itself with administrator rights,
// its tray icon, its window, and the Windows Camera app. Always by full path
// or by a fixed name; never through a shell command line.
#pragma once

#include "guest/app/setup.h"

namespace cameratunnel {

// Starts this program again with administrator rights (Windows asks the user)
// and the given switches, waits for it and returns what it reports. Call it
// on a thread that has COM started.
//
// "A process above the desktop" below is one for which RunsAboveDesktop()
// (common/desktop_rights.h) is true: it has rights Explorer has not.
SetupResult RunElevatedAndWait(HWND owner, const wchar_t* switches);

// The installed copy's tray icon. False if it is not installed or does not
// start. It never gets rights above the desktop's: when this process has
// them, the desktop (Explorer) is asked to start it instead. Call it on a
// thread that has COM started.
bool StartTray();

// Starts a program, by full path, with the rights of the desktop instead of
// this process's: Explorer, which runs with the user's ordinary rights, is
// asked to start it. For a program that must not inherit this process's
// rights. False if there is no desktop to ask. Needs COM started, and, in a
// process above the desktop, PrepareDesktopStarts() called first.
bool StartFromDesktop(const std::wstring& path, const wchar_t* switches);

// Asking Explorer means taking COM objects from a program with fewer rights
// than this one may have. A process above the desktop must not let such a
// program hand it an object that brings its own code for being unpacked, so
// it switches that off for itself (COM's strong unmarshalling policy) before
// it asks. Call this once, on a thread that has COM started, before anything
// is started through the desktop. In any other process it does nothing and
// returns true. If it returns false, nothing is
// started through the desktop in this process: StartTray and OpenCameraApp
// then do nothing.
bool PrepareDesktopStarts();

// What PrepareDesktopStarts does in a process above the desktop, on its own:
// for the developer test, which is not one.
bool UseStrictUnmarshalling();

// This program's window: a new one, or the open one brought to the front.
// Never with rights above the desktop's: when this process has them, the
// desktop is asked to start it, as for the tray icon.
bool OpenAppWindow();

bool OpenCameraApp(HWND owner);

// Whether the path is on a network or shared drive. A program started with
// administrator rights often cannot see those, so an install from one fails.
bool OnNetworkDrive(const std::wstring& path);

std::wstring ProcessPath(DWORD processId);

}  // namespace cameratunnel
