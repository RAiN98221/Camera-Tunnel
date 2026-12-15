# Camera Tunnel: NVIDIA Broadcast camera inside the VMware Windows 11 VM

## Context

NVIDIA Broadcast needs the host's RTX 3060, so it can't run in the VM. VMware Workstation 26 only offers USB cameras to guests (confirmed in the VM log), so the software-only "Camera (NVIDIA Broadcast)" never appears under Removable Devices.

The fix is a small bridge that avoids the network entirely:

- **Host program** reads frames from Camera (NVIDIA Broadcast) and sends them uncompressed over VMware's VMCI socket channel (host-to-guest, no IP, no encoding).
- **Guest component** registers a Windows 11 virtual camera in the VM and plays those frames, so apps see an ordinary webcam.

Decisions from the user: the project is named **Camera Tunnel** and the camera appears in the VM as **NVIDIA Broadcast (Host)**; build in C++; target app is a browser (Meet etc.); host program starts hidden at login; camera only, no microphone.

## Facts established

- Host: VMCI and vsock drivers running; SDK header at `C:\Program Files\Common Files\VMware\Drivers\vmci\sockets\include\vmci_sockets.h`.
- Guest (the target Windows 11 VM): `vmci0.present = "TRUE"`; boot log shows guest `vsock 9.8.24.0` and `vmci 9.8.32.0` loaded; Windows 11; shared folders D, E, F map to host drives.
- Camera (NVIDIA Broadcast) is DirectShow-only and offers RGB32/RGB24 from 640x360 up to 3840x2160 at up to 60 fps.
- Host has .NET 8, git, winget, ffmpeg; no C++ compiler yet. `qedit.dll` (DirectShow SampleGrabber) is present.
- Reference designs: smourier/VCamSample (MIT, Windows 11 `MFCreateVirtualCamera` media source), santleme/hvcam (camera over vsock with a latest-frame-wins buffer).

## Design

### Layout (all new, under the project folder)

| Path | Purpose |
|---|---|
| `CMakeLists.txt` | One build for everything; x64, C++20, static CRT (`/MT`) so the VM needs no runtime installs |
| `common/protocol.h` | Wire format shared by both sides |
| `common/vmci_socket.h/.cpp` | Thin wrapper over Winsock + `VMCISock_GetAFValue()`, `sockaddr_vm` |
| `host/` → `cameratunnel-host.exe` | DirectShow capture, BGRA→NV12, VMCI listener |
| `guest/camera/` → `cameratunnel-guest.dll` | COM media source loaded by the Windows camera service |
| `guest/setup/` → `cameratunnel-guest-setup.exe` | `install` / `uninstall` of the virtual camera |
| `tools/vmci-spike/` | Throwaway transport test (step 2) |
| `scripts/install-guest.cmd`, `scripts/uninstall-guest.cmd` | Run as admin inside the VM |
| `README.md` | Build, install, troubleshooting; credit to VCamSample |

Dependencies: Windows SDK only (WRL for COM). No NuGet packages.

### Wire protocol (`common/protocol.h`)

- Guest connects to host CID 2 (`VMADDR_CID_HOST`), port 47000, `SOCK_STREAM`.
- Guest sends `HELLO { magic, version, width, height, fps }`.
- Host replies `FORMAT { width, height, fps, fourcc = NV12 }` or an error code.
- Host then sends `FRAME { seq, qpc_time, size }` + NV12 payload, repeatedly.
- One connection = one active stream. Guest closes the socket to stop.
- Host keeps only the newest frame per client (drops when the client is slow), so lag can't build up.
- Socket buffers raised with `SO_VMCI_BUFFER_MAX_SIZE` / `SO_VMCI_BUFFER_SIZE` to hold a few frames.

Load: 1080p NV12 is 3.1 MB per frame, about 93 MB/s at 30 fps.

### Host program (`cameratunnel-host.exe`)

- Windows-subsystem exe, no window; logs to `%LOCALAPPDATA%\CameraTunnel\host.log`. `--console` for debugging.
- Listens on VMCI port 47000. Opens the camera only while at least one client is connected, so Broadcast's GPU effects idle otherwise.
- Capture graph: `Camera (NVIDIA Broadcast)` → SampleGrabber (RGB32) → Null Renderer. Sets the requested size/fps through `IAMStreamConfig`, since Broadcast natively offers every size we advertise.
- Converts BGRA (bottom-up aware) to NV12 on the host, where CPU is plentiful.
- If the camera can't be opened (Broadcast closed), retries every second and tells the client via an error reply.
- `--install-task` / `--remove-task`: scheduled task "Camera Tunnel Host" at logon, current user, interactive session, hidden.

