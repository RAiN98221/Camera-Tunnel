// Names and places used by the VM app (cameratunnel-guest.exe): where it
// installs to, which registry keys it writes, and the names its window and
// tray icon use to find each other.
#pragma once

#include <winsock2.h>  // before windows.h, as everywhere that sockets are in reach
#include <windows.h>

#include <string>

namespace cameratunnel {

inline constexpr wchar_t kAppExeName[] = L"cameratunnel-guest.exe";
inline constexpr wchar_t kCameraDllName[] = L"cameratunnel-guest.dll";
// Installed by versions before 1.1; an install removes it.
inline constexpr wchar_t kOldSetupExeName[] = L"cameratunnel-guest-setup.exe";

inline constexpr wchar_t kInstallFolderName[] = L"Camera Tunnel";  // under Program Files
inline constexpr wchar_t kDataFolderName[] = L"CameraTunnel";      // under ProgramData
inline constexpr wchar_t kSetupLogName[] = L"setup.log";

// Registry, all under HKEY_LOCAL_MACHINE unless a test points elsewhere.
inline constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline constexpr wchar_t kStartupApprovedKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
inline constexpr wchar_t kRunValue[] = L"Camera Tunnel";
inline constexpr wchar_t kUninstallKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CameraTunnel";
std::wstring CameraClassKey();  // Software\Classes\CLSID\{the camera's class}

// Per user (HKEY_CURRENT_USER): whether the tray icon starts at sign-in.
inline constexpr wchar_t kUserSettingsKey[] = L"Software\\CameraTunnel";
inline constexpr wchar_t kTrayAtSignInValue[] = L"TrayAtSignIn";

// One window and one tray icon per signed-in session.
inline constexpr wchar_t kWindowMutexName[] = L"Local\\CameraTunnelGuestWindow";
inline constexpr wchar_t kTrayMutexName[] = L"Local\\CameraTunnelGuestTray";
inline constexpr wchar_t kTrayQuitEventName[] = L"Local\\CameraTunnelGuestTrayQuit";
inline constexpr wchar_t kWindowClassName[] = L"CameraTunnelGuestWindow";
inline constexpr wchar_t kActivateMessageName[] = L"CameraTunnelGuestActivate";

// Command-line switches.
inline constexpr wchar_t kSwitchTray[] = L"--tray";
inline constexpr wchar_t kSwitchSignIn[] = L"--signin";        // with --tray: started by Windows at sign-in
inline constexpr wchar_t kSwitchInstall[] = L"--install";
inline constexpr wchar_t kSwitchUninstall[] = L"--uninstall";
inline constexpr wchar_t kSwitchFromWindow[] = L"--from-window";  // the window shows the result
// Set on the copy that was started to get administrator rights: it must not ask again.
inline constexpr wchar_t kSwitchAsked[] = L"--asked";

std::wstring OwnExePath();

// From Windows' own record of these folders, never from the environment: an
// elevated program inherits its environment from whoever started it.
std::wstring ProgramFilesDir();
std::wstring ProgramDataDir();

std::wstring InstallDir();        // ...\Program Files\Camera Tunnel
std::wstring InstalledExePath();
std::wstring InstalledDllPath();
std::wstring DataDir();           // ...\ProgramData\CameraTunnel
std::wstring SetupLogPath();

bool FileExists(const std::wstring& path);
bool SamePath(const std::wstring& a, const std::wstring& b);  // by name, ignoring case

// Whether both paths lead to one and the same file, whatever their spelling.
// False if either cannot be opened.
bool SameFile(const std::wstring& a, const std::wstring& b);

}  // namespace cameratunnel
