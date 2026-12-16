# Camera Tunnel

Use the host's NVIDIA Broadcast camera inside a VMware Workstation Windows 11 VM, without network streaming.

NVIDIA Broadcast needs an NVIDIA GPU, which a VMware guest doesn't have, and VMware Workstation only passes USB cameras through to guests. Camera Tunnel carries the processed picture across: apps in the VM see an ordinary webcam named **NVIDIA Broadcast (Host)**.

**Status:** working with the Windows Camera app in the VM. Teams and Google Meet failed at first because the host refused the smaller sizes they ask for; that is fixed on the host and not yet confirmed in those apps. See [docs/PLAN.md](docs/PLAN.md) for the design and current state.

## How it works

```
Host                                              Windows 11 VM
Camera (NVIDIA Broadcast)                         Browser, Camera app, ...
        |                                                  ^
cameratunnel-host.exe  ==== VMCI socket ====>  cameratunnel-guest.dll
(capture, convert to NV12)   (raw frames)      (virtual camera "NVIDIA Broadcast (Host)")
```

- The host program reads the Broadcast camera and sends uncompressed frames over VMware's VMCI channel. That channel links host and guest directly: no IP network and no video encoding.
- The guest component is a Windows 11 virtual camera that plays those frames.
- The host opens the camera only while something in the VM is using it, so Broadcast idles the rest of the time.
- If the host program isn't running, the camera in the VM shows a dark grey picture and reconnects by itself once the host is back.

## Requirements

- Host: Windows 11, VMware Workstation, NVIDIA Broadcast.
- Guest: Windows 11 (build 22000 or later) with VMware Tools installed.
- The physical webcam must stay connected to the host, not passed through to the VM, or Broadcast has no input.
- Building: Visual Studio 2026 Build Tools with the C++ workload, kept up to date (`winget upgrade --id Microsoft.VisualStudio.BuildTools --exact`).

## Build

CMake ships with the Build Tools but is not on PATH; use a "Developer PowerShell for VS" prompt, or call it by its full path.

```
cmake --preset msvc
cmake --build --preset release
```

Everything lands in `build\bin\Release\`. The binaries link the C runtime statically, so the VM needs nothing else installed.

## Install

**Host** (no administrator rights needed):

```
build\bin\Release\cameratunnel-host.exe --install
```

This copies the program to `%LOCALAPPDATA%\Programs\Camera Tunnel\`, sets it to start hidden at logon (it appears as "Camera Tunnel Host" under Startup apps in Task Manager) and starts it.

**VM:**

1. Copy these four files into the VM, in one folder: `cameratunnel-guest.dll`, `cameratunnel-guest-setup.exe` (both from `build\bin\Release\`), `install-guest.cmd` and `uninstall-guest.cmd` (both from `scripts\`).
2. Right-click `install-guest.cmd` and choose **Run as administrator**.
3. Pick **NVIDIA Broadcast (Host)** as the camera in any app.

The camera stays installed across VM reboots. Nothing has to run at logon in the VM.

## Update

- Host: rebuild, then run `cameratunnel-host.exe --install` again. It stops the running copy, replaces it and restarts it.
- VM: close apps that use the camera, copy the new files in and run `install-guest.cmd` again.

## Uninstall

- Host: `cameratunnel-host.exe --uninstall` (run it from the build folder so it can delete the installed copy).
- VM: right-click `uninstall-guest.cmd` and choose **Run as administrator**.

## Troubleshooting

| Symptom in the VM | Likely cause | What to do |
|---|---|---|
| Dark grey picture | The host program isn't running, or it can't open the camera | Check that `cameratunnel-host.exe` is running on the host and that NVIDIA Broadcast is open; read the host log |
| Camera not listed | The install didn't finish, or camera access is off | Run `install-guest.cmd` again as administrator; check Settings > Privacy & security > Camera |
| Picture freezes, then goes grey | The host stopped sending | Read the host log; the camera reconnects once a second |
| `install-guest.cmd` says copying failed | An app still has the camera open | Close it and run the script again |

Logs:

- Host: `%LOCALAPPDATA%\CameraTunnel\host.log`
- VM: `C:\ProgramData\CameraTunnel\guest.log`

Host program options: `--console` (show the log in a window), `--selftest [WxH]` (capture for 3 seconds, report the frame rate and save a frame of that size next to the log; default 1920x1080), `--stop`, `--camera "name"` (use another DirectShow camera).

If VMware ever asks to connect the physical webcam to the VM, decline: the camera has to stay with the host.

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
