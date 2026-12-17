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

// A path as text for the log ("%s"), with the user's own folders written as
// %LOCALAPPDATA% and %USERPROFILE%: the real ones contain the account name,
// and logs get pasted into bug reports.
std::string PathForLog(const std::wstring& path);

// Where --install puts the program: %LOCALAPPDATA%\Programs\Camera Tunnel,
// per-user, so no administrator rights. Empty if the folder cannot be found.
std::wstring InstallDir();
std::wstring InstalledExePath();

// The panel is a folder of its own beside the host program, in the build
// folder and when installed alike: <folder of the exe>\panel\CameraTunnel.Panel.exe.
inline constexpr wchar_t kPanelFolder[] = L"panel";
inline constexpr wchar_t kPanelExe[] = L"CameraTunnel.Panel.exe";

// Start at sign-in uses the per-user Run key: no administrator rights, and it
// shows under Startup apps in Task Manager and Settings. AutostartEnabled is
// false when the entry is missing or the user switched it off there.
bool AutostartEnabled();

// Writes the entry and nothing else. If the user switched it off under Startup
// apps it stays off: installing a new version must not override that.
bool WriteAutostartEntry(const std::wstring& exePath);

// The switch in the panel. On writes the entry and clears a switch-off made
// under Startup apps, so it really is on; off removes the entry. The choice is
// also saved with the settings.
bool SetAutostart(bool on, const std::wstring& exePath);

// False once the user has switched start-at-sign-in off in the panel: an
// install then leaves the entry away. True if they never touched the switch.
bool AutostartWanted();

}  // namespace cameratunnel
