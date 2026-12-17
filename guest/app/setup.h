// Installing and removing the camera in the VM. This is what runs with
// administrator rights (cameratunnel-guest.exe --install / --uninstall).
//
// What an install does, in order:
//   1. prepares the log folder under ProgramData (see PrepareDataFolder)
//   2. removes the camera an earlier version added, and stops the Windows
//      camera services, which keep the camera DLL loaded (they start again
//      by themselves when an app asks for a camera)
//   3. puts the DLL and this program into Program Files\Camera Tunnel
//   4. registers the camera's class, machine-wide
//   5. adds the camera to Windows, with system lifetime: it stays until it is
//      removed, across any number of restarts
//   6. adds the sign-in entry for the tray icon and the entry under
//      "Installed apps"
// Removing undoes all of it.
//
// Rules kept throughout, because of the rights this runs with:
//   - every path comes from Windows' record of the known folders, and the
//     files written are this program's own file and the DLL embedded in it
//   - nothing a normal user can write is run, loaded or followed: a folder
//     that is a link is removed as a link, never entered
//   - services are stopped through the service manager by name, and paths in
//     the registry are quoted; no command line is ever built for a shell
#pragma once

#include "guest/app/paths.h"

#include <cstddef>
#include <string>

namespace cameratunnel {

// Where an install goes. The real one is RealTargets(); the developer test
// (tools/guest-app-test) points it at scratch places to exercise the file and
// registry work without administrator rights.
struct SetupTargets {
    std::wstring installDir;
    std::wstring dataDir;
    HKEY registryRoot = nullptr;  // HKEY_LOCAL_MACHINE
    bool system = true;           // false in tests: no services, no camera, no owners
};
SetupTargets RealTargets();

// Also the exit code of the elevated program, so the window that started it
// can say what went wrong.
enum class SetupResult : int {
    Ok = 0,
    DataFolder = 1,
    OwnFile = 2,
    CopyFiles = 3,
    Register = 4,
    AddCamera = 5,
    Entries = 6,
    RemoveCamera = 7,
    RemoveRegistry = 8,
    RemoveFiles = 9,
    // Not from the steps themselves:
    Declined = 100,     // the administrator prompt was not approved
    NotStarted = 101,   // the elevated program could not be started
    NotElevated = 102,
};

// What went wrong, as the end of a sentence ("... did not finish: <this>").
const wchar_t* SetupResultText(SetupResult result);

// sourceExe is this program's own file; dll and dllSize are the camera DLL
// embedded in it. heldSource: sourceExe already open for reading (see
// HoldOwnProgramFile); the program is copied from it. Without one, Install
// opens the file itself.
SetupResult Install(const SetupTargets& targets, const std::wstring& sourceExe, const void* dll,
                    size_t dllSize, HANDLE heldSource = INVALID_HANDLE_VALUE);
SetupResult Uninstall(const SetupTargets& targets);

// The log folder (ProgramData\CameraTunnel), which the camera DLL writes to
// as LOCAL SERVICE. ProgramData lets any user create folders, so one that is
// already there is not trusted as found. A link is removed. A folder is kept
// only if it is as this installer makes it (IsAdministratorsFolder in
// common/admin_folder.h: owned by the system or the administrators, with an
// access list of its own); any other, including the one version 1.0 made, is
// moved aside (never entered, never put right where it is) and made anew. In
// a folder that is kept, links and log files of other owners are removed. It
// ends up writable by the system, administrators and LOCAL SERVICE and
// readable by users. The camera DLL makes the same check before it logs.
bool PrepareDataFolder(const std::wstring& dir, bool system);

bool IsElevated();

// Whether setup.log can say more about this result. Not for the ones that end
// before the log is opened, and not if there is no log in a folder of the
// installer's own making.
bool SetupResultHasLog(SetupResult result);

// Opens the program file at `path` for the length of an install, so that it
// cannot be renamed away, replaced or written meanwhile, and checks that it
// is the very file this process is running (the program installs a copy of
// itself, possibly out of a folder other accounts can write to). The copy is
// then made from this open file, not by the path again.
// INVALID_HANDLE_VALUE if it cannot be held or is another file.
HANDLE HoldOwnProgramFile(const std::wstring& path);

}  // namespace cameratunnel
