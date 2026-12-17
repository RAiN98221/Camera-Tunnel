# Camera Tunnel

Makes the host's NVIDIA Broadcast camera usable inside a VMware Workstation Windows 11 VM. NVIDIA Broadcast needs the host's GPU, and VMware only passes USB cameras to guests, so the processed camera never reaches the VM on its own.

Full design and step list: [docs/PLAN.md](docs/PLAN.md). Update its Status section when a step finishes.

User interface round (approved 2026-12-16; installed on the host and in the VM on 2026-12-17, VM checks still open): [docs/PLAN-UI.md](docs/PLAN-UI.md), with its own Status section. The mockup, [docs/mockups/ui.html](docs/mockups/ui.html), is the specification for layout, wording, states and icons.

## How the user wants work done

Stated by the user on 2026-12-16.

- **Mockup before UI code.** Any user interface work starts with a mockup (an interactive, self-contained web page under `docs/mockups/`). No UI code is written until the user has signed the mockup off.
- **Review after every code increment.** Each increment ends with a standard code review (`/code-review medium`) of that increment's changes; fix the findings and report them before the next increment. **No security review per increment** (changed by the user on 2026-12-17, during increment 3 of the host setup round): the security review runs once, over the whole plan's changes, when its implementation is done.
- **Stop after every increment** (added by the user on 2026-12-16): once an increment is built, checked, reviewed and reported, wait for the user's approval before starting the next one.
- **A review increment ends each round:** a code review and the security review (`/security-review`) over everything the round changed. The code review was at the maximum level (`/code-review max`, about two hours) until the user lowered it on 2026-12-17: for the host setup round it is `/code-review medium` over the whole round's changes.
- **Commit and push after every increment** (asked for by the user on 2026-12-17; before that it was "only when asked"): one commit per increment, made once its checks and its code review are through and the fixes are in, pushed to `origin/main`, and named in the report. Scan the changes for personal details first (see "The repo is public" below). Outside an increment, commit and push only when asked.

## How it works

