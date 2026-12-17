# Camera Tunnel: user interface round

## Context

Camera Tunnel works (Camera app, Teams, Google Meet; about 29 fps), but it has no interface. The host program is invisible: the only way to see whether it is running, streaming or failing is to read a log file, and every option is a command-line switch. The VM side is four loose files and a script run as administrator, and nothing in the VM shows whether the tunnel is working.

Goal: make both ends visible and controllable without a command line.

Decisions from the design discussion (2026-12-16):

- **Host:** tray icon plus a small panel. Controls: pause/privacy switch, camera choice, start-at-sign-in toggle, notifications.
- **Host panel technology:** WinUI 3 (the user chose a modern framework over native). Written in C#, as a separate program that opens on demand; the existing C++ program stays the always-on engine and owns the tray icon.
- **Runtimes:** installed on the host (not bundled), so Microsoft's updates patch them.
- **VM:** one native setup program with a window, single small file, nothing else needed in the VM. Plus a **tray icon in the VM** that shows whether the tunnel is working (added by the user).
- Not in this round: a message drawn on the placeholder picture.

Decisions from the mockup review (2026-12-16):

- **Icon:** design A. A plain outline that follows the taskbar colour, state shown as a coloured dot (none = ready, green = live, amber plus a slash = paused, red = needs attention). The host icon is a camera, the VM icon is a screen, so the two can be told apart when both taskbars are on screen. The tunnel-arch design was dropped.
- **Labels kept as written:** "Start when I sign in" (host panel) and "Show the tray icon when I sign in" (VM window). The host program starts at sign-in to the user's Windows account, not at boot.
- **VM tooltips** start with "Camera Tunnel (VM):".

**Mockup signed off by the user on 2026-12-16.** [mockups/ui.html](mockups/ui.html) is now the specification for layout, wording, states and icons; where the sketches below differ from it, the mockup wins. Decided at sign-off:

- **Quit** is in the tray icon's right-click menu only. The host panel's buttons are Pause/Resume and Open log.
- **Colours** as shown: no dot = ready, green = live, amber plus a slash = paused, red = needs attention.
- **Wording, host panel layout and the VM window** (three status lines, coloured advice line, buttons, checkbox) as shown.
- **Three notifications** on the host, all switched by the panel's one Notifications switch:
  - "The VM is using the camera": an app in the VM turned the camera on.
  - "The camera is paused": the VM asked for the camera while Camera Tunnel is paused.
  - "The camera cannot be opened": the VM asked for the camera and it could not be opened.
- **Each notification is shown once per episode**, never once per retry. The guest retries every second and apps reopen the camera when they change its size, so an episode ends only when the VM has not asked for the camera for 10 seconds. A new "using the camera" notification also needs the stream to have been off for those 10 seconds.

**Requirement from the user (2026-12-16): one install in the VM must stay enough.** After the user installs once, nothing may need to be run by hand again, including after VM restarts. How the design meets it:

- The camera is registered with system lifetime (`MFVirtualCameraLifetime_System`), which is meant to survive restarts.
- The same install adds a sign-in entry for all users of the VM (`HKLM\...\Run`), so the tray icon starts by itself at every sign-in. The camera does not depend on the tray program.
- The tray program only reads state; it never has to install or repair anything to make the camera work.
- No step in normal use needs administrator rights after the install.
- It must hold for any number of restarts (user, 2026-12-16). Nothing in the design is used up or counted per restart: both the camera registration and the sign-in entry are stored settings that Windows reads again at each start, and no code path removes or rewrites them outside Install and Remove. So nothing may be added later that needs renewing (no temporary files the camera depends on, no session-lifetime camera, no "run once" entries).
- The tray program is a Windows startup app: it shows under Task Manager > Startup apps and Settings > Apps > Startup, and can be switched off there or with the checkbox in the VM window. Switching it off must not affect the camera.
- If Windows ever drops the camera anyway (not known to happen; a major Windows upgrade is the untested case), the tray icon turns red and the window says "Not installed", so the user sees it and can press Install again. It is never a silent failure.

This is an acceptance check, not an assumption: the camera surviving a VM restart has not been observed yet (see Verification). If the check fails, the fix belongs in the installer, not in a "run this at every start" instruction.

Two consequences of the VM tray icon, both accepted in this design:

- The camera itself still needs a one-time install only. The tray icon is a small optional program that starts at sign-in in the VM; the camera works with or without it.
- The VM icon has to learn the state from somewhere. It asks the host over a second, tiny VMCI channel, so it never disturbs the video connection.

## What the user will see

These are the first sketches from the discussion, kept for the record. The signed-off mockup replaced them (see the decisions above for what changed: no Quit in the panel, three notifications).

**Host tray icon** (next to the clock), four states: grey = idle, waiting for the VM; green = live; amber = paused; red = problem (camera cannot be opened). Hover shows the status text. Left-click opens the panel; right-click opens a short menu (status line, Pause/Resume, Open panel, Open log, Quit).

**Host panel** (WinUI 3, opens above the tray, closes on Esc or when it loses focus):

```
┌────────────────────────────────────┐
│ Camera Tunnel              ● Live  │
│ Sending 1280x720 at 29 fps to VM   │
│                                    │
│ Camera  [Camera (NVIDIA Broadc… ▾] │
│                                    │
│ Start when I sign in        [ on ] │
│ Notifications               [ on ] │
│                                    │
│ [ Pause ]   [ Open log ]   [ Quit ]│
└────────────────────────────────────┘
```

**Notifications:** one Windows notification when the VM asks for the camera and it cannot be opened (for example NVIDIA Broadcast is closed). Once per problem, not once per retry.

**VM app** (one file, `cameratunnel-guest.exe`): double-click opens a window; after install it also sits in the VM's tray.

```
┌ Camera Tunnel ─────────────────────── x ┐
│  Camera "NVIDIA Broadcast (Host)"       │
│                                         │
│  ● Installed in this VM (version 1.1)   │
│  ● Host program: running                │
│  ● Stream: live, 1280x720 at 29 fps     │
│                                         │
│  [ Install / Update ]     [ Remove ]    │
│  [ Open the Camera app to test ]        │
│  [x] Show the tray icon at sign-in      │
└─────────────────────────────────────────┘
```

VM tray states: green = live; grey = ready (host reachable, camera idle); amber = paused on the host; red = host program not running, or camera not installed.

## Design

### 1. Host engine: `cameratunnel-host.exe` (C++, existing)

New files under `host/`; existing ones extended.

