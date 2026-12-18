// What the user chose, kept in HKCU\Software\CameraTunnel, and the entry that
// starts the host program at sign-in.
#pragma once

#include <string>

namespace cameratunnel {

inline constexpr wchar_t kDefaultCamera[] = L"Camera (NVIDIA Broadcast)";

struct Settings {
    std::wstring camera = kDefaultCamera;  // DirectShow camera name
    bool paused = false;                   // remembered, so a paused camera stays paused
    bool notifications = true;
};

// A camera name this program will store, send and show: 1 to 128 characters,
// none of them control characters. Names from the registry, the command line
// and the control pipe all pass through this.
bool IsValidCameraName(const std::wstring& name);

// Missing or invalid values come back as the defaults above.
Settings LoadSettings();
bool SaveSettings(const Settings& settings);
void DeleteSettings();

// Full path of this program's own file; empty if it cannot be read.
std::wstring OwnExePath();

// %LOCALAPPDATA%\CameraTunnel, created if missing: the log, the self-test
// pictures and, after the installed copy removed itself, its last file. "." if
// the folder cannot be found.
std::wstring DataDir();

// The signed-in user's SID as text, or empty: for access lists.
std::wstring CurrentUserSid();

// A path as text for the log ("%s"), with the user's own folders written as
// %LOCALAPPDATA% and %USERPROFILE%: the real ones contain the account name,
// and logs get pasted into bug reports.
std::string PathForLog(const std::wstring& path);

// Where --install puts the program: %LOCALAPPDATA%\Programs\Camera Tunnel,
// per-user, so no administrator rights. Empty if the folder cannot be found.
std::wstring InstallDir();
std::wstring InstalledExePath();

// Whether this program's own file is the installed one. Decided by the file
// itself, not by the spelling of its path.
bool IsInstalledCopy();

// The switch that makes this program run (serve the camera, show the icon).
// Without a switch it only installs or opens what is installed; see main.cpp.
inline constexpr wchar_t kRunSwitch[] = L"--run";

// The panel is a folder of its own beside the host program, in the build
// folder and when installed alike: <folder of the exe>\panel\CameraTunnel.Panel.exe.
inline constexpr wchar_t kPanelFolder[] = L"panel";
inline constexpr wchar_t kPanelExe[] = L"CameraTunnel.Panel.exe";

// Start at sign-in uses the per-user Run key: no administrator rights, and it
// shows under Startup apps in Task Manager and Settings. AutostartEnabled is
// false when the entry is missing or the user switched it off there.
bool AutostartEnabled();

// Writes the entry (the program, quoted, with kRunSwitch) and nothing else,
// replacing an entry of an earlier version, which had no switch. If the user
// switched it off under Startup apps it stays off: installing a new version
// must not override that.
bool WriteAutostartEntry(const std::wstring& exePath);

// The switch in the panel. On writes the entry and clears a switch-off made
// under Startup apps, so it really is on; off removes the entry. The choice is
// also saved with the settings.
bool SetAutostart(bool on, const std::wstring& exePath);

// False once the user has switched start-at-sign-in off in the panel: an
// install then leaves the entry away. True if they never touched the switch.
bool AutostartWanted();

// Saves the choice alone, for an install to follow (the setup window's check
// box before anything is installed). Writes no entry.
bool SetAutostartWanted(bool on);

}  // namespace cameratunnel
