# Camera Tunnel

Use the host's NVIDIA Broadcast camera inside a VMware Workstation Windows 11 VM, without network streaming.

NVIDIA Broadcast needs an NVIDIA GPU, which a VMware guest doesn't have, and VMware Workstation only passes USB cameras through to guests. Camera Tunnel carries the processed picture across: apps in the VM see an ordinary webcam named **NVIDIA Broadcast (Host)**.

**Status:** the camera itself works. It was tested in the VM with the Windows Camera app, Microsoft Teams and Google Meet. Version 1.1 added the user interface described below (tray icons, a panel on the host, an installer with a window for the VM); it is installed on both sides, and the camera works through it in the VM. Version 1.2 makes the host program install itself from a window, adds it to the Start menu and Installed apps, and says what the panel still needs on a new PC. It has been tested on the host; installing it on both sides is the next step. [docs/PLAN.md](docs/PLAN.md) and [docs/PLAN-UI.md](docs/PLAN-UI.md) hold the design and the current state.

## How it works

```
Host                                              Windows 11 VM
Camera (NVIDIA Broadcast)                         Browser, Camera app, ...
        |                                                  ^
cameratunnel-host.exe  ==== VMCI socket ====>  cameratunnel-guest.dll
(capture, convert to NV12)   (raw frames)      (virtual camera "NVIDIA Broadcast (Host)")
        ^
        |  tray icon, panel                    cameratunnel-guest.exe
                       <=== VMCI socket ====   (installer, window, tray icon:
                         (status question)      asks the host what it is doing)
```

- The host program reads the Broadcast camera and sends uncompressed frames over VMware's VMCI channel. That channel links host and guest directly: no IP network and no video encoding.
- The guest component is a Windows 11 virtual camera that plays those frames.
- The host opens the camera only while something in the VM is using it, so Broadcast idles the rest of the time.
- If the host program isn't running, the camera in the VM shows a dark grey picture and reconnects by itself once the host is back.
- The VM app asks the host for its state every two seconds over a second, tiny VMCI connection, so the VM can show whether the tunnel is working. It never touches the video connection.

## What you see

**On the host**, a camera-shaped icon next to the clock:

| Icon | Meaning |
|---|---|
| Blue dot | Ready: waiting for the VM to use the camera |
| Green dot | Live: sending the picture to the VM, or did until a moment ago |
| Amber dot and a slash | Paused: nothing is sent, the camera is closed |
| Red dot | The camera cannot be opened (for example NVIDIA Broadcast is closed) |

- Hover over the icon for the state in words.
- A left click opens a small panel: the state, the camera to use, **Start when I sign in**, **Notifications**, and the buttons **Pause** / **Resume** and **Open log**.
- A right click opens a menu: the state, **Open Camera Tunnel**, **Pause camera** / **Resume camera**, **Open log** and **Quit**. If the panel's runtimes are missing (see Requirements), **Open Camera Tunnel** is greyed, a line **Get the runtimes…** under it opens a dialog that installs what is missing, and a left click opens this menu.
- With notifications on, Windows tells you when the VM starts using the camera, when it asks for the camera while Camera Tunnel is paused, and when the camera cannot be opened. Each is shown once, not once per retry. A stream that restarts within 10 seconds of the VM's last request (for example right after Resume) is not announced again, and nothing is shown while Windows is in Do not disturb, so the tray icon is the indicator to rely on.

The dot stays green for 10 seconds after the VM stops using the camera, and the tooltip and the panel then say "the VM used the camera a moment ago" ("Just used"). The camera is already closed by then. It is kept green on purpose, so that a program in the VM cannot take a picture now and then in the gaps between two looks at the icon.

Pause is a privacy switch: the host closes the camera, and the VM gets the dark grey picture until you resume. It stays paused across restarts of the host program.

**The setup window** opens when you double-click `cameratunnel-host.exe` anywhere but in its installed folder. It shows whether Camera Tunnel is installed (and which version), whether the host program runs, what the camera stream is doing and whether the panel can run on this PC, with the buttons **Install** (or **Update**, **Reinstall**), **Remove**, **Open Camera Tunnel** (or **Start Camera Tunnel**) and **Get the runtimes…** when a runtime is missing, and the checkbox **Start when I sign in**.