- **Host program** (`cameratunnel-host.exe`): captures `Camera (NVIDIA Broadcast)` through DirectShow, converts BGRA to NV12 and sends raw frames over a VMCI stream socket. It is the always-on part and owns the tray icon, the notifications, the saved settings (`HKCU\Software\CameraTunnel`) and pause. The same file is its own installer: started with no switch from anywhere but its installed place it opens the setup window (install, update, remove, and whether the panel's two Microsoft runtimes are there).
- **Host panel** (`panel\CameraTunnel.Panel.exe`, C#, WinUI 3): a small window opened from the tray icon. It holds no state: it talks to the host program over the named pipe `\\.\pipe\CameraTunnelHost` (format at the top of [host/control.h](host/control.h)). Everything works without it except choosing the camera and the two switches.
- **Guest camera** (`cameratunnel-guest.dll`): a Media Foundation custom media source, registered with `MFCreateVirtualCamera`, that receives the frames and appears in the VM as the camera "NVIDIA Broadcast (Host)".
- **VM app** (`cameratunnel-guest.exe`): the one file the VM needs, with the camera DLL embedded as a resource. Window (no switch), tray icon (`--tray`), and the installer that runs with administrator rights (`--install`, `--uninstall`). It only reads state; the camera never depends on it running.
- Wire format: [common/protocol.h](common/protocol.h). Guest connects to host CID 2: port 47000 for video, port 47001 for the status question the VM app asks every two seconds (8 bytes out, 28 back, connection closed).

## Hard constraints

- **No network streaming.** No IP sockets, RTSP, NDI, OBS or video encoding. The user chose VMCI specifically to avoid these. Frames travel uncompressed.
- Camera only. No microphone.
- C++20, MSVC, x64, static CRT (`/MT`), Windows SDK only (WRL for COM). No NuGet or third-party packages.
- **One exception, decided by the user on 2026-12-16: the host panel** (`host/panel/`) is C# with WinUI 3 and the two Windows App SDK packages listed under Dependencies. Nothing else may use C#, .NET or a package: not the host program, not anything that runs in the VM.
- Guest binaries must run in the VM with nothing else installed.
- **One install in the VM must stay enough** (user, 2026-12-16), for any number of restarts. Nothing may be added that needs renewing or running by hand afterwards: no session-lifetime camera, no "run once" entries, no temporary files the camera depends on. The tray icon is optional and must never be needed for the camera to work.
- **The VM is untrusted input to the host.** Messages from it are fixed-size, checked for magic (and for version on the video channel; a status question is answered whatever its version, on purpose), bounded, and never reach a file path, the registry or a command line. The picture size it asks for must be one of the five in `kVideoSizes` (`common/protocol.h`). It must ask for 30 frames a second (`kVideoFps`). How often it connects and how fast it reads are its own choice, so every wait on it has a time limit, and every log line it can cause without the camera being opened is rate-limited (`LogLimiter`). The lines for a stream starting and ending come once per camera opening, which takes about half a second, and the log is kept near 2 MB whatever is written. The same goes for what the host tells the VM app: it is only printed.
- **The repo is public** (`github.com/RAiN98221/Camera-Tunnel`). Keep personal details out of every committed file and commit message: no user-profile paths (write `%LOCALAPPDATA%`, `%USERPROFILE%` or "the project folder"), no VM name or `.vmx` path, no account names, no email addresses. Commits use the GitHub noreply address set in this repo's git config; do not change it.

## Layout

| Path | Purpose | State |
|---|---|---|
| `common/protocol.h` | Wire format shared by both sides: video and status | video works host to VM; status not yet run in the VM |
| `common/vmci_socket.h/.cpp` | Wrapper over Winsock and `vmci_sockets.h`, with waits that have a time limit | works host to VM |
| `common/status_query.h/.cpp` | Both ends of the status exchange, so they cannot drift apart | self-test passes; not yet run in the VM |
| `common/log.h/.cpp` | File logger used by both sides: opens the file for each line (several processes write one log, none holds it), moves it to `.old` above 1 MB (renamed through the open file, so two writers cannot lose a half), never writes through a link (a reparse point or a file with a second name), `Utf8()` for names and paths (never `%ls`), `LogLimiter` for lines whose frequency the VM decides | works |
| `common/desktop_rights.h/.cpp` | `RunsAboveDesktop()`: whether this process has rights Explorer has not ("Run as administrator"). Not the same as having administrator rights: false where User Account Control is off. Decided by the account: a full-rights token is above; administrator rights in an account other than the signed-in one are above; in the signed-in account the process is compared with Explorer | tested on the host without such rights only |
| `common/admin_folder.h/.cpp` | The check on the VM's log folder, shared by the installer and the camera DLL | tested on the host; not yet run with the real folder |
| `common/files.h/.cpp` | `SameFile` (two paths, one file: compared as files, never as text) and `FileVersionNumber`, used by the host program and the VM app | works |
| `common/tone.h`, `common/window_kit.h/.cpp` | `Tone` (the five state colours) and the look both programs' windows share: palette, fonts, dots, advice boxes, buttons and check box drawn in the window's colours (library `cameratunnel-window-kit`) | the VM window comes out pixel-identical through it |
| `common/version.h` | The version number (1.2.0) for every binary; the panel's project file and the top-level `CMakeLists.txt` carry it too | written |
| `host/` | `cameratunnel-host.exe`: `capture` (DirectShow, camera list), `convert` (scale to the requested size, BGRX to NV12), `server` (VMCI video listener), `status` (state and notification events), `settings` (registry, install paths, sign-in entry), `engine` (one set of calls over those), `control` (named pipe for the panel), `vmstatus` (VMCI status listener), `tray` (icon, menu, notifications), `install` (install and remove for the user: files, sign-in entry, Start menu shortcut, Installed apps entry), `setup_window` (the setup window and the "Runtimes for the panel" dialog), `setup_text` (their wording), `runtimes` (whether the panel can run here), `pipe_client` (asks the running program for its state), `main` (start modes, self-test). The parts `tools/host-test` checks are the library `cameratunnel-host-parts` | video path works with the VM; the UI parts are tested on the host only; 1.2.0 installed on the host on 2026-12-17 |
| `host/panel/` | `CameraTunnel.Panel.exe` (C#, WinUI 3): `MainWindow`, `PipeClient`, `HostStatus`, `Program` | tested on the host; not installed yet |
| `assets/` | Icons (`.ico`) for host and VM, light and dark taskbar: ready (blue dot), live (green), paused (amber and a slash), problem (red), and "plain" with no dot for a title bar that has no state to show; drawn by `scripts/make-icons.ps1` | written |
| `guest/ids.h` | Camera class ID and name, shared by the DLL and the VM app | written |
| `guest/camera/` | `cameratunnel-guest.dll`: `dll` (COM entry points), `activator`, `media_source`, `media_stream`, `receiver` (VMCI client thread) | works in the VM with the Windows Camera app, Teams and Google Meet |
| `guest/app/` | `cameratunnel-guest.exe`: `setup` (install and remove), `window`, `tray`, `monitor` (looks at the state every 2 s), `state`, `text` (all wording), `launch`, `paths`, `main` | tested on the host as far as possible; the installer has never run with administrator rights |
| `tools/vmci-spike/` | Throwaway transport test; guest side run by `scripts/run-spike-guest.cmd` | done: passed in the VM |
| `tools/source-test/` | Harness that loads the guest DLL directly and reads it with a Source Reader | works on the host (placeholder path only) |
| `tools/status-test/` | Asks the host program for its status from the VM; `selftest` checks both ends with no VM | self-test passes; not yet run in the VM |
| `tools/guest-app-test/` | Developer tests of the VM app's parts against scratch folders | passes on the host |
| `tools/host-test/` | Developer tests of the host program's setup parts: `text`, `runtimes`, `pipe` | passes on the host |
| `scripts/` | `build-panel.cmd` (builds the panel), `make-icons.ps1` (redraws `assets/`), `run-spike-guest.cmd` | work |
| `docs/` | `PLAN.md`, `PLAN-UI.md` (each with a Status section), `mockups/ui.html` | kept current |

New targets are added to the top-level [CMakeLists.txt](CMakeLists.txt) with `add_subdirectory` and link `cameratunnel-common`.

## Build

Needs Visual Studio 2026 Build Tools (winget id `Microsoft.VisualStudio.BuildTools`) with the C++ workload (MSVC, Windows 11 SDK, CMake). CMake is the copy bundled with the Build Tools; it is not on PATH, so call it by full path: `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`.

```
cmake --preset msvc
cmake --build --preset release
scripts\build-panel.cmd
```

Binaries land in `build/bin/Release/`, the panel in `build/bin/Release/panel/`. Include `<winsock2.h>` before `<windows.h>` in any file that uses sockets.

- The panel needs the .NET SDK (`dotnet` on PATH). `build-panel.cmd` restores in locked mode: it fails if the packages would differ from `host/panel/packages.lock.json`.
- `cameratunnel-guest.exe` embeds `cameratunnel-guest.dll`; the build order and the re-embedding after a DLL change are handled by CMake (`guest/app/CMakeLists.txt`). `guest-app-test.exe embedded <exe> <dll>` checks the two match.
- Build with no warnings (`/W4`); treat a new warning as a failure.

## Dependencies: keep them current

The user wants dependencies kept up to date to avoid security vulnerabilities (stated 2026-12-15).

- Use the newest stable release of anything installed or referenced, not an older supported line. Check what is current before installing; do not rely on memory for version numbers.
- Before a build session, check each of these and tell the user if an update is pending. Installing one needs their UAC approval.

  | Dependency | Used for | Installed (2026-12-17) | How to check (looks only, installs nothing) |
  |---|---|---|---|
  | Visual Studio Build Tools 2026 | everything in C++ | 18.13.2 | `winget list --id Microsoft.VisualStudio.BuildTools --exact --upgrade-available` |
  | .NET SDK | building the panel; its runtime runs the panel | 11.0.101 | `winget list --id Microsoft.DotNet.SDK.11 --exact --upgrade-available` |
  | Windows App Runtime | running the panel | 2.7.2 | `winget list --id Microsoft.WindowsAppRuntime.2 --exact --upgrade-available`; winget can lag behind (it had 2.7.0 when 2.7.2 was out), so also look at Microsoft's Windows App SDK downloads page. An installer from there is run only after checking its Microsoft signature |
  | NuGet: `Microsoft.WindowsAppSDK.WinUI`, `Microsoft.WindowsAppSDK.Runtime` | the panel | both pinned to 2.7.2 | `dotnet list host\panel\CameraTunnel.Panel.csproj package --outdated` |

- **`winget upgrade --id ...` is not a check: it installs the update at once** (that is how the Build Tools went from 18.13.1 to 18.13.2 on 2026-12-17 without the user being asked). `winget list ... --upgrade-available` prints a row with the new version if there is one and "No installed package found" if there is none. Run `winget upgrade` only after the user has said yes.
- The two NuGet packages are pinned to exact versions in `CameraTunnel.Panel.csproj` and locked in `packages.lock.json`; `nuget.config` allows nuget.org only. To move to a new version: change both versions together, run `dotnet restore --force-evaluate` once in `host\panel`, rebuild. The installed Windows App Runtime must be at least the package version, so update the runtime first. Move `kAppRuntimeMinimum` in [host/runtimes.h](host/runtimes.h) to the new version too: it is what the setup window and the tray check the PC for. The dialog's wording names the minor version ("2.7", `host/setup_text.cpp`).
- `Microsoft.Windows.SDK.NET.Ref` is not in the lock file on purpose: its version comes with the installed .NET SDK and follows SDK updates.
- When the Build Tools move to a new major version, update the generator in [CMakePresets.json](CMakePresets.json). When .NET moves to a new major version, update `TargetFramework` in the panel's project file, the winget id above, and `kDotNetMajor`, `kDotNetPage` (`host/runtimes.h`) and the wording in `host/setup_text.cpp`.
- Runtime dependencies in the VM and for the host program are parts of Windows and VMware (Media Foundation, DirectShow, VMCI drivers); they update with Windows Update, VMware Workstation and VMware Tools. Rebuild after a Build Tools update so the statically linked runtime in the binaries is current too.
- Keep the "no third-party packages" rule outside the panel: every added package is one more thing to patch.

## Rules for the guest camera DLL

The DLL is loaded by the Windows camera service (Frame Server, running as LOCAL SERVICE in session 0) and by Frame Server Monitor (Local System), not by the app that uses the camera.

- Register the CLSID under HKLM. HKCU registration does not work for virtual cameras.
- Install to `C:\Program Files\Camera Tunnel\`. A folder under a user profile is not readable by LOCAL SERVICE.
- Interfaces: source `IMFMediaSourceEx`, `IMFGetService`, `IKsControl`, `IMFSampleAllocatorControl`; stream `IMFMediaStream2`, `IKsControl`; activator `IMFActivate`.
- Stream attributes: `MF_DEVICESTREAM_STREAM_CATEGORY = PINNAME_VIDEO_CAPTURE`, `MF_DEVICESTREAM_STREAM_ID = 0`, `MF_DEVICESTREAM_FRAMESERVER_SHARED = 1`.
- Samples come from Media Foundation allocators and carry `MFGetSystemTime` timestamps.
- Attributes live in separate `IMFAttributes` stores returned by `GetSourceAttributes` / `GetStreamAttributes`; the source and stream objects do not implement `IMFAttributes` themselves. The stream attributes are also set on the stream descriptor.
- `SetD3DManager` is accepted and ignored on purpose, so samples stay in system memory.
- Do not call `DisableThreadLibraryCalls`: the DLL links the static CRT, which needs thread notifications.
- No heavy work before `Start`. `Pause` returns `MF_E_INVALID_STATE_TRANSITION`.
- Never block the camera service: if the host is unreachable, deliver a dark placeholder frame at 30 fps and retry the connection every second.
- A DLL in use by the camera service is locked. The VM app's installer stops the `FrameServerMonitor` and `FrameServer` services before replacing it; if an app still holds the camera the install fails and says so.
- The DLL logs to `%ProgramData%\CameraTunnel\guest.log` as LOCAL SERVICE; the installer gives that account write access to the folder. It logs only if the folder is as the installer made it (`IsAdministratorsFolder`): a user can create the folder, or a link in its place, when it is missing. Having checked it, the DLL keeps the folder open for as long as it is loaded (it never unloads), so the folder cannot be renamed or deleted and another put in its place; the installer can still work on it because it stops the camera services first. Both camera services (`FrameServer` as LOCAL SERVICE, `FrameServerMonitor` as SYSTEM) write to the same file, which is why the logger does not keep it open.
- The receiver thread is stopped by a flag every one of its socket calls looks at; its socket is closed from outside only if it has not ended by itself after 200 ms.
- `Start` refuses a media type whose size is not in `kVideoSizes`, before anything is stored: every buffer is made for the size in the type.

## Rules for the VM app

`cameratunnel-guest.exe` is often started from a download folder and, for Install and Remove, runs with administrator rights. A standard user or a low-privilege program in the VM must not be able to use it to gain rights. The details are in the comments of [guest/app/setup.h](guest/app/setup.h); the rules:

- The manifest is `asInvoker`. Only `--install` and `--uninstall` run elevated; the window starts its own file with the `runas` verb and fixed switches, waits, and reads the result from the exit code (`SetupResult` in `setup.h`).
- Windows DLLs load from the system folder only, and so do the DLLs those need: `SetDefaultDllDirectories` as the first statement of `wWinMain`, and every imported DLL but kernel32 delay-loaded, so that it loads after that statement (`cameratunnel_system_dlls_only` in the top-level `CMakeLists.txt`). `/DEPENDENTLOADFLAG:0x800` alone covers the program's own imports only: until 2026-12-17 `advapi32` and others loaded `SspiCli.dll` from the program's folder. A DLL added to the program goes into that list (`dumpbin /imports` shows what it imports). The check: run the program once and note every DLL it loads from the system folder, put copies of all of them beside a copy of the program in a scratch folder, start that copy (`--demo live`, and the real window) and look at where its loaded modules come from: none may come from beside it.
- Folders come from `SHGetKnownFolderPath`, never from environment variables or the current folder.
- The installer installs its embedded DLL and a copy of itself, made from its own file held open (`HoldOwnProgramFile`), never by path again.
- `%ProgramData%\CameraTunnel` is not trusted as found: any user can create it first. A link is removed, never followed. A folder is kept only if it is as this installer makes it (`IsAdministratorsFolder`: owned by Administrators or SYSTEM, with a protected access list in which only SYSTEM, Administrators and LOCAL SERVICE may change anything); any other, version 1.0's included, is moved aside, never entered and never put right in place. Links and log files of other owners inside a kept folder are removed. See `PrepareDataFolder`.
- Nothing is deleted by pattern outside the install folder, and no folder is deleted recursively: only files the installer knows by name.
- Every path written to the registry as a command line is quoted. Services are stopped through the service API by fixed name.
- "Above the desktop" means `RunsAboveDesktop()` (`common/desktop_rights.h`): the copy has rights Explorer has not. That, and not "has administrator rights", decides the next three rules: with User Account Control off everything in the session has administrator rights, and the app must behave as usual there. The plain test (`IsElevated`) only decides whether a copy does the install work itself or asks for the rights.
- A copy above the desktop does not start other programs with its rights: the tray icon, the window and the Camera app are started through Explorer (`StartFromDesktop`). Before it asks Explorer for anything it switches COM to the strong unmarshalling policy (`PrepareDesktopStarts`); if that fails it starts nothing. In the installer this comes after the Media Foundation work, never before.
- A window that already has administrator rights gets no prompt when it starts the installer: Windows runs whatever file is at its path. So, whenever it has them or runs above the desktop, it holds its own file open (`HoldOwnProgramFile`) across that start (`RunElevatedAndWait`).
- A copy above the desktop signals nothing in the session: not the tray icon's quit event, and it never asks another window to close. The one thing it sends is the "come to the front" message to an open window. `--tray` above the desktop ends at once: the icon is never run that way.
- The tray icon and the window are single-instance per session through named objects (`paths.h`). Another program can take those names; that may only ever be a nuisance, so nothing with rights depends on them.
- What the host answers on the status channel is only printed: never used as a size, an index or a divisor.
- Sign-in start: one all-users entry (`HKLM\...\Run`, value "Camera Tunnel", `"<exe>" --tray --signin`), plus a per-user switch (`HKCU\Software\CameraTunnel`, `TrayAtSignIn`) and Windows' own Startup apps switch. None of them affects the camera.
- Windows lists the camera under its name plus a note of its own: `NVIDIA Broadcast (Host) (Windows Virtual Camera)` on English Windows 11 (seen in the VM on 2026-12-17; apps show that name too). A name from Windows' camera list is compared with `IsCameraName` (`guest/app/state.h`), never exactly. `guest-app-test.exe state` prints what the VM app compares and every camera name and device address Windows returns.
- All wording is in `guest/app/text.cpp` and follows the mockup.

## Rules for the host program's control parts

- The control pipe accepts the signed-in user only (and, by its integrity label, not that user's low-integrity programs), no remote clients, one instance, with the first-instance flag. If the name is taken the pipe's thread tries again every 5 seconds, and meanwhile the tray icon starts no panel (`Engine::PanelReachable`). One exchange per connection, a command line of at most 512 bytes. A camera name from the pipe or the registry is matched against the enumerated list, never used as a path or a command.
- The panel opens the pipe with `PipeOptions.CurrentUserOnly` and impersonation level Identification, so it checks the pipe's owner before sending anything. It then checks that the process serving the pipe is the host program one folder up from the panel, compared as files, and that this process runs at the panel's own integrity level or above (`HostProgram.Serves`). So a panel talks only to the host program it was built or installed with, started the ordinary way; another program of the same user at the same level could still stand in for it, which is that user's own business.
- The stop event (`Local\CameraTunnelHostStop`) is used only if this copy created it; one that already exists is another program's, and the copy then runs with an unnamed one (`--stop` cannot reach it, the menu's Quit can).
- The host program does not run above the desktop (`RunsAboveDesktop()`; "Run as administrator", an administrator prompt): it says so in a message box and ends with exit code 5, before it opens its log, for every switch. It is a per-user program, and with more rights its log, the panel and the log viewer would be a way up for the user's other programs.
- Install and Remove (`host/install.h/.cpp`). Every command line written to the registry (the sign-in entry, the uninstall command of the Installed apps entry, `HKCU\...\Uninstall\CameraTunnelHost`) is the installed program's full path in quotation marks plus fixed switches; a path with a quotation mark in it is refused. Remove deletes what Install made, by name: the program file, the `panel` folder (never through a link), the shortcut, the two registry entries and the saved settings. The install folder itself is removed only if it is then empty. The installed copy cannot delete its own running file, so when it is the one removing (Installed apps runs `"<exe>" --uninstall --from-apps`) it moves that file to the log folder as `cameratunnel-host.removed.exe` (or `.removed-2.exe`, `.removed-3.exe` if an earlier one is still running: `kRemovedExeNames`); the next Install deletes them by those names. Install and Remove first close the installed copy's setup window and runtimes dialog (`CloseWindowsOf`: by window class, and only windows of a process whose file is the installed one, compared as files), since those hold its file. Remove goes in this order: the panel, the program file, then the entries and the settings. If the panel or the program file cannot go, it stops there with everything else in place (the program stopped), so that it can be used again. The Installed apps entry goes last, and once the program file is gone it goes whatever else was left.
- The panel's "Start when I sign in" switch is saved (`StartAtSignIn` in `HKCU\Software\CameraTunnel`) as well as acted on, so that `--install` does not put back an entry the user removed with it.
- The state stays Live for 10 seconds after every stream, marked `recent` (the camera is closed; decided by the user on 2026-12-17), so that a VM program taking a picture now and then cannot do it between two looks at the icon. The VM is told Ready at once. While paused with the camera not closed yet (a stream that has not ended because the driver does not let go, or a camera that was being opened at that moment) the state is Live, not Paused, because the camera is or may be open; the VM is told Paused. The video server tells `HostStatus` every step of a request that reaches the camera (`CameraOpening`, then `StreamStarted` as soon as it is open and `StreamEnded` only once it is closed, or `CameraProblem` / `CameraNotOpened`), so every time the camera was on shows, also when nothing was sent.
- Windows DLLs load from the system folder only, as in the VM app (the same CMake function, and `SetDefaultDllDirectories` first in `wWinMain`). The file is double-clicked in a download folder.
- Programs are started by full path next to the host program's own file (or the installed one's), never through the search path or a shell string. Two exceptions go through the shell: Open log (the log file, by its full path, opens in whatever is registered for `.log`), and "Open Microsoft’s page" in the runtimes dialog, which hands one of two fixed `https://` addresses (`kDotNetPage`, `kAppRuntimePage` in `host/runtimes.h`) to it. Nothing read from a file, the registry, the pipe or the VM is ever handed to the shell.
- The setup window (`host/setup_window`, no switch on a copy that is not the installed one, or `--setup`) and the dialog (`--runtimes`) are one per session each (`Local\CameraTunnelHostSetup`, `Local\CameraTunnelHostRuntimes`; a second start of the same file brings the open one to the front; a start of a different file closes the open window and takes its place, so a newer download is not stuck behind the installed copy's window; another program taking the names can only stop them from opening). Install and Remove run on a thread of the window's own process, with the user's rights, through the same code as `--install` and `--uninstall`. The window asks the running program for its state through `host/pipe_client`, which opens the pipe at impersonation level Identification, checks that its owner is the signed-in user before sending `get`, bounds every wait and read, and only shows the answer; whether the program at the other end is the installed one is decided from Windows (the serving process's file), never from the answer.
- The runtime check (`host/runtimes`) only looks: environment variables, the registry, a folder listing, the package list. It loads and runs nothing, and where it cannot read something it answers "present", because a wrong "missing" would lock the user out of the panel. `--pretend-runtimes ok|missing|net|war` (tests only) can only make a runtime look missing, and is passed on to the dialog the window or the tray starts.
- The installed copy started with no switch (the Start menu) opens the panel only if the panel can run here and the running program is the installed one (or none runs; it then starts it with `--run`); otherwise it opens the setup window, which says what is going on. A program that runs but does not answer on its pipe yet (just started) is waited for up to 5 seconds; only an answer from another copy sends the user to the setup window.
- Update and Reinstall make the installed panel the same as the file's, so from a file without its `panel` folder they remove the installed panel; the setup window warns of that beforehand (`fileWithoutPanel`).
- Tray: while the panel's runtimes are missing, "Open Camera Tunnel" is greyed and "Get the runtimes…" under it starts this program's own file with `--runtimes`; a left click opens the menu. The check's answer is kept for 5 seconds.
- Pause closes the camera; it does not just hide the picture. It is remembered across restarts.
- Each notification is shown once per episode, never once per retry: an episode ends when the VM has not asked for the camera for 10 seconds.
- Status listener (`host/vmstatus`): one thread owns every socket, stopping sets a flag and joins, and every wait on a VM connection has a time limit. Video server (`host/server`): the accept thread owns the listening socket the same way and looks at the running session twice a second. A session's socket calls block, but each has a limit (2 seconds for the request, 5 for a send): past it the accept thread ends the session, so a VM that asks for the stream and stops reading loses it, and the camera closes. A session is ended by a flag and, if it is still blocked after half a second, by closing its socket from outside (the rules are in `host/server.h`). That closing a socket releases a blocked send on a VMCI socket has not been seen in the VM yet: `status-test.exe stall` is the check.
- Logs hold no frames. Paths under the user's profile are written to the host log as `%LOCALAPPDATA%\...` or `%USERPROFILE%\...` (`PathForLog`), because the real ones contain the account name; log a path no other way. Camera names are logged as they are. Still read a log before pasting it into a committed file, a commit message or a public issue.

## Testing

Nothing can be tested end to end from the host alone. The guest half runs inside the VM, which Claude cannot operate.

- Hand files to the VM by putting them in `E:\Projects\Camera Tunnel\Guest\` on the host (the user chose `E:\Projects\Camera Tunnel\` on 2026-12-16 and on 2026-12-17 asked for only a `Host` and a `Guest` folder in it, plus `READ ME.txt`; no folders of older versions: git history has them). Drive E is shared folder E in the VM, but the user copies the folder into the VM by hand, so tell them when its contents change.
- **The host program is released there too** (asked for by the user on 2026-12-17): `E:\Projects\Camera Tunnel\Host\` holds `cameratunnel-host.exe` and its `panel` folder, copied from `build\bin\Release\` (both, together; check the copies against the build by hash) whenever a host change is finished, and `READ ME.txt` there says how to install or update from it. The user installs from there by double-clicking it on the PC and pressing Update.
- The user runs anything inside the VM and reports the output. Give exact commands, and say when admin is needed.
- Guest DLL on the host: `build\bin\Release\source-test.exe [seconds] [typeIndex] [--allocator]`. The host cannot reach its own VMCI listener, so this only exercises the placeholder path.
- The guest DLL logs to `C:\ProgramData\CameraTunnel\guest.log` in the VM and the installer to `setup.log` beside it; ask the user for them when something fails there.
- The VM needs one file, `build\bin\Release\cameratunnel-guest.exe`. The user copies it into the VM (not run from the shared folder: the installer refuses a network path), double-clicks it and presses Install.
- **Never install the virtual camera on the host.** Do not press Install or Remove in the VM app's window on the host, and do not run `cameratunnel-guest.exe --install` or `--uninstall` there except with `--from-window` from a shell that is not elevated (it then ends with exit code 102). Confirm that first: `whoami /groups` must show "Medium Mandatory Level". In an elevated shell the same command installs or removes for real, with no prompt, so do not run it there at all. Never raise a UAC prompt in a test.
- VM app on the host, without installing anything:
  - `guest-app-test.exe text` (wording of every state), `setup <scratch folder>` (install, update and remove against a scratch folder and a scratch registry key), `datafolder <folder>`, `embedded <exe> <dll>`, `ownfile <other exe> <scratch file>`, `desktopstart <exe> [switches]`, `strictstart <exe> [switches]` (the same after Media Foundation work and with the strong unmarshalling policy, as an elevated copy does it), `state [--strict]` (what this machine has installed, read only), `adminfolder <folder>`, `samefile <path> <path>`.
  - `cameratunnel-guest.exe --demo <state> [--theme dark|light]` shows the window in a made-up state without taking the focus: idle, live, paused, problem, hostoff, noreply, version, notinstalled, incomplete, older, checking.
  - The real window and tray icon can be started on the host: they show "Not installed" and "Not running". The window takes the keyboard focus; say so before a test run that opens it.
  - Everything that needs administrator rights (services, adding and removing the camera, the log folder's owner and rights) can only be seen in the VM.
- Status channel: `status-test.exe selftest` checks both ends over a local socket pair with no VM, and what the host program reports as a stream comes and goes, the 10-second Live hold included (it takes about 15 seconds). In the VM, `status-test.exe` prints the host program's state, `status-test.exe all` also plays a misbehaving VM, and `status-test.exe stall` plays one that asks for the video stream and stops reading (the host must cut it off; it turns the camera on for about 15 seconds). Camera apps in the VM must be closed for it: the camera's own connection would replace the test's, and the test then says "NOT SHOWN" instead of PASS.
- A panel talks only to the host program one folder up from it. The panel in the build folder shows "Not running" while only the installed host program runs, and the other way round.
- Control pipe from PowerShell: open `\\.\pipe\CameraTunnelHost`, send one line (`get`, `cameras`, `pause 0|1`, `camera <name>`, `notify 0|1`, `autostart 0|1`, `quit`), read `key=value` lines up to an empty line. The pipe reaches whichever copy is running, including the user's installed one, and pause, camera and the two switches are saved to their real settings: read the state with `get` first, never send `pause 0` when it was paused, and put back anything a test changed.
- Panel: `CameraTunnel.Panel.exe --stay` keeps it open for a picture. It takes the focus when it opens, and a stray panel blocks later tests, so check none is left running.
- Windows PowerShell's UI Automation reports standard Win32 controls as panes; tell them apart by class name (`Static`, `Button`). Made-up key presses (`keybd_event`) are not delivered on this machine; post `WM_KEYDOWN`/`WM_KEYUP` to the window instead.
- Host side alone: `cameratunnel-host.exe --selftest [WxH]` captures for 3 s, logs the camera's size, fps, the gaps between frames and the time per frame, and saves `%LOCALAPPDATA%\CameraTunnel\selftest-WxH.bmp` (converted back from NV12, so it shows what the VM receives). Default size 1920x1080. After changing capture or conversion code, run it at every size the guest advertises, not just the default: apps in the VM ask for 1280x720 and 640x360. The log is `%LOCALAPPDATA%\CameraTunnel\host.log`.
- The host program is installed for the user at `%LOCALAPPDATA%\Programs\Camera Tunnel\cameratunnel-host.exe` and starts at sign-in through the HKCU Run entry "Camera Tunnel Host" (`"<exe>" --run`). After changing host code, rebuild and run `build\bin\Release\cameratunnel-host.exe --install`: it stops the running copy, replaces it and the `panel\` folder beside it, writes the Start menu shortcut and the Installed apps entry, and starts the installed copy with `--run`. `--uninstall` undoes it and deletes the saved settings. Installing is the user's call: ask first, and before swapping a running copy check in the host log that the VM is not using the camera.
- **`cameratunnel-host.exe` with no switch does not run the program** (since 1.2.0): the installed copy starts the program if needed and opens the panel (that is the Start menu entry), any other copy opens the setup window. To run the build folder's copy in a test, start it with `--run`.
- Setup window and dialog without changing anything: `cameratunnel-host.exe --setup --demo <words> [--theme dark|light]` shows a made-up state without taking the focus. Words, separated by commas: one of `notinstalled`, `installing`, `installed`, `justinstalled`, `older`, `removed`; `own` (the installed copy shows the window); `other` (another copy than the installed one runs); `off`, `idle`, `live`, `paused` or `problem`; `nopanel`, `missing`, `net` or `war`; `fileonly` (a panel is installed, this file has none); and a result: `installfail`, `nostop`, `panelopen`, `removefail`, `removedmsg`, `startfail`, `savefail`. The dialog: `--runtimes --demo ok|missing|net|war`. `host-test.exe text` prints the wording of every state, `runtimes` what the check finds here and its parsing, `pipe` what the running program answers.
- The real setup window acts on the user's real installation: its Install, Update, Reinstall and Remove replace or delete the installed copy, and the check box changes the real sign-in entry. Pressing them in a test is a swap of the installed copy: ask first, check the host log, and put the installed copy and the settings back afterwards. It takes the keyboard focus.
- A host exe running from the build folder is locked and cannot be relinked: stop it first (`cameratunnel-host.exe --stop`).

## This machine

- Host: Windows 11 Pro, RTX 3060, NVIDIA Broadcast 2.3.0, VMware Workstation 26.0.1.
- DirectShow camera name: `Camera (NVIDIA Broadcast)`. It lists RGB32 and RGB24 only, 640x360 up to 3840x2160, up to 60 fps, and accepts `SetFormat` for any of them, but always delivers the output resolution set in the Broadcast app (1920x1080 at 30 fps here). Never assume the requested size is the delivered size; the host scales (`FrameScaler` in `host/convert`). It has a single frame buffer and waits a full frame period after getting it back, so time spent in the DirectShow callback lowers the frame rate one for one. Keep that callback to a copy; the real work runs on `Capture`'s worker thread. The ceiling is 29.8 fps (empty callback); we get about 29.1.
- Physical camera: HIK 2K Camera (USB `2bdf:0281`). It must stay connected to the host, not the VM, or Broadcast has no input.
- VMCI header: `C:\Program Files\Common Files\VMware\Drivers\vmci\sockets\include\vmci_sockets.h`. Referenced from there (`VMCI_SDK_INCLUDE` in CMake), not copied into the repo.
- Target VM: one VMware Workstation guest (its `.vmx` path is specific to this machine and deliberately kept out of this repo). Windows 11, 4 vCPUs, 8 GB, VMCI enabled, guest `vsock` and `vmci` drivers loaded. Do not edit the `.vmx` while the VM is running.
- ffmpeg: `F:\ffmpeg-8.0.1-full_build\ffmpeg-8.0.1-full_build\bin\ffmpeg.exe` (handy for listing DirectShow devices and formats).

## References

- smourier/VCamSample (MIT): the model for the virtual camera media source.
- santleme/hvcam: camera over vsock with a latest-frame-wins buffer.
- Microsoft docs: `MFCreateVirtualCamera`; "Frame Server custom media source".
- VMware VMCI Sockets Programming Guide.
