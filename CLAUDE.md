# Camera Tunnel

Makes the host's NVIDIA Broadcast camera usable inside a VMware Workstation Windows 11 VM. NVIDIA Broadcast needs the host's GPU, and VMware only passes USB cameras to guests, so the processed camera never reaches the VM on its own.

Full design and step list: [docs/PLAN.md](docs/PLAN.md). Update its Status section when a step finishes.

## How it works

- **Host program** (`cameratunnel-host.exe`): captures `Camera (NVIDIA Broadcast)` through DirectShow, converts BGRA to NV12 and sends raw frames over a VMCI stream socket.
- **Guest camera** (`cameratunnel-guest.dll`): a Media Foundation custom media source, registered with `MFCreateVirtualCamera`, that receives the frames and appears in the VM as the camera "NVIDIA Broadcast (Host)".
- **Guest setup** (`cameratunnel-guest-setup.exe`): installs and removes that virtual camera.
- Wire format: [common/protocol.h](common/protocol.h). Guest connects to host CID 2, port 47000.

## Hard constraints

- **No network streaming.** No IP sockets, RTSP, NDI, OBS or video encoding. The user chose VMCI specifically to avoid these. Frames travel uncompressed.
- Camera only. No microphone.
- C++20, MSVC, x64, static CRT (`/MT`), Windows SDK only (WRL for COM). No NuGet or third-party packages.
- Guest binaries must run in the VM with nothing else installed.
- **The repo is public** (`github.com/RAiN98221/Camera-Tunnel`). Keep personal details out of every committed file and commit message: no user-profile paths (write `%LOCALAPPDATA%`, `%USERPROFILE%` or "the project folder"), no VM name or `.vmx` path, no account names, no email addresses. Commits use the GitHub noreply address set in this repo's git config; do not change it.

## Layout

| Path | Purpose | State |
|---|---|---|
| `common/protocol.h` | Wire format shared by both sides | written |
| `common/vmci_socket.h/.cpp` | Wrapper over Winsock and `vmci_sockets.h` | works host to VM |
| `common/log.h/.cpp` | File logger used by both sides | works |
| `tools/vmci-spike/` | Throwaway transport test; guest side run by `scripts/run-spike-guest.cmd` | done: passed in the VM |
| `tools/source-test/` | Harness that loads the guest DLL directly and reads it with a Source Reader | works on the host (placeholder path only) |
| `host/` | `cameratunnel-host.exe`: `capture` (DirectShow), `convert` (scale to the requested size, BGRX to NV12), `server` (VMCI listener), `main` (options, self-test, install) | works with the VM; self-test passes at all five sizes |
| `guest/ids.h` | Camera class ID and name, shared by the DLL and setup | written |
| `guest/camera/` | `cameratunnel-guest.dll`: `dll` (COM entry points), `activator`, `media_source`, `media_stream`, `receiver` (VMCI client thread) | works in the VM with the Windows Camera app, Teams and Google Meet |
| `guest/setup/` | `cameratunnel-guest-setup.exe` (`install` / `uninstall`) | works |
| `scripts/` | `install-guest.cmd`, `uninstall-guest.cmd` (run as admin in the VM) | install works; uninstall not yet run |

New targets are added to the top-level [CMakeLists.txt](CMakeLists.txt) with `add_subdirectory` and link `cameratunnel-common`.

## Build

Needs Visual Studio 2026 Build Tools (winget id `Microsoft.VisualStudio.BuildTools`) with the C++ workload (MSVC, Windows 11 SDK, CMake). CMake is the copy bundled with the Build Tools; it is not on PATH, so call it by full path: `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`.

```
cmake --preset msvc
cmake --build --preset release
```

Binaries land in `build/bin/Release/`. Include `<winsock2.h>` before `<windows.h>` in any file that uses sockets.

## Dependencies: keep them current

The user wants dependencies kept up to date to avoid security vulnerabilities (stated 2026-12-15).

- Use the newest stable release of anything installed or referenced, not an older supported line. Check what is current before installing; do not rely on memory for version numbers.
- The only build dependency is the Build Tools. Before a build session, check for an update with `winget upgrade --id Microsoft.VisualStudio.BuildTools --exact` and tell the user if one is pending. Installing it needs their UAC approval.
- When the Build Tools move to a new major version, update the generator in [CMakePresets.json](CMakePresets.json).
- Runtime dependencies are parts of Windows and VMware (Media Foundation, DirectShow, VMCI drivers); they update with Windows Update, VMware Workstation and VMware Tools. Rebuild after a Build Tools update so the statically linked runtime in the binaries is current too.
- Keep the "no third-party packages" rule: every added package is one more thing to patch.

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
- A DLL in use by the camera service is locked. Run `uninstall-guest.cmd` (or stop the `FrameServer` service) before replacing it.

## Testing

Nothing can be tested end to end from the host alone. The guest half runs inside the VM, which Claude cannot operate.

- Hand files to the VM by putting them in `E:\Projects\Camera Tunnel\` on the host (the user chose this folder on 2026-12-16; do not use `F:\camera-tunnel\` any more). Drive E is shared folder E in the VM, but the user copies the folder into the VM by hand, so tell them when its contents change.
- The user runs anything inside the VM and reports the output. Give exact commands, and say when admin is needed.
- Guest DLL on the host: `build\bin\Release\source-test.exe [seconds] [typeIndex] [--allocator]`. The host cannot reach its own VMCI listener, so this only exercises the placeholder path.
- The guest DLL logs to `C:\ProgramData\CameraTunnel\guest.log` in the VM; ask the user for it when something fails there.
- Host side alone: `cameratunnel-host.exe --selftest [WxH]` captures for 3 s, logs the camera's size, fps, the gaps between frames and the time per frame, and saves `%LOCALAPPDATA%\CameraTunnel\selftest-WxH.bmp` (converted back from NV12, so it shows what the VM receives). Default size 1920x1080. After changing capture or conversion code, run it at every size the guest advertises, not just the default: apps in the VM ask for 1280x720 and 640x360. The log is `%LOCALAPPDATA%\CameraTunnel\host.log`.
- The host program is installed for the user at `%LOCALAPPDATA%\Programs\Camera Tunnel\cameratunnel-host.exe` and starts at logon through the HKCU Run entry "Camera Tunnel Host". After changing host code, rebuild and run `build\bin\Release\cameratunnel-host.exe --install`: it stops the running copy, replaces it and restarts it. `--uninstall` undoes it.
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
