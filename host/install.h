// Installing the host program for the signed-in user and removing it again:
// the work behind --install and --uninstall, and behind the setup window's
// buttons. Nothing here needs administrator rights, and nothing runs with them
// (main.cpp refuses to start above the desktop).
//
// Install puts in place, in this order:
//   %LOCALAPPDATA%\Programs\Camera Tunnel\cameratunnel-host.exe and panel\
//   the sign-in entry (HKCU Run, value "Camera Tunnel Host"), unless the user
//     switched it off in the panel
//   the Start menu shortcut "Camera Tunnel"
//   the entry under Settings > Apps > Installed apps
// and starts the installed copy. Remove takes all of it away again, and the
// saved settings; the log folder stays.
#pragma once

#include <string>

namespace cameratunnel {

// Held by the copy that is running (started with kRunSwitch).
inline constexpr wchar_t kInstanceMutex[] = L"Local\\CameraTunnelHost";
// Set to make that copy end; see CreateStopEvent in main.cpp.
inline constexpr wchar_t kStopEvent[] = L"Local\\CameraTunnelHostStop";

// The entry under "Installed apps": per user, like everything else here.
inline constexpr wchar_t kUninstallKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CameraTunnelHost";
inline constexpr wchar_t kUninstallSwitch[] = L"--uninstall";
// Added to the command that Installed apps runs: say at the end how it went,
// because nothing else is on screen then.
inline constexpr wchar_t kFromAppsSwitch[] = L"--from-apps";

// A program cannot delete its own running file, and having Windows delete it
// at the next restart needs administrator rights. So when the installed copy
// removes itself, its file is moved into the log folder under the first of
// these names that is free; the next install deletes them. More than one,
// because a copy removed earlier may still be running under the first (its
// closing message left open), and a running file cannot be replaced.
inline constexpr const wchar_t* kRemovedExeNames[] = {
    L"cameratunnel-host.removed.exe",
    L"cameratunnel-host.removed-2.exe",
    L"cameratunnel-host.removed-3.exe",
};

// The window classes of the setup window and the "Runtimes for the panel"
// dialog (host/setup_window), so that Install and Remove can find the ones
// that hold the installed program file open.
inline constexpr wchar_t kSetupWindowClass[] = L"CameraTunnelHostSetup";
inline constexpr wchar_t kRuntimesWindowClass[] = L"CameraTunnelHostRuntimes";

// Asks every setup window and runtimes dialog that runs from the given program
// file (compared as files), other than this process's own, to close, and
// waits up to `waitMs` for their processes to end. True if none is left. A
// window in the middle of an install (the runtimes' too) or a removal does not
// close.
bool CloseWindowsOf(const std::wstring& exePath, unsigned long waitMs);

// Full path of the Start menu shortcut; empty if the folder cannot be found.
std::wstring ShortcutPath();

// The panel's program file beside the given host program file.
std::wstring PanelPathBeside(const std::wstring& hostExePath);

bool HostRunning();

// Asks a running copy to exit and waits up to ten seconds for it. True if
// none is left running.
bool StopRunningInstance();

// Starts the given copy of this program with kRunSwitch, by its full path.
bool StartHostProgram(const std::wstring& exePath);

// Starts the panel beside the given host program file, by its full path.
// False if it is not there or does not start.
bool StartPanelBeside(const std::wstring& hostExePath);

// Starts this program's own file again with the given switches, which must be
// this program's own fixed words (the setup window's "Get the runtimes…").
bool StartThisProgram(const std::wstring& switches);

enum class InstallResult {
    Done,
    PanelNotReplaced,  // installed and running, but an open panel kept its old files
    DidNotStop,        // the running copy did not stop; nothing was changed
    WindowBusy,        // a window of the installed copy is installing something; nothing was changed
    NotStarted,        // installed, but the installed copy could not be started
    Failed,            // something could not be written; the log says what
};
InstallResult Install();

enum class RemoveResult {
    Done,
    DidNotStop,  // the running copy did not stop; nothing was changed
    WindowBusy,  // as in InstallResult
    Incomplete,  // something is left; the log says what
};
RemoveResult Uninstall();

}  // namespace cameratunnel
