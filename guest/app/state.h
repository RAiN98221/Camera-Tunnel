// What is installed in this VM, read without administrator rights, and the
// per-user "tray icon at sign-in" setting.
#pragma once

#include "guest/app/paths.h"

#include <cstdint>
#include <string>

namespace cameratunnel {

// The parts an install leaves behind that can be seen from the registry and
// the install folder.
struct InstalledParts {
    bool registered = false;  // the camera's class points at the installed DLL
    bool dllPresent = false;  // the DLL is in the install folder
    uint32_t version = 0;     // VersionNumber() from the DLL's version information;
                              // zero if it has none (versions before 1.1)
};
InstalledParts ReadInstalledParts();

// VersionNumber() from a file's version information, or zero.
uint32_t FileVersionNumber(const std::wstring& path);

// Whether a name from Windows' camera list is our camera's. Windows lists a
// virtual camera under the name it was given plus a note of its own:
// "NVIDIA Broadcast (Host) (Windows Virtual Camera)" on English Windows 11
// (seen in the VM on 2026-12-17). The note is Windows' wording and can differ
// by version and language, so only our own part is compared: the name, then
// either the end or one note in brackets up to the end. (A Windows that puts
// its note elsewhere would not be recognised: the window then says "Not
// complete" for a camera that works, and Remove goes by what Windows answers
// instead of by the list.)
bool IsCameraName(const wchar_t* name);

// Whether Windows lists a camera with our name, the way apps look for
// cameras. Needs COM and Media Foundation started on the calling thread.
// False if the list cannot be read; listed is then left alone.
bool CameraListed(bool& listed);

// "Show the tray icon when I sign in". The install adds one sign-in entry for
// all users; this is each user's own switch on top of it, so that changing it
// needs no administrator rights. Windows has a switch of its own (Startup
// apps in Settings and Task Manager), which is respected as well.
enum class SignInSwitch {
    On,
    Off,           // switched off here
    OffInWindows,  // switched off under Startup apps
};
SignInSwitch TrayAtSignIn();

enum class SignInChange {
    Done,
    StillOffInWindows,  // on here, but Startup apps has it off for all users
    Failed,
};
SignInChange SetTrayAtSignIn(bool on);

// Removes this user's settings (after the camera has been removed).
void DeleteUserSettings();

// The tray icon of this session, if one is running, is asked to end; waits up
// to waitMs for it to do so. True if none is running afterwards.
// (A copy with administrator rights does not ask; it returns false.)
bool AskTrayToQuit(DWORD waitMs);
bool TrayIsRunning();

}  // namespace cameratunnel