- **`status.h/.cpp`**: one thread-safe status record: state (Idle, Live, Paused, CameraProblem), camera name, requested size, the camera's own size, frames sent in the last second, session start, last problem text. `Server` writes it; tray, control pipe and VM status channel read it. A change posts a message to the tray window. It also raises the three notification events (stream started, VM asked while paused, camera could not be opened), each limited to once per episode as decided at sign-off.
- **`settings.h/.cpp`**: camera name, paused, notifications on/off, in `HKCU\Software\CameraTunnel`. Start-at-sign-in stays the existing Run value. Paused is remembered across restarts (safer for a privacy switch).
- **`server.cpp`**: honour pause (refuse new sessions with a new `Status::Paused`, end the current one when paused); end the session when the camera choice changes (the guest reconnects within a second); count frames per second into the status record; report camera-open failures to it.
- **`capture.cpp`**: add `ListCameras()`, reusing the device enumeration already in `FindDevice`.
- **`tray.h/.cpp`**: hidden window + `Shell_NotifyIcon`; icon and tooltip per state; right-click menu; left-click starts the panel (falls back to the menu if the panel is missing); balloon notifications; re-adds the icon on `TaskbarCreated` (Explorer restart). `main.cpp` runs a message loop instead of waiting on the stop event.
- **`control.h/.cpp`**: named pipe `\\.\pipe\CameraTunnelHost`, local clients only, current user only. One short text exchange per connection: the panel sends a command line (`get`, `pause 0|1`, `camera <name>`, `autostart 0|1`, `notify 0|1`, `cameras`, `quit`) and gets the status snapshot back as `key=value` lines. The panel polls twice a second while open. No JSON library needed on the C++ side.
- **`vmstatus.cpp`** (in `Server` or beside it): a second VMCI listener on a new port for the VM tray: one small request, one small reply, close.
- **`main.cpp` `Install()`**: also copy the `panel\` folder next to the exe. Reuse the existing copy-retry and Run-key code.
- **Icons:** four `.ico` files under `assets/`, embedded as resources (`host/host.rc`). Generated once with a PowerShell script using System.Drawing (built into Windows, no new dependency) and committed.

### 2. Wire format: `common/protocol.h`

- `Status::Paused = 4`. Old guest DLLs already treat unknown statuses as "refused, retry", so this is backward compatible.
- `kVmciStatusPort = 47001`, `StatusQuery {magic, version}`, `StatusReply {magic, version, state, width, height, fpsTimes10, hostVersion}`. (The first sketch also had a `paused` field; it was left out in step 6 because `state` already says it.)
- `guest/camera/receiver.cpp`: log "the host is paused" for the new status (one `case` in the existing `switch`).

### 3. Host panel: `host/panel/` → `CameraTunnel.Panel.exe` (C#, WinUI 3)

- Unpackaged, framework-dependent: needs the .NET runtime and the Windows App Runtime on the host.
- Hand-written `.csproj` (`WindowsPackageType=None`, x64), built with the `dotnet` CLI; no Visual Studio IDE. NuGet package: `Microsoft.WindowsAppSDK` only.
- One small window: no title bar, Mica background, system light/dark theme, placed above the tray on the taskbar's monitor. Single instance; a second launch closes the open one (so the tray icon toggles it).
- `PipeClient.cs` talks to the engine's pipe; `MainWindow.xaml(.cs)` binds the controls. If the engine is not running, the panel says so and offers to start it.
- Output goes to `build/bin/Release/panel/` so `--install` picks it up.

### 4. VM app: `guest/app/` → `cameratunnel-guest.exe` (C++, native, single file)

Replaces `cameratunnel-guest-setup.exe`, `install-guest.cmd` and `uninstall-guest.cmd`. Embeds `cameratunnel-guest.dll` as a resource. Static CRT, no runtime needed in the VM.

- **Window** (normal rights): the three status rows, the buttons and the checkbox shown above. Standard Windows controls, dark title bar and background when Windows is in dark mode.
- **Install / Update and Remove** relaunch the same exe elevated (`--install`, `--uninstall`; UAC prompt). The elevated copy does what the scripts do today, in code: stop `FrameServerMonitor` and `FrameServer`, copy itself and the DLL to `%ProgramFiles%\Camera Tunnel\`, create `%ProgramData%\CameraTunnel` with the LOCAL SERVICE permission, write the CLSID registration, `MFCreateVirtualCamera(...)->Start()` (from the current `guest/setup/main.cpp`), add the sign-in entry for the tray, and add an entry under Windows "Installed apps" so it can also be removed from Settings.
- **Tray** (`--tray`, started at sign-in and after install): asks the host for status every 2 seconds over the status port, shows the state icon and tooltip; left-click opens the window; right-click menu has the status line, Open, Exit.
- "Installed" is read from the registration and the installed DLL's version resource. All binaries get a version resource (1.1.0).
- Reuses `common/vmci_socket.*`, `common/log.*`, `guest/ids.h`.

### 5. Project rules and docs

- `CLAUDE.md` hard constraints: C# and the Windows App SDK are allowed **for the host panel only**; the engine and everything in the VM stay C++ with no packages. Dependencies section: add the .NET SDK, the Windows App Runtime and the NuGet package, each with its update check.
- `README.md`: new install steps (host: `--install`; VM: copy one file, double-click, Install), screenshots described in words, updated troubleshooting.
- `docs/PLAN.md`: add this round as a new section with its own status list.
- Working rules, recorded in `CLAUDE.md` and in memory so they hold in later sessions: UI work starts with a mockup the user signs off; every code increment ends with a standard code review and a security review; a round ends with a maximum review increment.
- Top-level `CMakeLists.txt`: add `guest/app`, drop `guest/setup`; the panel is built by `dotnet`, driven from a short `scripts/build-panel.cmd`.

## Steps

### Step 1. Mockup first (no product code until it is signed off)

One self-contained web page, `docs/mockups/ui.html`, that the user opens in a browser. No external files, fonts or scripts, so it works offline and sends nothing anywhere.

It shows, drawn to look like Windows 11:

- the host tray icon in its four states, with the tooltip text for each;
- the host right-click menu;
- the host panel, including the "engine not running" variant;
- the notification;
- the VM window in its states (not installed, installed and ready, live, host not running, paused);
- the VM tray icon in its states;
- the icon design itself, enlarged, at the real 16-pixel size, and on light and dark taskbars.

Switches on the page: state (idle, live, paused, problem) and light/dark. All wording on the page is the wording the real UI will use.

It imitates the look; the real controls will differ slightly, and the page says so.

**Gate:** the user reviews it, we change it until it is right, and the user signs it off. The signed-off mockup then replaces the text sketches in this plan as the specification for layout, wording, states and icons. Design changes that affect the engine (an added or dropped control, a new state) are folded into the steps below before any code is written.

### Code increments

Each of these is one increment and ends with the review described in the next section.

2. **Toolchain (go/no-go).** Check current versions first (as of this plan: .NET 11, released 2026-11-10; Windows App SDK 2.4.0; verify both again before installing). Install the .NET SDK and the Windows App Runtime with winget (UAC approval needed). Build and run a bare WinUI 3 window from the command line. If .NET 11 is not yet supported by the Windows App SDK tooling, use .NET 10 (the current long-term-support line). If a WinUI 3 window cannot be built without the Visual Studio IDE at all, stop and come back with options. (Nothing to review here beyond the project file and pinned package version.)
3. **Engine core.** Status record, settings, pause, camera list and choice, control pipe. Test with a few lines of PowerShell talking to the pipe.
4. **Engine tray.** Icons, tray icon, menu, notifications, message loop.
5. **Host panel.** Window, pipe client, controls; `--install` copies it.
6. **Wire format and VM status channel.** Protocol additions, status listener, guest DLL `Paused` case.
7. **VM app.** Install/remove in code, window, tray. Retire the setup exe and the scripts.
8. **Docs, rules, hand-off.** Update `CLAUDE.md`, `README.md`, `docs/PLAN.md`; put the single VM file in `E:\Projects\Camera Tunnel\`.

### Step 9. Review increment (after all code increments)

A final pass over everything this round changed, as its own increment:

- Code review at the **maximum** level (`/code-review max`), over the whole round's diff against the commit the round started from.
- Full security review (`/security-review`) over the same diff, plus the checklist below read against the finished code rather than one increment at a time.
- Fix what is found, rebuild, rerun the verification list, and report: what was found, what was fixed, what was left and why.

## How each code increment ends

Decided by the user on 2026-12-16: a standard review after every increment, a maximum review at the end.

1. Build with no warnings; run that increment's checks from the Verification section.
2. **Code review, standard level** (`/code-review medium`) on that increment's changes only.
3. **Security review** (`/security-review`) on the same changes.
4. Fix the findings, rebuild, recheck. A finding I decide not to fix is listed with the reason, not dropped.
5. Report to the user: what was built, what the two reviews found, what was fixed. Then the next increment. Commit and push only when asked.

Security points the reviews must cover, because this round adds the first code that runs with administrator rights and the first that accepts commands:

- **Control pipe (host):** only the signed-in user can connect; remote clients rejected; first-instance flag so another program cannot pre-create the pipe; every command length-limited and validated; the camera name is matched against the enumerated list, never used as a path or command.
- **Starting the panel:** by full path next to the engine's own exe, never through the search path or a shell string.
- **VM installer (elevated):** copies only its own embedded files to a fixed Program Files path; no file or folder a normal user can write is trusted or executed while elevated; no DLL loaded from the current or download folder (safe DLL search set at start); every path written to the registry is quoted; services are stopped and started by name through the service API, not by building command lines.
- **VM status channel and video channel (host):** the VM is treated as untrusted input: fixed-size messages, magic and version checked, sizes bounded, nothing from the VM reaches a file path, the registry or a command line. The reply carries status only, no host details beyond what the tooltip shows.
- **Settings:** values read from the registry are validated the same way as values from the pipe.
- **Supply chain:** the one NuGet package is pinned to an exact version with a lock file; versions are checked for updates at the start of a build session, per the keep-dependencies-current rule.
- **Privacy:** pause really stops capture (the camera is closed, not just hidden); logs contain no frames and no personal details; nothing in this round opens a network (IP) socket.

Rough size: about twice the code of the first round's host program; the VM app is the largest piece. Estimate 6 to 9 hours of working time including the mockup rounds and the reviews; the toolchain step is the main unknown. The maximum review at the end is the most expensive single step in tokens.

## Things only the user can do

- Open the mockup page, say what to change, and sign it off.
- Approve the UAC prompts for the two runtime installs on the host.
- In the VM: copy the one file in, double-click it, press Install, approve UAC.
- Report what the VM window and tray icon show; I cannot see inside the VM.

## Verification

Host, checked by me (the panel by capturing only its own window, not the whole screen):

- Tray icon appears on start and after an Explorer restart; tooltip and icon follow the state.
- Pipe commands work from PowerShell: `get`, `pause 1`, `pause 0`, `cameras`, `camera <name>`.
- Panel opens above the tray, shows the same state as the tooltip, every control changes the engine and survives a restart; closes on Esc and on losing focus.
- `--camera` pointed at a camera that does not exist produces the red icon and exactly one notification.
- With Notifications switched off in the panel, none of the three appears.
- `--selftest` still passes at all five sizes at about 29 fps (the capture path is untouched).

With the VM, checked by the user:

- Fresh install from the single file: camera appears in the Camera app; VM tray icon is grey, then green while Teams or Meet uses the camera, with the size and rate in the tooltip.
- Pause on the host: host icon amber, VM icon amber, the app in the VM shows the dark placeholder within about a second; Resume brings the picture back without restarting the app.
- Notifications on the host: exactly one "The VM is using the camera" when an app in the VM turns the camera on (not a second one when the app changes the picture size); exactly one "The camera is paused" when an app in the VM uses the camera while paused, however long it keeps asking.
- Quit the host program: VM icon red, placeholder in the app; starting it again recovers.
- Switching the camera in the panel changes the picture in the VM within a couple of seconds.
- **One install is enough, for any number of restarts:** restart the VM twice without touching Camera Tunnel. After each restart the camera is still listed in the Camera app and in Teams or Meet, the VM tray icon is back by itself, and the picture arrives without running or approving anything. Also after a VM shutdown and cold start, and with the tray startup app switched off (the camera must still work). The camera part can be checked before this round is built: the version installed now uses the same permanent registration, so the user's next ordinary VM restart already shows whether it survives.
- Host sign-out and sign-in: host icon returns.
- Remove (from the window and from Windows "Installed apps") deletes the camera, the files and the tray entry.

## Risks

- **The mockup is an imitation.** A web page cannot match WinUI 3 or native controls pixel for pixel. It settles layout, wording, states and icons; small visual differences in the real thing are expected and will be shown to the user when the panel first runs.
- **WinUI 3 from the command line.** C# WinUI 3 normally builds with `dotnet`, but this project has only the Build Tools, not the IDE. Step 2 exists to find out before anything depends on it.
- **A second language and a package.** The panel adds C#, NuGet and two runtimes to keep current. Contained by keeping the panel optional: the engine, its tray menu and the camera all work without it.
- **Native dark mode in the VM app.** Standard Windows controls only partly follow dark mode. If it looks wrong, the window falls back to the light system look rather than half-dark.
- **Status channel cannot be tested on the host** (the host cannot reach its own VMCI listener), like the video channel. It is only proven in the VM.
- **Old guest DLL with new host:** pause still works (the old DLL retries and shows the placeholder); only its log wording is generic until the VM app is updated.

## Status

Last updated 2026-12-17. Plan approved by the user on 2026-12-16.

- **Step 1, mockup: done. Signed off by the user on 2026-12-16.**
  - File: [mockups/ui.html](mockups/ui.html). Self-contained page; situations Idle, Live, Paused, Camera problem, Host not running, Not installed in VM; light and dark themes. The address carries the view as `#situation-theme`, for example `#paused-dark`.
  - Also published as a private artifact for the user (title "Camera Tunnel UI mockup"); republish it from the same file after any change. Its link and id are in Claude's memory, not here.
  - What was decided is under "Decisions from the mockup review" above.
