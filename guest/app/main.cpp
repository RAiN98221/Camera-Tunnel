// cameratunnel-guest.exe: the one file the VM needs. It carries the camera
// DLL inside it and is, depending on how it is started:
//
//   (no switch)            the window: status, Install, Remove
//   --tray [--signin]      the icon next to the clock
//   --install              installs the camera; asks for administrator rights
//   --uninstall            removes it; this is what "Installed apps" runs
//
// For developers: --demo <state> [--theme dark|light] shows the window with a
// made-up state (see window.h); nothing is read or changed.
#include "common/vmci_socket.h"
#include "guest/app/launch.h"
#include "guest/app/resource.h"
#include "guest/app/setup.h"
#include "guest/app/state.h"
#include "guest/app/tray.h"
#include "guest/app/window.h"
#include "guest/ids.h"

#include <objbase.h>
#include <shellapi.h>

#include <string>
#include <vector>

using namespace cameratunnel;

namespace {

void Tell(const std::wstring& words, bool problem) {
    MessageBoxW(nullptr, words.c_str(), L"Camera Tunnel",
                MB_OK | MB_SETFOREGROUND | (problem ? MB_ICONWARNING : MB_ICONINFORMATION));
}

std::wstring ResultWords(bool install, SetupResult result) {
    if (result == SetupResult::Ok) {
        return install ? std::wstring(L"Camera Tunnel is installed. Choose “") + kCameraName +
                             L"” as the camera in your apps."
                       : std::wstring(L"Camera Tunnel was removed from this VM.");
    }
    if (result == SetupResult::Declined) {
        return L"Nothing was changed: the administrator prompt was not approved.";
    }
    if (result == SetupResult::NotElevated) {
        return L"Nothing was changed: Windows did not give this program administrator rights. "
               L"Sign in with an administrator account and try again.";
    }
    return std::wstring(install ? L"Installing" : L"Removing") + L" did not finish: " +
           SetupResultText(result) + L"." +
           (SetupResultHasLog(result) ? L"\n\nDetails are in " + SetupLogPath() + L"." : L"");
}

// The work itself; needs administrator rights.
SetupResult DoSetup(bool install) {
    if (!install) return Uninstall(RealTargets());
    // The camera DLL travels inside this program.
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_CAMERA_DLL), RT_RCDATA);
    const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    const void* dll = loaded ? LockResource(loaded) : nullptr;
    const DWORD size = found ? SizeofResource(nullptr, found) : 0;
    if (!dll || size == 0) return SetupResult::OwnFile;
    // This program copies its own file into place. The file is held open for
    // as long as that takes and the copy is made from that open file, so that
    // it is of what is running here and not of something put in its place.
    const std::wstring own = OwnExePath();
    const HANDLE held = HoldOwnProgramFile(own);
    if (held == INVALID_HANDLE_VALUE) return SetupResult::OwnFile;
    const SetupResult result = Install(RealTargets(), own, dll, size, held);
    CloseHandle(held);
    return result;
}