**In the VM**, a screen-shaped icon with the same colours (red also means "the host program is not running" or "the camera is not installed"), and a window with three lines: whether the camera is installed in this VM, whether the host program answers, and what the stream is doing. The window has the buttons **Install** (or **Update**), **Remove** and **Open the Camera app**, and the checkbox **Show the tray icon when I sign in**.

## Requirements

- Host: Windows 11, VMware Workstation, NVIDIA Broadcast.
- Host, for the panel only: the .NET 11 runtime and the Windows App Runtime 2.7. Without them the camera works all the same, and the tray icon's right-click menu still offers Pause, Open log and Quit. The setup window and the tray menu say when one is missing, and **Get the runtimes…** opens a dialog that installs them: press **Install** and click Yes when Windows asks (once, for the .NET runtime; the Windows App Runtime is installed for your account and should not ask). It downloads what is missing from Microsoft (about 32 MB and 120 MB), checks Microsoft's signature before starting anything, and deletes the downloads afterwards. If that fails, for example without internet access, the dialog says why and offers Microsoft's pages instead: there pick the plain ".NET Runtime" installer for Windows x64 (not the SDK, the Desktop Runtime or the ASP.NET Core Runtime) and the newest 2.7 installer for x64 of the Windows App Runtime (at least 2.7.2). The panel works as soon as they are installed; nothing has to be reinstalled.
- Guest: Windows 11 (build 22000 or later) with VMware Tools installed. Nothing else: the VM app is a single file with no runtime to install.
- The physical webcam must stay connected to the host, not passed through to the VM, or Broadcast has no input.
- Building: Visual Studio 2026 Build Tools with the C++ workload, and the .NET 11 SDK for the panel. Keep both up to date (`winget upgrade --id Microsoft.VisualStudio.BuildTools --exact`, `winget upgrade --id Microsoft.DotNet.SDK.11 --exact`; both install the update if there is one).

## Build

CMake ships with the Build Tools but is not on PATH; use a "Developer PowerShell for VS" prompt, or call it by its full path.

```
cmake --preset msvc
cmake --build --preset release
scripts\build-panel.cmd
```