- **Step 2, toolchain: done on 2026-12-16. Result: go.** A WinUI 3 window builds and runs from the command line with no Visual Studio IDE.
  - Installed on the host: .NET SDK 11.0.101 (winget id `Microsoft.DotNet.SDK.11`) and Windows App Runtime 2.7.2. winget only had runtime 2.7.0 that day, so 2.7.2 came from Microsoft's own installer (`https://aka.ms/windowsappsdk/2.7/2.7.2/windowsappruntimeinstall-x64.exe`), run after checking its Microsoft signature.
  - Project: `host/panel/` (`CameraTunnel.Panel.csproj`, target `net11.0-windows10.0.19041.0`, unpackaged, framework-dependent). It still holds only the toolchain test window; step 5 replaces the content.
  - Packages: `Microsoft.WindowsAppSDK.WinUI` and `Microsoft.WindowsAppSDK.Runtime`, both pinned to 2.7.2, instead of the whole `Microsoft.WindowsAppSDK` package. That halves what gets pulled in (8 packages, not 16) by leaving out the AI, machine-learning, search and widget parts. Without the Runtime package the build silently switches to bundling the runtime.
  - `packages.lock.json` pins everything; `nuget.config` allows nuget.org only; `scripts/build-panel.cmd` restores in locked mode and builds into `build/bin/Release/panel/` (36 files, about 36 MB).
  - Checked: built with 0 warnings; the window opened, showed WinUI controls and ".NET 11.0.1", and closed cleanly.
- **Step 3, engine core: done on 2026-12-16, both reviews included.** Not installed yet: the copy running on the host is still the pre-UI build.
  - New in `host/`: `status` (state, stream figures, the three notification events with the once-per-episode rule), `settings` (`HKCU\Software\CameraTunnel`, install paths, the sign-in entry), `engine` (one set of calls over server, status and settings), `control` (the pipe). `capture` gained `ListCameras()`. `common/version.h` holds 1.1.0. `Status::Paused = 4` is in `common/protocol.h` already.
  - Control pipe: `\\.\pipe\CameraTunnelHost`, signed-in user only, no remote clients, one instance, first-instance flag. One exchange per connection in UTF-8: a command line of at most 512 bytes, then `key=value` lines ending with an empty line. Commands: `get`, `cameras`, `pause 0|1`, `camera <name>`, `notify 0|1`, `autostart 0|1`, `quit`. The format is described at the top of `host/control.h`.
  - Checked on the host: builds with no warnings; 41 pipe checks pass (every command, bad and over-long input, invalid UTF-8, a silent client, a second pipe with the same name, pause surviving a restart, the sign-in entry); self-test passes at all five sizes at 29.1 to 29.3 fps.
  - Code review (`/code-review medium`) found five problems, all fixed: `--install` no longer switches start-at-sign-in back on after the user switched it off under Startup apps; the panel's sign-in switch registers the installed copy, not whichever copy is running; pausing while the camera is still opening no longer raises the "paused" notification; a session being ended can no longer write into the next connection (the session's socket is closed from outside only while the session is inside a socket call); a pause or camera change waits at most 3 seconds for a camera driver that has stopped answering.
  - Security review (`/security-review`): no high or medium findings. It checked the pipe's access list, remote and low-integrity clients, name squatting, the read buffer, the overlapped I/O, command parsing, registry reads, the sign-in entry, the session teardown and the package setup. Two notes below its bar, both acted on: (1) the outside close of a session's socket now waits half a second for the session to end by itself, so it only ever happens to a session that is blocked; (2) **for step 5:** the panel must open the pipe so that it checks the pipe's owner is the signed-in user before sending anything (`PipeOptions.CurrentUserOnly`, impersonation level Identification), because the host side cannot protect a client from a fake pipe made by another account.
  - **Not checkable on the host, for the user to check in the VM once this build is installed:** pausing while an app in the VM shows the camera (dark picture within a second, back on resume); changing the camera mid-stream; that the stream still starts and stops normally (the way sessions end was reworked).
  - Decided while building: `--camera` on the command line now overrides the saved camera for that run only; `--uninstall` also deletes the saved settings; a hung camera driver can still hold up Quit (to be handled in step 4 with a forced exit after a few seconds).
- **Step 4, engine tray: done on 2026-12-16, both reviews included.** Not installed yet.
  - New: `host/tray` (hidden window, icon, tooltip, right-click menu, the three notifications), `host/host.rc` + `host/resource.h` (icons, version information 1.1.0, description "Camera Tunnel"), `host/host.manifest` (per-monitor DPI), `assets/*.ico` drawn by `scripts/make-icons.ps1` (host and VM icons, four states, for dark and light taskbars, plus `app.ico`). `main.cpp` runs the tray's message loop; if the camera does not close within 5 seconds of a quit the process ends anyway.
  - Left click: opens the panel; a click while the panel is open, closing or just closed (half a second) does nothing, which is what makes the click close it (the panel closes itself on losing the focus). No panel installed: the menu opens instead. Menu: status line, Open Camera Tunnel, Pause/Resume camera, Open log, Quit.
  - Checked on the host: builds with no warnings; 12 tray checks pass (icon registered, menu contents when ready and when paused, stop while the menu is open, a close request ends the program, version information).
  - Code review found five problems, all fixed: a close request left the program running with no icon; a double-click opened and closed the panel; the tooltip could stop showing after a notification; the icon could be left dead if the taskbar was busy at sign-in; and the socket point again, now closed by having every socket call look at the end flag first (`cancel` argument of `SendAll`/`RecvAll` in `common/vmci_socket`).
  - Security review: no high or medium findings.
  - Differences from the mockup, to tell the user: the right-click menu is the standard Windows menu and stays light in dark mode (a dark one needs undocumented Windows calls); the camera-problem notification asks "Is NVIDIA Broadcast running?" only when the chosen camera is the NVIDIA one, otherwise "Is it connected, and not in use by another app?"; Windows 11 puts a new tray icon in the overflow area until the user drags it out.
  - **Not checkable on the host:** how the icon and the notifications look, and the notifications themselves (they need the VM to ask for the camera).