// --install and --uninstall. With administrator rights this does the work;
// without, it asks for them by starting itself again, and waits.
//
// fromWindow: the window started this copy, shows the result and looks after
// the tray icon. asked: a copy without the rights started this one to get
// them, and looks after the tray icon; this one tells the user how it went.
int RunSetup(bool install, bool fromWindow, bool asked) {
    const bool elevated = IsElevated();
    if (!elevated) {
        if (fromWindow) return static_cast<int>(SetupResult::NotElevated);
        if (asked) {
            // Windows started this copy without the rights (User Account
            // Control is switched off and the account is not an
            // administrator's). Asking again would go on for ever.
            Tell(ResultWords(install, SetupResult::NotElevated), true);
            return static_cast<int>(SetupResult::NotElevated);
        }
    }
    if (fromWindow || asked) {
        const SetupResult result = DoSetup(install);
        if (!fromWindow) Tell(ResultWords(install, result), result != SetupResult::Ok);
        return static_cast<int>(result);
    }

    // Started by the user, by "Installed apps" or from a command prompt, with
    // or without the rights: this copy also looks after the tray icon, which
    // runs the program file that is about to change.
    if (install && OnNetworkDrive(OwnExePath())) {
        Tell(L"Copy cameratunnel-guest.exe into this VM first (to the Desktop, for example) "
             L"and start it from there. Windows cannot install it from a shared or network "
             L"folder.",
             true);
        return static_cast<int>(SetupResult::NotStarted);
    }
    const bool trayWasRunning = TrayIsRunning();
    AskTrayToQuit(2000);
    SetupResult result = SetupResult::NotStarted;
    // The work starts COM its own way (for Media Foundation), so it runs
    // before this thread starts COM for the calls further down.
    if (elevated) result = DoSetup(install);
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
    // Only now, with the camera work done: it must not get in that work's way.
    if (com) PrepareDesktopStarts();
    if (!elevated) {
        const std::wstring switches =
            std::wstring(install ? kSwitchInstall : kSwitchUninstall) + L" " + kSwitchAsked;
        result = RunElevatedAndWait(nullptr, switches.c_str());
    }
    const bool ok = result == SetupResult::Ok;
    if (ok && !install) DeleteUserSettings();
    if (install && ok ? TrayAtSignIn() != SignInSwitch::Off : (trayWasRunning && !ok)) StartTray();
    if (com) CoUninitialize();
    // The copy with the rights has already told the user how it went, unless
    // it never ran.
    if (elevated || result == SetupResult::Declined || result == SetupResult::NotStarted) {
        Tell(ResultWords(install, result), result != SetupResult::Ok && result != SetupResult::Declined);
    }
    return static_cast<int>(result);
}
}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    // Before anything else. This program is often started from a download
    // folder and can run with administrator rights, so Windows DLLs must come
    // from the system folder only, never from beside the program or from the
    // current folder. (The DLLs it is linked against are covered by the
    // linker's /DEPENDENTLOADFLAG; this covers the ones loaded later.)
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetDllDirectoryW(L"");
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);

    bool tray = false, signIn = false, install = false, uninstall = false, fromWindow = false, asked = false;
    bool bad = false;
    WindowOptions options;
    int count = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; arguments && i < count; ++i) {
        const std::wstring argument = arguments[i];
        if (argument == kSwitchTray) {
            tray = true;
        } else if (argument == kSwitchSignIn) {
            signIn = true;
        } else if (argument == kSwitchInstall) {
            install = true;
        } else if (argument == kSwitchUninstall) {
            uninstall = true;
        } else if (argument == kSwitchFromWindow) {
            fromWindow = true;
        } else if (argument == kSwitchAsked) {
            asked = true;
        } else if (argument == L"--demo" && i + 1 < count) {
            options.demo = arguments[++i];
        } else if (argument == L"--theme" && i + 1 < count) {
            const std::wstring theme = arguments[++i];
            options.theme = theme == L"dark" ? 0 : theme == L"light" ? 1 : -1;
            bad = bad || options.theme < 0;
        } else {
            bad = true;
        }
    }
    if (arguments) LocalFree(arguments);
    const int modes = (tray ? 1 : 0) + (install ? 1 : 0) + (uninstall ? 1 : 0) +
                      (options.demo.empty() ? 0 : 1);
    if (bad || modes > 1 || (signIn && !tray) || ((fromWindow || asked) && !install && !uninstall) ||
        (fromWindow && asked)) {
        Tell(L"Start cameratunnel-guest.exe without anything after its name to open its window.\n\n"
             L"Switches: --install, --uninstall, --tray.",
             true);
        return 2;
    }

    if (install || uninstall) return RunSetup(install, fromWindow, asked);

    WinsockSession winsock;  // the status questions to the host go over a VMCI socket
    if (tray) return RunTray(instance, signIn);
    const int code = RunWindow(instance, options);
    if (code == 2) Tell(L"There is no demo state with that name.", true);
    return code;
}