### Guest media source (`cameratunnel-guest.dll`)

Follows the interface set VCamSample uses and Microsoft's Frame Server rules:

- `Activator` (`IMFActivate`), `MediaSource` (`IMFMediaSourceEx`, `IMFGetService`, `IKsControl`, `IMFSampleAllocatorControl`), `MediaStream` (`IMFMediaStream2`, `IKsControl`).
- Stream attributes: `MF_DEVICESTREAM_STREAM_CATEGORY = PINNAME_VIDEO_CAPTURE`, `MF_DEVICESTREAM_STREAM_ID = 0`, `MF_DEVICESTREAM_FRAMESERVER_SHARED = 1`, frame source type color.
- Advertised types: NV12 at 1920x1080 (default), 1280x720, 960x540, 640x480, 640x360; 30 fps.
- `Start` spawns a receiver thread that connects to the host and sends `HELLO` with the selected type. `Stop`/`Shutdown` closes the socket. No heavy work before `Start`.
- `RequestSample`: waits briefly for a new frame, copies it into an MF 2D buffer, stamps `MFGetSystemTime`, queues `MEMediaSample`.
- If the host isn't reachable: delivers a dark placeholder frame at 30 fps and retries the connection every second. It never blocks the camera service.
- `DllRegisterServer` writes the CLSID under HKLM (required; HKCU doesn't work for virtual cameras).

### Guest setup (`cameratunnel-guest-setup.exe`)

- `install`: `MFCreateVirtualCamera(SoftwareCameraSource, Lifetime_System, Access_AllUsers, L"NVIDIA Broadcast (Host)", clsid, …)` then `Start`. System lifetime means the camera survives reboots and nothing has to run at login in the VM.
- `uninstall`: `Remove`.
- `install-guest.cmd` (admin): copy files to `C:\Program Files\Camera Tunnel\` (readable by LOCAL SERVICE), `regsvr32 /s cameratunnel-guest.dll`, `cameratunnel-guest-setup.exe install`.

## Steps

0. **Project init (requested 2026-12-15, do this first).** In the project folder:
   - `git init` (local only, no remote, no commit unless asked).
   - `CLAUDE.md`: what Camera Tunnel is, the host/guest architecture, build commands, the layout table, the Frame Server rules the guest DLL must follow, the "no network streaming" constraint, and the machine facts (VM path, VMCI SDK header path, shared folder F, camera name).
   - `README.md`: short description, status "in development", how the two halves fit, credit to VCamSample. Filled out fully in step 7.
   - `docs/PLAN.md`: copy of this plan, so it lives with the project.
   - `.gitignore`: `build/`, `out/`, `.vs/`, `CMakeUserPresets.json`, `*.user`, `*.log`, `*.bmp`.
   - `.gitattributes`: `* text=auto`, `*.cmd text eol=crlf`.
   - `LICENSE`: MIT (VCamSample, the reference design, is MIT).
   - `CMakeLists.txt` and `CMakePresets.json`: top-level skeleton (x64, C++20, `/MT`, `/W4`), with the sub-targets added as each step builds them.
   - `common/protocol.h`: the wire format from the section above. It is fully specified already and both sides need it.
   - Empty source folders are not created; each appears when its first file is written.

1. **Toolchain.** Install the current Visual Studio Build Tools (2026, winget id `Microsoft.VisualStudio.BuildTools`) with the C++ workload (MSVC, Windows 11 SDK, CMake) via winget. Needs one UAC approval; about 6-8 GB on C: (36 GB free).
2. **Transport spike (go/no-go).** Build `tools/vmci-spike`: host listener + guest client pushing fake 1080p frames. Copy the guest exe to `F:\camera-tunnel\` (shared folder F in the VM). User runs it in the VM twice:
   - as a normal user: proves host↔guest VMCI works and measures MB/s;
   - as LOCAL SERVICE via a one-off scheduled task: proves the camera service's account can open VMCI sockets.
   If LOCAL SERVICE is refused, switch the guest design to a small user-session helper that receives frames and exposes them to the DLL through a named shared-memory section. Everything else stays the same.
3. **Host program.** Build `cameratunnel-host.exe`; verify alone with a `--selftest` that captures 3 seconds and reports fps and writes one frame as a BMP.
4. **Guest media source + setup.** Build, copy to `F:\camera-tunnel\`, user runs `install-guest.cmd` as admin in the VM.
5. **End-to-end test** (see Verification).
6. **Autostart.** `cameratunnel-host.exe --install-task`; reboot-free check by logging the task's first run.
7. **README** with build, install, uninstall and troubleshooting notes.

Not in scope: the Ubuntu VM (later, with v4l2loopback), microphone, Teams/Zoom testing.

## Things only the user can do

- Approve the UAC prompt for the Build Tools install.
- Run the spike and `install-guest.cmd` inside the VM (as admin where noted).
- Check that Settings → Privacy & security → Camera is on in the VM.

## Verification

- **Spike:** sustained ≥ 100 MB/s host→guest and a successful connect as LOCAL SERVICE.
- **Host alone:** `cameratunnel-host.exe --console --selftest` reports ~30 fps at 1920x1080 and the BMP shows the Broadcast picture with effects.
- **Guest camera exists:** "NVIDIA Broadcast (Host)" appears in the VM's Windows Camera app and shows live video.
- **Browser:** in Chrome/Edge in the VM, a webcam test page and a Google Meet call show the camera; a second device in the call confirms other participants see it.
- **On-demand:** closing the camera in the VM makes `host.log` show capture stopped; reopening restarts it within about a second.
- **Failure handling:** with `cameratunnel-host.exe` stopped, the VM camera shows the placeholder instead of hanging; starting the host brings the picture back without restarting the browser.
- **Persistence:** after a VM reboot the camera is still listed; after a host logoff/logon the scheduled task has the host program running.

## Risks

- **LOCAL SERVICE can't open VMCI sockets** → shared-memory helper fallback (step 2 decides).
- **Throughput below 93 MB/s** → default to 1280x720, keep 1080p selectable.
- **Browser rejects the camera** → add a YUY2 type alongside NV12 (Microsoft recommends YUY2 for legacy compatibility).
- **VMware rewrites the VM config** and re-enables raw camera passthrough → unrelated to the bridge, but the HIK camera must stay on the host for Broadcast to work; noted in README.

## Status

Last updated 2026-12-15 (end of first working session).

- **Step 0, project init: done.** Git repo initialised; nothing committed yet.
- **Step 1, toolchain: done.** Visual Studio Build Tools 2026 (18.13.1, MSVC 14.52, Windows SDK 10.0.26100, CMake 4.3.1). winget printed "Restart your PC to finish installation", but the install reports complete with no reboot required, and the first build worked without a restart.
- **Step 2, transport spike: half done.** `vmci-spike.exe` builds with no warnings and imports only system DLLs. The host side was run and listens on VMCI port 47000 (address family 28, host CID 2). The guest side has NOT been run in the VM, so the go/no-go questions (throughput, and whether LOCAL SERVICE can open a VMCI socket) are still open.
- **Steps 3-7: not started.** No host program or guest camera code exists yet.

### Resume here

1. On the host, start the listener: `build\bin\Release\vmci-spike.exe host 5` (rebuild first if the Build Tools were updated).
2. The user starts the Windows VM, opens Command Prompt as administrator and runs `"\\vmware-host\Shared Folders\F\camera-tunnel\run-spike-guest.cmd"`, then pastes the output back. The exe and the script are already in `F:\camera-tunnel\` on the host. The share path is assumed from the VM config and has not been tried.
3. Read the two `RESULT:` lines. Need at least 93 MB/s and a successful connect as LOCAL SERVICE. If LOCAL SERVICE fails, switch the guest design to the shared-memory helper (see Risks).
4. Then step 3, the host program. Decisions already made for it, not yet coded:
   - DirectShow graph: camera, SampleGrabber set to RGB32, Null Renderer; the SampleGrabber interfaces must be declared by hand because `qedit.h` is not in the Windows SDK.
   - BGRA to NV12 uses BT.601 limited range; the guest media type must declare the same.
   - One client at a time; a new connection replaces the old one.
   - If the camera cannot be opened, the host replies with an error and closes; the guest's once-a-second reconnect is the retry.
   - Autostart method (scheduled task or a per-user Run key) is to be settled in step 6.

Estimate for the remaining work: 3-5 hours. Step 4 (guest camera) is about half of it. Add 1-2 hours if the shared-memory fallback is needed.