- **Step 5, host panel: done on 2026-12-16, both reviews included. Approved by the user on 2026-12-16.** Not installed: the copy running on the host is still the pre-UI build.
  - Files in `host/panel/`: `Program.cs` (entry point, one panel at a time), `App.xaml(.cs)`, `MainWindow.xaml(.cs)` (the window and all its logic), `PipeClient.cs` (pipe opened with `CurrentUserOnly` and impersonation level Identification, as the step 3 security review asked), `HostStatus.cs` (reads a reply). The build makes no debug file (it would carry the build machine's folder paths).
  - Behaviour: no title bar, always on top, sized to its content, placed in the screen corner nearest the mouse pointer; asks the host program for its status twice a second and for the camera list every 5 seconds; closes on Esc (the first Esc only closes an open camera list) and on losing the focus; `--stay` keeps it open (for screenshots); shows the "not running" version with a Start button when the pipe does not answer twice in a row. Something the user pressed just before the panel closes (Pause, above all) is still sent: the window disappears at once, the program ends when the command is through. A refusal from the host program, or a failure to open the log or start the host program, is shown in the small line for 6 seconds.
  - Tray icon and panel together: a left click opens the panel; a click while it is open closes it, also when the panel never got the focus (the host program asks it to close); a double-click opens one panel and leaves it open; "Open Camera Tunnel" in the menu brings an open panel to the front.
  - `--install` now makes the installed `panel\` folder the same as the one beside the program being run: replaced if the build has one, removed if it has not. The panel's program file is deleted first and copied last, so an open panel is never left with half its files and a half-copied one cannot be started. With a panel open, `--install` still installs and starts the host program, says the panel was not replaced and exits with 1. `--uninstall` removes the folder the same way. Neither follows a folder link.
  - Also fixed on the way: every log line ended with two carriage returns (`common/log.cpp` opened the file in text mode), which editors show as an empty line after each line. This is in the common code, so the guest DLL picks it up when it is next rebuilt and reinstalled (step 7).
  - Checked on the host, all passing: panel behaviour, 48 checks (wording in each state, Start button, one panel at a time, Pause/Resume, both switches, the sign-in entry going and coming back, camera list and choosing a camera, the host program stopping and returning, a pause pressed as the panel closes); tray and panel, 8 checks; focus and keyboard, 5 checks; `--install`/`--uninstall`, 34 checks, after which the old build was put back by its own `--install`; the step 3 pipe checks (41) and step 4 tray checks (12) again; self-test at all five sizes at 29.1 to 29.2 fps. Pictures of the panel's own window were taken in the not-running, ready and paused states and of the open camera list.
  - Found by the tests and fixed: the window shrank to a sliver (it sized itself from a height that could never exceed its own); after "Start Camera Tunnel" the camera list could hold one camera for up to 10 seconds (a skipped list request was not made up for).
  - Code review (`/code-review medium`) found eight problems, all fixed: the menu's Open made the host program lose track of the open panel; a second start could not bring the open panel to the front; a Pause could be lost if the panel closed straight after; uninstalling with a panel open left half a panel; a refusal from the host program was not shown; a notification due before the icon was on the taskbar was dropped (step 4 code); a click on the icon reopened a panel the host program had not started; the panel's own error messages were overwritten within half a second.
  - Security review (`/security-review`): no high or medium findings. All five points it was asked to confirm hold (pipe owner checked before anything is sent; programs started by full path only; nothing from the pipe becomes a path, command line or registry value; delete and copy do not follow folder links; packages pinned, locked and from nuget.org only). One note below its bar acted on: a `panel` folder that is itself a link is removed as a link before anything is deleted. Notes left as they are, with the reason:
    - A second start of the panel lets any program take the foreground for a moment (`AllowSetForegroundWindow` for any process), because it does not know the open panel's process. A focus nuisance, not a way in.
    - A low-integrity program of the same user that grabbed the pipe name before the host program could show the panel a false status. It gains nothing else, and the tray icon stays truthful. A check of the pipe server's program file would close it; candidate for the review increment.
    - `Microsoft.Windows.SDK.NET.Ref` (10.0.19041.87 on 2026-12-16) is not in the lock file: its version comes with the installed .NET SDK. Left that way on purpose so it follows SDK updates.
  - Tests took the keyboard focus from the user several times (the panel takes the focus when it opens), and one test panel was left open for about two minutes before it was noticed and closed.
  - **Not checkable by Claude, for the user:** how the panel looks on the real screen above the tray (the pictures are of the window alone; its edge sits about 20 pixels from the screen edge, the mockup shows 12), and a real mouse click on the tray icon opening and closing it. Needs the new build installed.
  - Not exercised: the "Open log" button (it would open an editor on the user's desktop); the messages for a refused command (they need a camera to vanish or the registry to fail).
- **Step 6, wire format and VM status channel: done on 2026-12-16, both reviews included. Approved by the user on 2026-12-16.** Not installed, and nothing new has been put in the VM folder yet.
  - What it is: a second VMCI connection, on port 47001, that the VM's tray program (step 7) will use every two seconds to ask the host program what it is doing. The VM sends 8 bytes (`StatusQuery`), the host program answers with 28 (`StatusReply`: ready, live, paused or camera problem; the stream's size and rate while live; the program version) and the connection is closed. It never touches the video connection, and being asked does not count as the VM using the camera. The format is in `common/protocol.h`.
  - Versions: the host program answers whatever version the question has, always in its own version, and a later version may only add fields at the end. That is how the VM app tells "the host program is a different version" from "the host program is not running".
  - New files: `common/status_query` (both ends of the exchange, so they cannot drift apart), `host/vmstatus` (the listener and what the VM is told), `tools/status-test` (a test tool for the VM, with a self-test that needs neither VM nor host program). `common/vmci_socket` gained waits with a time limit. The guest DLL logs "the camera is paused on the host; waiting for it to be resumed" instead of a generic refusal; that reaches the VM when the DLL is next installed (step 7).
  - The VM is not trusted: a question must arrive within 0.3 seconds, nothing in it is used except to see that it is a question, something that is not a question gets no reply, and the reply holds only what the VM's tooltip shows. What the VM does wrong is logged at most once a minute.
  - If the port cannot be opened (or its socket goes wrong later) the host program runs on without it, says so once in the log and tries again every 5 seconds.
  - Checked on the host, all passing: self-test of both ends over a local socket pair, 21 checks (the ordinary exchange in each state; a silent VM, half a question, wrong bytes, another version; a host that sends a wrong version, impossible figures, too little or nothing; a wait that cannot be made); the host program with the listener, 19 checks (both ports open, the control pipe, pause and resume, clean stop in a few milliseconds, three restarts, the port taken by another program at start and then freed, stopping while still waiting for the port; these also show that `select()` and non-blocking mode work on the host's VMCI listening socket); the step 3 pipe checks (41) and step 4 tray checks (12) again; the guest DLL's placeholder path through `source-test` (30 fps).
  - Code review (`/code-review medium`) found five problems, all fixed: (1) if the timed wait itself failed, the code fell back to waiting without a limit, which a silent VM connection could have used to hang the listener and the program's shutdown; a failed wait now fails. (2) The VM end rejected a rate above 60 fps while the host program sent the measured rate, which can come out a little higher with a 60 fps camera; the host program now caps what it reports at the limits the VM accepts, and both use the same constants. (3) A silent connection held up the next question for a full second; now 0.3 seconds, with room for 16 waiting connections instead of 4. (4) If the port could not be opened at start it was never tried again. (5) Stopping closed the listening socket from another thread; now one thread opens, uses and closes every socket and stopping only sets a flag.
  - Known and left: questions are answered one at a time, so a program in the VM that keeps opening connections can still delay the VM's own tray icon. It cannot affect the camera or anything on the host.
  - Security review (`/security-review`): no high or medium findings. All seven points it was asked to confirm hold: nothing the VM sends can reach outside a fixed 8-byte buffer or decide anything except "is it a question"; the reply holds only initialised, intended fields (no padding, no camera name, no host details); every socket is used and closed by one thread, once; the `select()` use is correct; a false reply cannot harm the asker beyond a wrong tooltip; nothing from the VM is logged or used as a format; the guest DLL's new case changes no control flow. Notes below its bar:
    - Acted on: the listening socket is now non-blocking, so that accepting a connection that has already gone again cannot hold the listener (and a shutdown) until the next connection.
    - Left: sending the 28-byte reply has no time limit. It goes into a new connection's empty queue and cannot block in practice.
    - Left: any VM on this PC can ask, not only the target VM. It learns only the state, the stream's size and rate and the program version; the video port has always been open to them in the same way.
    - **For step 7:** a reply may say "live" with a size or rate of zero; the VM app must only print these figures, never divide by them.
  - **Not checkable on the host (the host cannot reach its own VMCI ports), for the user to check in the VM once the new build is installed:** the exchange itself. `status-test.exe` run in the VM prints the host program's state; `status-test.exe all` also plays a misbehaving VM and prints what the host program did. Its `status-test.log` must not contain "select() failed", and `host.log` must not contain "status channel: waiting for a status connection failed": the timed waits rely on `select()` working on VMCI sockets in the VM, which is documented by VMware and works on the host's listening socket, but has not been seen working in the VM.
- **Step 7, VM app: done on 2026-12-16, both reviews included. Approved by the user on 2026-12-16.** Not installed anywhere.
  - What it is: one file, `cameratunnel-guest.exe` (about 0.7 MB), with the camera DLL inside it. Nothing else is needed in the VM. Started without a switch it is the window; `--tray` is the icon next to the clock; `--install` and `--uninstall` do the work with administrator rights (the window starts them itself and Windows asks for approval). `guest/setup/`, `scripts/install-guest.cmd` and `scripts/uninstall-guest.cmd` are deleted.
  - Files: `guest/app/` (`main`, `window`, `tray`, `setup` = install and remove, `monitor` = the look at the state every 2 seconds, `state`, `text` = all wording, `launch`, `paths`, `app.rc`, `app.manifest`), `guest/camera/camera.rc` (version 1.1.0 on the DLL), `LogClose()` in `common/log`, and `tools/guest-app-test/` (developer tests).
  - Install, in order: prepares the log folder under ProgramData; removes an earlier camera and stops the two camera services; writes the DLL and a copy of itself to `%ProgramFiles%\Camera Tunnel\`; registers the camera's class; adds the camera to Windows (permanent, all users); writes the sign-in entry and the "Installed apps" entry. Remove undoes it in the opposite order and stops if Windows keeps the camera. A file that is in use is renamed aside and deleted at the next restart; nothing is ever deleted by pattern outside the install folder.
  - **One install stays enough:** the camera is registered with system lifetime, and the tray icon starts through one all-users sign-in entry (`HKLM\...\Run`, value "Camera Tunnel"). Nothing is renewed at a restart. The checkbox "Show the tray icon when I sign in" is a per-user switch on top of that entry (`HKCU\Software\CameraTunnel`, `TrayAtSignIn`); it and the Windows "Startup apps" switch only affect the icon, never the camera.
  - The window follows the mockup: three status lines with coloured dots, the advice line, Install (or Reinstall / Update), Remove, "Open the Camera app", the checkbox; light and dark; real text and button controls, so screen readers can read it. The tray icon uses the VM (screen) icons, with the tooltips from the mockup and a menu of status line, Open Camera Tunnel, Open the Camera app, Exit.
  - **Added beyond the mockup, to tell the user:** states the mockup did not have ("Checking…", "Not complete" when only part of an install is there, "Installed (an older version)" with an Update button, host program "Not answering" and "A different version"); a red icon when the camera is not installed; the start from a shared or network folder is refused with the advice to copy the file into the VM first; after Remove from the installed copy its last file goes at the next restart; `--demo <state> [--theme dark|light]` shows the window in a made-up state for screenshots.
  - **With the old host build the VM app says "Host program: Not running"** although the camera works: the old build has no status port. It reads correctly once the new host build is installed.
  - Checked on the host, all passing: the real window and tray icon, 35 checks (texts and buttons on a PC without the camera, a second start bringing the first to the front, Esc, the checkbox writing the setting, tray start / replace / quit / sign-in start with the switch off / menu, the installer refusing to work without rights and not starting itself again, every DLL loaded from the Windows folder even with 12 copies planted beside the program); install, update and remove against scratch folders and a scratch registry key, 36 checks (including the old program running during an update, the DLL in use, remove twice); the log folder against links, 9 checks; wording in every state; the program carrying exactly the DLL that was built, also after the DLL is rebuilt; holding its own file during an install, 8 checks; starting the tray icon through Explorer; pictures of the window in 11 states in light and dark. Again: status self-test (21), status listener (19), control pipe (41), the guest DLL's placeholder path (30 fps). The whole solution builds with no warnings.
  - Code review (`/code-review medium`) found seven problems, all fixed: (1) with User Account Control off and a non-administrator account, `--install` started copies of itself without end; (2) an install or remove started from an administrator prompt left the old tray icon running; (3) a cancelled sign-out made the tray icon quit; (4) started with "Run as administrator", the window gave the tray icon administrator rights too (it is now started through Explorer with ordinary rights, and a later ordinary start can still bring that window to the front); (5) an update that failed left a camera that had worked removed from Windows (it is added back); (6) a log folder owned by a single account was trusted (now only the administrators group or the system); (7) Remove could delete log files in a folder it had not been able to check. Added with these: the tray icon ends by itself once Camera Tunnel is removed and its program file is gone.
  - Security review (`/security-review`, read twice: the increment, then the fixes): no high or medium findings. All fourteen points it was asked to confirm hold (what is elevated and with which switches, where the installed files come from, DLL search, the ProgramData and Program Files handling, registry quoting, services, named objects, window messages, the untrusted status reply, memory safety, logging). Its second read found a plain bug in the fixes, now fixed: an install or remove started from an already elevated prompt would have failed at the camera step (COM was started the wrong way round). Notes below its bar that were acted on:
    - The installer holds its own program file open during an install, checks it is the file that is running, and copies from that open file, so nothing can be swapped in under its name.
    - A copy with administrator rights no longer signals the tray icon's named event, and opens the Camera app through Explorer.
    - Log files of other owners left in a kept log folder are deleted; a start from a network folder is refused for an elevated start too.
  - Notes left as they are, with the reason:
    - Stricter COM settings for the elevated copy (unmarshalling policy, fixed impersonation level): they could break the Media Foundation calls, which cannot be tried on the host. Candidate for the review increment, after the install has been seen working in the VM.
    - LOCAL SERVICE can write the log folder: needed, the camera DLL logs as that account.
    - Folders moved aside as `.untrusted-...` stay on disk: they are not entered, so they are not deleted either.
    - Another program of the same user can take the tray icon's or window's names and keep them from starting: a nuisance only, nothing with rights depends on them.
    - When a standard user gets the rights by typing an administrator's password, the per-user tray switch that is read and cleaned up is the administrator's, not the user's.
  - **Not checkable on the host, for the user to check in the VM:** everything that needs administrator rights (stopping the services, adding and removing the camera, the log folder's owner and rights, delete at restart, the tray icon started through Explorer after an install); whether Windows lists the virtual camera under its name through the call the app uses (if not, the window would say "Not complete" although the camera works); the status exchange with the new host build; how the tray icon looks; that one install survives restarts; Remove from Settings > Apps > Installed apps.
- **Step 8, docs, rules and hand-off: done on 2026-12-16, both reviews included. Approved by the user on 2026-12-16.**
  - `README.md` rewritten for 1.1: what the icons, the panel and the VM window show (in words), requirements (the panel needs the .NET 11 runtime and the Windows App Runtime 2.7; everything else works without them), build with `scripts\build-panel.cmd`, the new VM install (copy one file, double-click, Install), update, uninstall, troubleshooting, the three logs, and a "Security notes" section. Its status line says plainly that the user interface has been tested on the host only.
  - `CLAUDE.md`: how the five parts fit; the C# / package exception for the host panel only; the one-install rule and the "VM is untrusted input" rule as hard constraints; the new layout table; the panel build; a dependency table with an update check for each of the four dependencies; new sections "Rules for the VM app" and "Rules for the host program's control parts"; the testing section (what can be run on the host without installing anything, and never to install the camera or raise a UAC prompt on the host).
  - `docs/PLAN.md`: a short "User interface round (version 1.1)" section with a status table, and what changed against the first round's design.
  - `.gitignore`: `*.nv12` (the test picture `source-test.exe` writes into the folder it is run from).
  - **Hand-off folder `E:\Projects\Camera Tunnel\`:** now holds `cameratunnel-guest.exe` (the same file as the build, checked by hash), `status-test.exe` and `READ ME.txt` (install steps for the VM, what the window should show, what to try, which logs to send). The first round's five files were moved into `old-1.0\` there, not deleted, in case the user wants to go back. **The file will be replaced once more if step 9 changes the VM app.**
  - Dependencies checked on 2026-12-16: no update pending for the Build Tools, the .NET 11 SDK or the two NuGet packages. Seen on the way and not part of this project: the .NET 8 SDK on this PC (8.0.319) has an update waiting (8.0.428).
  - Code review (`/code-review medium`) of the changed documents against the code found two problems, both fixed: this Status section had not been brought up to date with step 8 while `PLAN.md` already said "done"; and the README claimed the installer writes to three places "and nothing else", which left out the delete-at-restart entry for a file in use and the `CameraTunnel.untrusted-...` folder that is left behind.
  - Security review of the documents (every security statement checked against the code; personal details; unsafe instructions): no high findings and no personal details. Two medium and twelve low, all overstatements or omissions in the wording, all corrected:
    - README: any program in any VM on the PC can ask for the picture directly, past the VM's own camera privacy setting (it said only "any VM"); the full list of what the installer does with administrator rights (it stops the camera services for a moment, adds the camera for all accounts, the logs are readable by every account in the VM); when a notification is not shown (within 10 seconds of the last request, in Do not disturb), so the icon is the thing to rely on; what host uninstall leaves behind (the log folder with any self-test pictures); the one package outside the lock file; where to get the runtimes and to check the signature.
    - CLAUDE.md: the time-limit rule holds for the status listener, not for the video server; the host log does hold profile paths after `--install` and `--selftest`; Open log goes through the shell; the status question is answered whatever its version; the `--from-window` test command is only safe from a shell that is not elevated; pipe test commands act on the user's real settings; the runtime must be at least the package version.
    - **Code points it raised, left for step 9 (this step changed no code):** the video server has no time limit on its sends and its first read, so a VM that stops reading keeps the camera open (icon green) until a new connection, pause or quit; a tray icon started by hand with "Run as administrator" still signals the quit event; the host log records profile paths.
- **Step 9, review increment: done on 2026-12-17, both reviews included. Approved by the user on 2026-12-17.** Not installed anywhere.
  - Decided by the user on 2026-12-17: the maximum code review is run once, after the security findings are fixed; the state stays Live for 10 seconds after every stream.
  - **Final security review (two parts: host side with the shared code; VM side). Nothing found that lets the VM or another account corrupt memory or gain rights. Every finding is fixed:**
    - Host: the log is kept near 2 MB (`common/log`), and every line a VM can cause without the camera opening is rate-limited (`LogLimiter`). The state stays Live for 10 seconds after every stream, marked `recent`; the VM is told Ready at once. The stop event is used only if this copy made it. The control pipe has an integrity label and is created again every 5 seconds if its name was taken. Only the five advertised sizes at 30 fps are accepted (`kVideoSizes`, `kVideoFps` in `common/protocol.h`). The video server has time limits (2 seconds for the request, 5 for a send) and its accept thread owns the listening socket. The panel checks which program serves the pipe (`HostProgram.Serves`). Paths in `host.log` are written as `%LOCALAPPDATA%\...` (`PathForLog`), names as UTF-8 (`Utf8`). A second start of the panel lets only another panel take the foreground.
    - VM: a log folder is kept only if it is as the installer makes it (`IsAdministratorsFolder` in `common/admin_folder`); any other, version 1.0's included, is moved aside. The camera DLL makes the same check before it logs. `MediaStream::StartLocked` refuses a size outside the five. "Is this the installed copy" is decided by file identity (`SameFile`). A copy with rights above the desktop's takes COM's strong unmarshalling policy before it asks Explorer for anything (`PrepareDesktopStarts`).
  - **Maximum code review** (`/code-review max` over `common host guest tools scripts CMakeLists.txt`): it took about two hours (8 reading agents, 16 checking agents, 43 candidates, none refuted), not the 15 to 30 minutes estimated. It reported 15 findings and a list of smaller ones. Fixed:
    1. The log-folder check trusted the owner and the "protected" flag only. It now reads the access list: nobody but SYSTEM, Administrators and LOCAL SERVICE may change anything. LOCAL SERVICE no longer has the right to delete or rename the folder itself.
    2. A window started with "Run as administrator" started the installer by path with no prompt and nothing holding the file. It now holds its own file open across that start.
    3. The camera was opened before the status heard of it. A request given up while the camera opened showed nothing, and "Paused. The camera is off." could be shown while a camera driver that had stopped answering held the camera. The video server now reports every step (`CameraOpening`, `StreamStarted` as soon as the camera is open, `StreamEnded` only once it is closed, `CameraProblem` or `CameraNotOpened`); paused with the camera not closed shows as Live with "Pausing. The camera has not closed yet."; a failed opening while paused or replaced raises no notification.
    4. The first update over version 1.0 could fail with "the log folder could not be prepared", because the camera service still held its log. Install and Remove now try again for a few seconds after the services are stopped, and the message says to close camera apps.
    5. The host program run from an administrator prompt, an icon that vanished when Explorer restarted, and "has administrator rights" being true for everything where User Account Control is off (three findings). One new test, `RunsAboveDesktop()` in `common/desktop_rights`: does this process have rights Explorer has not. **The host program no longer runs that way at all** (a message box, exit code 5, before the log is opened); the VM's tray icon started that way ends at once; where User Account Control is off both run as usual.
    6. The panel's check of the pipe's server could be passed by a sandboxed copy of the real host program: the server must now run at the panel's integrity level or above. The structure the file comparison read was 4 bytes too long, so it compared the wrong fields; corrected.
    7. `--install` wrote the sign-in entry again after the user had switched it off in the panel. The choice is now saved (`StartAtSignIn` in `HKCU\Software\CameraTunnel`) and an install respects it.
    8. Results of switching a socket between blocking and non-blocking were ignored; both are checked, and a connection that cannot be set up is dropped.
    9. Starting the installed copy closed the open window of a newer copy. Only a newer version takes over now; otherwise the open window comes to the front.
    10. After Remove from the installed copy the advice said "Press Install" beside a disabled button; it now says to start the program again from where it was saved.
    11. Two processes writing one log (the two camera services both load the DLL) blocked each other's move to `.old`. The logger now opens the file for each line and holds nothing.
    12. `status-test.exe stall` said PASS whatever had ended the connection. It now asks the status port all the way through and says PASS only if the stream ended at the time limit, NOT SHOWN if something else ended it.
    - From the smaller ones: Remove tries each registry entry even if one fails; the wait for Windows to drop the camera from its list is longer; "Details are in setup.log" only where there is a log; "Installed apps" shows the size of both files; a disabled button no longer keeps the keyboard; the tray icon says "not completely installed" for a partial install; `--uninstall` copes with a missing folder; the panel catches one more error and rounds the frame rate the usual way; the camera DLL's receiver is stopped by a flag before its socket is closed; a failed camera attempt no longer cuts the 10-second Live hold short; the test tool prints names as UTF-8.
  - **Second security read, of the fixes themselves:** no high finding. Its ten points are covered by the list above (access list, integrity level, frame rate, log sharing, receiver, video server details), except the three under "Left as they are".
  - **A short independent read of all these fixes** (one reader, about ten minutes) found six more points, all dealt with:
    1. `RunsAboveDesktop()` answered "no" for an administrator's account working on a standard user's desktop, where Explorer cannot be read. It now goes by the account: a full-rights token is above the desktop; a process with administrator rights in an account other than the signed-in one is above it; in the signed-in account it is compared with Explorer. The VM window also holds its own file open whenever it has administrator rights at all, and the host program now loads Windows DLLs from the system folder only (`/DEPENDENTLOADFLAG:0x800`), like the VM app.
    2. The camera DLL checked its log folder once while the logger opens the file by path for every line. The DLL now keeps the checked folder open for as long as it is loaded, so the folder cannot be renamed or deleted and another put in its place, and the logger never writes through a link (a reparse point, or a file with a second name).
    3. "Details are in setup.log" could be shown after a Remove that had written no log. It is shown only if the folder is the installer's and the file is there.
    4. `status-test.exe stall` said NOT SHOWN in the one case it exists to catch: the connection gone but the host program still saying it sends. That is FAIL now.
    5. Two processes moving a full log aside at the same moment could lose the older half. The file is now renamed through the open file itself, so the second process finds a new, small file and moves nothing.
    6. The self-test did not really test that a camera opened just after a pause raises no notification. It does now, on a fresh state, with the opposite case beside it.
  - **Left as they are, with the reason:**
    - A standard user can make Install fail by creating the log folder first and holding a file in it open (the folder then cannot be moved aside). It fails safely and says so; the fix would be to delete through a folder that is not trusted.
    - The panel lets any process with the panel's name take the foreground on a second start (by name, not by file): a focus nuisance at most.
    - A panel that is not beside the running host program shows "Not running". Intended: a panel talks only to its own host program.
    - A VM can still add two log lines per camera opening (stream started, stream ended). An opening takes about half a second and the log stays near 2 MB; the rule in `CLAUDE.md` now says exactly this.
    - Dependent services are stopped by the names Windows lists for the two camera services, not by fixed names: they are whatever depends on those services.
    - A few sentences shown by the VM window and the host tray live beside the code that shows them, not in `guest/app/text.cpp`.
    - An older file offers "Reinstall" over a newer installed version: allowed on purpose (going back a version).
  - **Added beyond the mockup, to tell the user:** the green "Just used" state for 10 seconds after a stream ("The VM used the camera a moment ago."); "Pausing. The camera has not closed yet." while a pause has not closed the camera; the host program's refusal to run with administrator rights; the VM tray text "the camera is not completely installed".
  - **Checked on the host, all passing on the final build:** builds with no warnings (C++ and panel); status self-test 43 checks (the status over time included); status listener 19; control pipe 41; tray 12; panel main and tray sections with no failures (the Esc checks of the focus section were skipped: the panel could not keep the focus during the run); host install, update and uninstall 40, the sign-in choice across an install included, after which the old build was put back by its own `--install`; VM app 35; `guest-app-test` wording 49, install and remove against scratch folders 36, embedded DLL, own file 8, same file, strict start through Explorer, the state read under the strong policy; the folder check against 14 real folders, agreeing each time with an independent reading of their access lists in PowerShell; log rotation 13 cases, two programs writing at once among them (86 lines, none lost), and a log file that is a hard link left untouched; host self-test at all five sizes at 29.1 to 29.2 fps, an unlisted size refused; the camera DLL's placeholder path at 30 fps.
  - **Not checkable on the host, for the user in the VM after installing both sides** (steps are in `READ ME.txt` in the hand-off folder): everything with administrator rights (Install over 1.0 with the log folder moved aside, Remove, the tray icon started through Explorer afterwards); `status-test.exe`, `status-test.exe all` and `status-test.exe stall` (the last one shows that the host cuts off a VM that stops reading); the icons, the 10-second "just used" state and the notifications on the real taskbar; one install surviving restarts. Also never run on the host: anything above the desktop (the host program's refusal, the VM window started with "Run as administrator"; `guest-app-test.exe state` prints what `RunsAboveDesktop()` answers), and the camera DLL holding its log folder open as LOCAL SERVICE (after an Install `guest.log` must get new lines, and a later Install or Remove must still work, because the installer stops the camera services first).
  - **Hand-off folder `E:\Projects\Camera Tunnel\`:** `cameratunnel-guest.exe` and `status-test.exe` replaced with the final build, `READ ME.txt` rewritten (the `stall` check, the renamed 1.0 log folder).
  - Happened on the way: checking for updates with `winget upgrade --id ... --exact` installed the pending Build Tools update (18.13.1 to 18.13.2) without the user being asked. The documented check is now `winget list ... --upgrade-available`, which only looks. Everything was rebuilt with the new tools.
- **Next piece, asked for by the user on 2026-12-17: installing the host by double-click.** The host program had to be installed from a command line and has no Start menu entry, so after Quit it could only be started from a hidden folder. The user chose the "double-click window" over a Start menu entry alone and over a single packed setup file: `cameratunnel-host.exe` started outside its installed place opens a setup window like the VM's (Install, Reinstall or Update, Remove, a button that starts or opens the installed program, the sign-in checkbox; no administrator approval), and Install also adds a Start menu entry and an "Installed apps" entry. The host stays a folder (program file plus `panel`).
  - **Mockup: added to [mockups/ui.html](mockups/ui.html) on 2026-12-17 (three new boxes under Host PC and a "Proposed" list), artifact updated. Signed off by the user on 2026-12-17 ("yes"). No code written yet.**
  - **Also asked for on 2026-12-17: blue for the ready state** ("let's add a color banner to the ready state, how about blue?"). First read wrongly as a blue advice line in the windows; the user pointed at the Icon design section: ready was the only icon state without a colour. In the mockup now: the ready tray icons, host and VM, have a blue dot where the others have green, amber or red; the panel's Ready badge and the status line of the two right-click menus use the same blue; the outline with no dot stays as the program's own icon (Start menu, Installed apps, a title bar while nothing is installed or running). This changes the 2026-12-16 decision "no dot = ready". The blue advice lines were taken out again. **Signed off by the user on 2026-12-17 ("yes, signed off"). No code written yet.**
  - **Open question from the user (2026-12-17): does the host work on a new PC with nothing else installed?** The host program does (it uses only parts of Windows, plus VMware Workstation's VMCI and a camera, which such a PC has anyway). The panel does not: it needs the .NET 11 runtime and the Windows App Runtime 2.7. The user chose ("1") that the setup window says so, over bundling the runtimes (bigger, and only patched when rebuilt) and over documenting it only. In the mockup now (switch "Panel runtimes" above the host's setup window): a fourth line "Panel" ("Ready", or what is missing), an amber line saying what works without the panel, a "Get the runtimes" button that opens Microsoft's download pages, and while they are missing a left click on the icon opens the menu and "Open Camera Tunnel" is greyed. The user then found "On this PC" unclear (2026-12-17): the window's first line is now labelled "Installation" and its heading reads "Camera Tunnel host program" (it was "Camera Tunnel on this PC"); the mockup's own switch is labelled "Camera Tunnel is". Asked what Install shows when the runtimes are missing, the mockup got the two moments it lacked: "Being installed" (first line "Installing…", buttons off for a few seconds) and "Just installed" (a green line saying it is installed and running and where its icon is). Install asks nothing on the way; the Panel line and the amber line are on screen before, during and after. The user then asked for a dialog behind the button ("don't we need a new modal for the get runtimes conversations"): "Get the runtimes…" now opens a small dialog, "Runtimes for the panel", that lists the two runtimes with "Installed" or "Missing", has one "Open Microsoft's page" button per missing runtime with a line saying which download to pick (the panel needs the plain .NET Runtime, `Microsoft.NETCore.App` 11, x64: not the SDK, the Desktop Runtime or the ASP.NET Core Runtime; checked in the panel's `runtimeconfig.json`), follows by itself as they get installed, and has Close. The mockup's runtime switch has four positions (installed, both missing, either one missing). **Signed off by the user on 2026-12-17 ("yes, signed off, start the code"). The whole host setup round is now signed off in the mockup: setup window, Start menu entry, Installed apps entry, blue ready dot, missing-runtimes state, "Get the runtimes" dialog. No code written yet.**
  - **Increments for this round** (each ends with `/code-review medium` and `/security-review`, a report and a stop for the user's approval; a review increment ends the round, and its maximum code review takes about two hours, so say that before starting it):
    1. **Blue for ready.** `scripts/make-icons.ps1` draws a blue dot on the four ready icons (host and VM, dark and light taskbar); `app.ico` stays the plain outline. The panel's Ready badge turns blue. Check what the two right-click menus really show for their status line (they are standard Windows menus). The VM app embeds its icons, so the VM needs the new file and a Reinstall.
    2. **Host start modes and install extras.** A start with no switch: outside the installed place it opens the setup window; the installed copy runs the program if it is not running and opens the panel either way. The sign-in entry gets a switch for the quiet start, and an existing entry without it is rewritten on install. A switch to run a copy in place, for the tests that start the build folder's copy today. Install adds the Start menu entry and the "Installed apps" entry (per user, with a quoted uninstall command); Remove deletes both.
    3. **Setup window and runtimes dialog.** Native window in `cameratunnel-host.exe` (no packages), following the mockup: four status lines, advice lines, Install / Reinstall / Update, Remove, Open or Start, the sign-in checkbox, the "Installing…" and "Installed" moments, "Get the runtimes…" and its dialog. Tray: with a runtime missing a left click opens the menu and "Open Camera Tunnel" is greyed.
    4. **Docs and hand-off**, then the review increment.
  - **To settle while planning the code:** how the two runtimes are detected from C++ without loading them (look it up, do not rely on memory); opening Microsoft's two fixed addresses in the browser is a second exception to "nothing goes through the shell" and needs its rule in `CLAUDE.md`; the host program still must not run above the desktop, setup window included; all wording comes from the mockup.
  - To settle in the plan before the code: what a start with no switch does in each place (setup window outside the installed place; run and open the panel from the Start menu), the quiet start at sign-in (the sign-in entry gets a switch), how the build folder's copy is run for tests, and what Remove deletes.
  - **Plan for the code: written and approved by the user on 2026-12-17.** What it settles:
    - **Version 1.2.0** for both sides (user's choice). An installed 1.1.0 then shows as "Installed (an older version)" with Update, on the host and in the VM; the wire format does not change, so the two keep working together meanwhile.
    - **Start modes of `cameratunnel-host.exe`.** No switch, not the installed file: the setup window. No switch, the installed file (Start menu): starts the program if it is not running, opens the panel, ends; the setup window instead if the panel cannot open. `--run` (new): runs the program, which is what no switch does today; used by the sign-in entry, by Install, by the Start buttons and by every test of the build folder's copy. `--setup` (new): the setup window wherever the file is, with `--demo <state>` for pictures. `--runtimes` (new): only the runtimes dialog. `--pretend-runtimes ok|missing|net|war` (new, for tests): can only hide the panel. "Is this the installed file" is decided by file identity. No new control pipe command: the Start menu copy starts the panel itself.
    - **Install** also writes the sign-in entry as `"<exe>" --run` (an old-form entry is rewritten), a Start menu shortcut in the user's Programs folder, and a per-user "Installed apps" entry with a quoted uninstall command (`--uninstall --from-apps`). **Remove** deletes all of them, the files and the saved settings; the log folder stays. A program cannot delete its own running file and delete-at-restart needs administrator rights, so when the installed copy removes itself its one file is moved into the log folder as `cameratunnel-host.removed.exe`, and the next Install deletes it by name.
    - **After Uninstall from Windows Settings** one small message says "Camera Tunnel was removed." or what could not be removed (user's choice).
    - **Runtime check** (looks, loads nothing): .NET by the same search as .NET's own launcher (`DOTNET_ROOT`, then `InstallLocation` under `HKLM\SOFTWARE\dotnet\Setup\InstalledVersions\x64` in the 32-bit registry view, then `%ProgramFiles%\dotnet`; a folder `shared\Microsoft.NETCore.App\11.x.y`); the Windows App Runtime by `GetPackagesByPackageFamily` for `Microsoft.WindowsAppRuntime.2_8wekyb3d8bbwe`, x64, at or above 2.7.2.0 (in version 2 the family name carries the major number only; seen on this PC). To be confirmed against Microsoft's documents before it is coded. It errs towards "present": a wrong "missing" would lock the user out of the panel.
    - **Tray menu:** while a runtime is missing, a line "Get the runtimes…" under the greyed "Open Camera Tunnel" (user's choice; an addition to the mockup).
    - **Icons:** the ready icons get the blue dot, and a fifth state, "plain", keeps the outline with no dot for title bars. 20 tray icons instead of 16.
    - **Shared look:** the palette, fonts, dots and buttons of the VM window move into `common/window_kit`, used by both windows; the VM window must come out pixel-identical.
    - **Increments:** 1. blue for ready, version 1.2.0, and the mockup additions for the user to sign off (the menu line, the message after Uninstall, the Panel line with no `panel` folder, advice wording for the installed copy and for failures); 2. start modes and install extras; 3. setup window, runtimes dialog, tray changes; 4. docs and hand-off (the VM file is handed over once, here); 5. review increment.
    - **Commit and push after every increment** (asked for by the user on 2026-12-17 when approving the plan): one commit per increment, after its checks and reviews.
- **Host setup round, increment 1 (blue for ready, version 1.2.0, mockup additions): done on 2026-12-17, both reviews included. Waiting for the user's approval, and for their sign-off of the mockup additions.** Nothing is installed: the host runs 1.1.0 and so does the VM.
  - Icons: `scripts/make-icons.ps1` draws a blue dot (`#2b88f0`) on the ready icons and a fifth state, "plain" (the outline with no dot), for a title bar with no state to show. 20 tray icons; only the four ready icons changed, the other twelve came out byte for byte as before. `app.ico` is unchanged.
  - VM app: `Tone` has `Blue`. Tray icon and title bar are blue when ready and plain while "Checking…"; the icon numbers are plain 10/11, live, paused, problem, ready 18/19 (`guest/app/resource.h`), tied to `Tone` by `static_assert` in `guest/app/window.cpp`.
  - Host: the tray's ready icon is the redrawn file; no code change. The panel's Ready badge is blue (`PaintBadge`).
  - Version 1.2.0 in `common/version.h`, the top-level `CMakeLists.txt` and the panel's project file.
  - **Not done, and why: the dot on the right-click menus' status line.** Tried as a menu item picture. Windows greys any picture on a menu line that cannot be clicked, so the dot was grey in every state (seen in a picture of the real menu). Taken out again; the menus are as they were. The alternative is a line that looks like a command (black text, highlights under the mouse, does nothing): the user's call. The mockup now shows the menus without the dot and says why.
  - **Mockup additions, for the user's sign-off** (first section below the icons on the page; artifact updated): the tray menu's "Get the runtimes…" line; the message after Uninstall from Installed apps; a file without its `panel` folder ("Not with this file" / "Not installed", with its own amber line and no runtimes button); the window opened by the installed copy itself, and after Remove in it; what the advice line says after a button (seven results). The mockup's version numbers now read 1.2.0.
  - Checked on the host, all passing: the whole build and the panel build with no warnings; pictures of all 20 icons at 16 and 32 pixels on dark and light; `guest-app-test.exe text` (two new checks: plain icon before the first look, tone numbers), `setup`, `embedded`; the VM window's pictures in four demo states (plain, blue, green and red title icons, "version 1.2.0"); the VM app's window and tray test; status self-test; camera DLL placeholder path at 30 fps; tray test (12), control pipe test, panel test (main section) with a picture of the blue badge. The tests stopped and restarted the installed host program; the log showed no VM stream at the time.
  - Dependencies looked at beforehand: no update pending for the Build Tools, the .NET 11 SDK, the Windows App Runtime (2.7.2 is the current stable on Microsoft's page) or the two packages.
  - Code review (`/code-review medium`): one point, that the four new icon files must be in the commit, or a fresh clone does not build. They are.
  - Security review: no finding. It checked every use of a tone as an array index or icon number, the version comparisons the new number touches (none is a security decision; the wire versions are unchanged), the badge and the mockup's script. Two of its notes acted on: the compile-time checks above, and the mockup's address check (`hasOwnProperty`).
  - **For the VM later (increment 4 hands the file over once):** the VM app's icons are inside its file, so the blue dot arrives there with the new `cameratunnel-guest.exe` and Update.
- **Working rule from the user (2026-12-16): stop at the end of each increment, report, and wait for their approval before starting the next.** Steps 2, 3 and 4 were done in one run before this rule was given. The user approved step 5 and asked for step 6, then approved step 6 and asked for step 7, then approved step 7 and asked for step 8, then approved step 8 and asked for step 9, on 2026-12-16. Step 9 was finished on 2026-12-17 and approved by the user the same day.
- **Running on the host: version 1.1.0, installed on 2026-12-17 at the user's request** (`cameratunnel-host.exe --install` from the build folder; the log showed no VM session beforehand). The installed program file is the same as the build, the panel's 35 files are beside it, the sign-in entry is in place, and the program answers on the control pipe: ready, not paused, camera `Camera (NVIDIA Broadcast)`, notifications and start at sign-in on. **The VM still has version 1.0's camera**: it goes on working with the new host program, and the VM-side checks of steps 3 to 9 start once the user has installed the VM app.
- **VM app installed by the user on 2026-12-17; first result: the camera works in the Camera app and in Google Meet (user report).** `host.log` shows two clean streams, 1920x1080 for about 6 seconds (158 of 159 captured frames sent) and 640x360 scaled from 1920x1080 for about 10 seconds (277 of 278), each announced once, each ending with the camera closed, and no warnings. Still open in the VM: the tray icon's states, pause and resume, the three `status-test.exe` checks, a VM restart, Remove.
- **First fault found in the VM (2026-12-17): the window said "Not complete" for a camera that worked.** Cause: Windows lists the camera as `NVIDIA Broadcast (Host) (Windows Virtual Camera)`, and the VM app compared the name exactly (the risk noted under step 7). `guest-app-test.exe state`, extended to print what the VM app compares and the camera names Windows returns, showed it: class registered, DLL present at 1.1.0, one camera in the list under the longer name, status channel answering ("Host program: Running").
  - Fix: `IsCameraName` in `guest/app/state` accepts the name alone or followed by one note in brackets; `CameraListed` uses it. Built with no warnings; wording test (two new checks), install test against scratch folders and the embedded-DLL check pass on the host.
  - The exact comparison had also switched off two things in the installer without anyone noticing: Remove never saw the camera in the list, and a failed update never added the old camera back. Both work as designed now, and neither has run in the VM yet.
  - Code review (`/code-review medium`): four points. Acted on: the name rule made stricter (one bracketed note up to the end, not "a space and anything"); Remove now goes by Windows' answer when Windows says the camera is removed, so that a list that follows late cannot make Remove fail. Left: a Windows in another language might put its note elsewhere (the window would again say "Not complete"; nothing else depends on it); the re-adding of a camera after a failed update is untested.
  - Security review: no high or medium finding, no out-of-bounds access in the new code. Its note that another program could keep Remove from finishing by listing a camera of the same name is closed by the same change (Windows' answer decides).
  - Hand-off folder: `cameratunnel-guest.exe` replaced (same version number, 1.1.0), `guest-app-test.exe` added. **Confirmed by the user on 2026-12-17: after Reinstall with the new file the window shows "Installed".**
- Also seen on 2026-12-17: a stream of 108 seconds to the VM sent 3,135 of 3,136 captured frames, about 29 fps; the user quit the host program from its tray menu (a clean stop in `host.log`) and it was started again from the installed folder.
- **Waiting on the user, no hurry:** check after the next ordinary VM restart whether "NVIDIA Broadcast (Host)" is still in the camera list. The version installed now uses the same permanent registration, so this settles the camera half of the one-install requirement before anything is built.
- **Committed and pushed on 2026-12-17, at the user's request, in five commits by component on `main`:** shared code; host program; host panel; VM app, camera and test tools; documents. The commits before the fourth do not build on their own, because the top-level `CMakeLists.txt` comes with the fourth.