Everything lands in `build\bin\Release\`, the panel in its `panel\` subfolder. The C++ binaries link the C runtime statically. The panel's two NuGet packages are pinned to exact versions with a lock file, and the build fails if they would differ. One more package, `Microsoft.Windows.SDK.NET.Ref`, comes from nuget.org in the version the .NET SDK names and is not covered by the lock file.

## Install

**Host** (no administrator rights needed): double-click `build\bin\Release\cameratunnel-host.exe` and press **Install**. (A copy elsewhere works too, if its `panel` folder is beside it; without that folder Camera Tunnel is installed without the panel and the window says so. Update or Reinstall from such a copy removes a panel that is already installed; the window warns of that first.) From a prompt, `cameratunnel-host.exe --install` does the same.

This copies the program and the panel to `%LOCALAPPDATA%\Programs\Camera Tunnel\`, adds "Camera Tunnel" to the Start menu and to Settings > Apps > Installed apps, sets the program to start when you sign in (it appears as "Camera Tunnel Host" under Startup apps in Task Manager) and starts it. The Start menu entry opens the panel, and starts the program first if you had quit it; if the panel cannot run on this PC, it opens the setup window instead, which says why. Windows 11 puts a new tray icon in the overflow area (the small arrow next to the clock); drag it out to keep it visible.

**VM:**

1. Copy `build\bin\Release\cameratunnel-guest.exe` into the VM, for example to the Desktop. It cannot install from a shared or network folder.
2. Double-click it and press **Install**. Windows asks for administrator approval.
3. Pick **NVIDIA Broadcast (Host)** as the camera in any app.

One install is enough. The camera stays installed across VM restarts, and the tray icon starts by itself when you sign in. The camera does not depend on the tray icon: switching the icon off (with the checkbox, or under Settings > Apps > Startup) leaves the camera working. After installing you can delete the copy on the Desktop; the installed copy is in `C:\Program Files\Camera Tunnel\` and opens from the tray icon.

## Update

- Host: rebuild, double-click the new `cameratunnel-host.exe` and press **Update** (or **Reinstall**), or run it with `--install`. It stops the running copy, replaces it and restarts it. Close the panel first. If you switched "Start when I sign in" off, it stays off.
- VM: close apps that use the camera, copy the new `cameratunnel-guest.exe` in, start it and press **Update** (or **Reinstall**).

## Uninstall

- Host: remove "Camera Tunnel" under Settings > Apps > Installed apps, press **Remove** in the setup window, or run `cameratunnel-host.exe --uninstall`. Close the panel first. It also deletes the saved settings. It leaves `%LOCALAPPDATA%\CameraTunnel\` (the log and any self-test pictures, which are stills from the camera); delete that folder by hand. Removed from Installed apps (or from the setup window of the installed copy, `--setup`), the program cannot delete its own running file, so it moves it into that folder as `cameratunnel-host.removed.exe`; the next install deletes it.
- VM: open Camera Tunnel from the tray icon and press **Remove**, or remove "Camera Tunnel" under Settings > Apps > Installed apps. A file that is still in use is deleted at the next restart.

## Troubleshooting

| Symptom in the VM | Likely cause | What to do |
|---|---|---|
| Dark grey picture | The host program is paused, isn't running, or can't open the camera | Look at the host's tray icon: amber means paused (press Resume), red means the camera can't be opened (is NVIDIA Broadcast running?), no icon means the program isn't running |
| Camera not listed | The install didn't finish, or camera access is off | Open the VM app: it says what is missing. Check Settings > Privacy & security > Camera |
| Picture freezes, then goes grey | The host stopped sending | Read the host log; the camera reconnects once a second |
| Picture goes grey for a second after the VM was suspended or frozen | The host ends a stream that nobody has read for about 5 seconds, and closes the camera | Nothing: the camera reconnects by itself |
| Install says the files could not be put in place, or the log folder could not be prepared | An app still has the camera open | Close it and press Install again |
| VM app says "Host program: Not running" but the camera works | The host program is older than 1.1 and has no status channel | Update the host program |
| VM app says "A different version" | Host and VM are from different builds | Update the older side |
| The host panel does not open | The .NET runtime or the Windows App Runtime is missing or older than the panel | Press **Get the runtimes…** in the icon's right-click menu or the setup window, then **Install** (see Requirements); if it still says Missing, look for lines with `runtimes:` in the host log; meanwhile the menu has Pause, Open log and Quit |
| The Start menu entry opens the setup window, which says "Another copy is running" | A copy of `cameratunnel-host.exe` other than the installed one runs (started with `--run` from a download or build folder) | Quit it from its icon, then press **Start Camera Tunnel**, or press **Reinstall** |

Logs:

- Host: `%LOCALAPPDATA%\CameraTunnel\host.log` (**Open log** in the panel or the menu)
- VM camera: `C:\ProgramData\CameraTunnel\guest.log`
- VM install and remove: `C:\ProgramData\CameraTunnel\setup.log`

Each log is moved to a file of the same name ending in `.old` when it passes 1 MB, so a log and its `.old` together stay near 2 MB.

Host program options: `--run` (run the program from where it is, without installing; started with no option, the installed copy opens the panel and any other copy opens the setup window), `--setup` (the setup window, wherever the file is), `--runtimes` (only the dialog that installs the panel's runtimes), `--install`, `--uninstall`, `--stop`, `--console` (show the log in a window), `--selftest [WxH]` (capture for 3 seconds, report the frame rate and save a frame of that size next to the log; default 1920x1080; one of 1920x1080, 1280x720, 960x540, 640x480, 640x360), `--camera "name"` (run the program with another DirectShow camera for this run).

VM app options: `--install` and `--uninstall` do what the window's buttons do, `--tray` shows only the tray icon.

If VMware ever asks to connect the physical webcam to the VM, decline: the camera has to stay with the host.

## Security notes

- Nothing listens on the network, and the camera picture never goes over one. The host program connects to the internet in one case only: when you press **Install** in the runtimes dialog, it downloads the missing runtimes from two fixed Microsoft addresses over https. A downloaded file is started only if it carries a valid signature of Microsoft Corporation, and cannot be changed between that check and its start. The host program listens on two VMCI ports (47000 for video, 47001 for status), which only VMs on the same PC can reach. Any program in any VM on that PC, under any account, can ask for the camera or the status. It does not have to go through the virtual camera, so the VM's own camera privacy setting does not limit it. The host's tray icon (green dot) is what shows that the picture is being sent; pause the camera when that matters.
- What a VM can make the host do is limited to that. It gets one of five picture sizes at 30 frames a second and nothing else; a VM that asks for the stream and then stops reading it is cut off after about 5 seconds and the camera is closed; and whatever it sends, the host log stays near 2 MB.
- The host program's control channel (used by the panel) is a named pipe that only the signed-in user can open, and not that user's sandboxed (low-integrity) programs. The panel in turn checks that the program at the other end of the pipe is the host program beside it, and not a sandboxed copy of it, before it sends or believes anything.
- The host program does not run with "Run as administrator" or from an administrator prompt: it shows a message and ends, also for `--install` and `--uninstall`. It is installed per account and needs no more than that account's rights; with more, its log and the programs it starts would be a way for other programs to get them. (Where User Account Control is switched off there is nothing to tell apart, and it runs.)
- The VM app asks for administrator rights only for Install and Remove. With them it stops the Windows camera services for a moment (a camera in use in the VM is interrupted), puts its two files in `C:\Program Files\Camera Tunnel\`, keeps logs in `C:\ProgramData\CameraTunnel\` (readable by every account in the VM), adds the camera to Windows for all accounts, and writes the registry entries for the camera, the sign-in start (all accounts) and "Installed apps". A file that is still in use is marked for deletion at the next restart. A `C:\ProgramData\CameraTunnel` folder that is not as this installer makes it (made beforehand by someone other than an administrator, or left by version 1.0, whose folder any account could add to) is renamed to `CameraTunnel.untrusted-...` and left there, not used. It holds at most old logs and can be deleted by hand. Without administrator rights, the window only saves the tray-icon checkbox for your own account. The tray icon never runs with administrator rights: started that way it ends at once. The camera writes its log only into a folder that is as the installer made it, keeps that folder open while it is loaded so that it cannot be swapped, and never writes through a link.
- Both programs load Windows DLLs from the system folder only, also the DLLs those need in turn, so a DLL placed beside the file in a download folder is never loaded.
- What goes to the Windows shell is fixed: on the host, the log file (**Open log**, in the menu and the panel) and two Microsoft addresses (the runtimes dialog); in the VM, the Camera app's address (**Open the Camera app**), and, when the VM app runs with administrator rights, its own file started through Explorer so that the tray icon and the window run without them. Nothing read from a file, the registry or the other side is handed to it. Other programs are started by their full path.
- The binaries are not signed, so Windows shows "Unknown publisher" in the VM app's administrator prompt, and antivirus programs may flag them by guesswork. Do not allow or exclude a flagged file on trust: compare its SHA-256 (`Get-FileHash`) with a copy you built or got from the source first.

## Limits

- Camera only; no microphone.
- One VM connection at a time. A new connection replaces the previous one.
- NV12 at 30 fps, in 1920x1080, 1280x720, 960x540, 640x480 and 640x360.
- NVIDIA Broadcast always delivers the output resolution set in its own app, whatever size is requested. The host program scales that to the size the app in the VM asks for, and crops the sides for 640x480. Set Broadcast to 1920x1080 or higher for a sharp picture at every size.
- Windows guests only.

## Credits

The virtual camera follows the approach of [VCamSample](https://github.com/smourier/VCamSample) by Simon Mourier (MIT). The latest-frame-wins buffering idea comes from [hvcam](https://github.com/santleme/hvcam).

## License

MIT. See [LICENSE](LICENSE).
