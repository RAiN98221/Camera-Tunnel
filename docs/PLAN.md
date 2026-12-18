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
2. **Transport spike (go/no-go).** Build `tools/vmci-spike`: host listener + guest client pushing fake 1080p frames. Copy the guest exe to `E:\Projects\Camera Tunnel\` on the host. User runs it in the VM twice:
   - as a normal user: proves host↔guest VMCI works and measures MB/s;
   - as LOCAL SERVICE via a one-off scheduled task: proves the camera service's account can open VMCI sockets.
   If LOCAL SERVICE is refused, switch the guest design to a small user-session helper that receives frames and exposes them to the DLL through a named shared-memory section. Everything else stays the same.
3. **Host program.** Build `cameratunnel-host.exe`; verify alone with a `--selftest` that captures 3 seconds and reports fps and writes one frame as a BMP.
4. **Guest media source + setup.** Build, copy to `E:\Projects\Camera Tunnel\`, user copies the folder into the VM and runs `install-guest.cmd` as admin in the VM.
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

Last updated 2026-12-16.

- **Step 0, project init: done.** Git repo initialised; first commit made 2026-12-15.
- **Step 1, toolchain: done.** Visual Studio Build Tools 2026 (18.13.1, MSVC 14.52, Windows SDK 10.0.26100, CMake 4.3.1). winget printed "Restart your PC to finish installation", but the install reports complete with no reboot required, and the first build worked without a restart.
- **Step 2, transport spike: passed (2026-12-16).** Run in the VM: 5,422 MB/s as the logged-in user and 5,686 MB/s as LOCAL SERVICE (93 MB/s needed). Both accounts connect to the host over VMCI, so the guest DLL talks to the host directly and no shared-memory helper is needed. The host cannot connect to its own VMCI listener (WSA error 10022), so nothing end to end can be tested on the host alone.
- **Step 3, host program: works with the VM; size bug fixed 2026-12-16.** Self-test passes at all five advertised sizes (see the finding below).
- **Step 4, guest camera: installed in the VM and working.** The user ran `install-guest.cmd` on 2026-12-16.
- **Step 5, end-to-end test: camera works in the Windows Camera app, Teams and Google Meet (user report, 2026-12-16).** After the host-side size fix, `host.log` shows a 640x360 session (496 of 497 captured frames sent in 19 s) and a 1280x720 session (733 of 734 in 31 s), both scaled from the camera's 1920x1080, with no refusals. The remaining checks in "Resume here" are still open.
- **Step 6, autostart: installed, logon start not yet observed.** `cameratunnel-host.exe --install` copied the program to `%LOCALAPPDATA%\Programs\Camera Tunnel\`, added the per-user Run entry "Camera Tunnel Host" and started it. This replaces the scheduled task in the original plan.
- **Step 7, README: written** and updated for Teams and Meet.

### Finding: NVIDIA Broadcast ignores the requested size (fixed on the host)

Evidence for the failure, from `%LOCALAPPDATA%\CameraTunnel\host.log` between 10:17 and 10:20 on 2026-12-16, while the user tried Teams and Meet:

- 43 requests for 1280x720 and 24 for 640x360, each refused about 1.5 s apart (the guest's retry). Not one non-1080p request succeeded; every 1920x1080 request did.
- So the apps found the camera, the camera service loaded the DLL, and the DLL reached the host. The host refused the stream, and the apps got the grey placeholder at best.

Cause, confirmed two ways on 2026-12-16:

- ffmpeg, opening `Camera (NVIDIA Broadcast)` with `-video_size` 1280x720, 640x360 and 960x540, received 1920x1080 every time. NVIDIA's own log lines say `Querying stream output successful. Params: 1920x1080@30/1` and `image scaler initialized successfully. dst: 1920x1080`.
- Our capture code now logs `asked the camera for 1280x720 (accepted); it delivers 1920x1080`.

The camera lists every size from 640x360 to 3840x2160 and `IAMStreamConfig::SetFormat` returns success, but it always delivers the output resolution set in the NVIDIA Broadcast app. The old `Capture::Start` required the connected size to equal the requested one and gave up otherwise. The self-test only ever tried 1920x1080, so nothing exercised other sizes before the user did.

Fix (host only, no guest change):

- `host/capture.cpp`: the requested size is only a preference. Any 32-bit RGB size that connects is accepted; `Capture::width()` / `height()` report it.
- `host/convert.h/.cpp`: new `FrameScaler` turns the camera's size into the requested size before the NV12 conversion. Shrinking averages the covered source pixels; enlarging interpolates; a different aspect ratio (640x480) is centre-cropped, never stretched.
- `host/main.cpp`: `--selftest WxH` produces any size and saves `selftest-WxH.bmp`, converted back from NV12 so it shows what the VM receives. `--install` now retries the copy, because the copy that just stopped keeps its file locked for a moment (the first install attempt failed with error 32 and left the program stopped until rerun).

Self-test results with the camera delivering 1920x1080 (time is scale plus convert per frame; frames looked at and correct, upright, natural colours, 640x480 cropped not stretched):

| Output | Time per frame | Delivered rate |
|---|---|---|
| 1920x1080 | 4.76 ms | 26.1 fps |
| 1280x720 | 6.98 ms | 24.8 fps |
| 960x540 | 4.72 ms | 26.3 fps |
| 640x480 | 3.74 ms | 27.0 fps |
| 640x360 | 3.53 ms | 27.0 fps |

The delivered rate here is 25 to 27 fps against 30 requested. That was a second host bug, found and fixed later the same day; see the next finding.

The fixed program was installed with `--install` at 10:29 on 2026-12-16 and is listening.

### Finding: converting on the camera's thread lowered the frame rate (fixed on the host)

Measured on 2026-12-16 with the self-test (10 s runs, 1920x1080 output):

| Work done in the camera's callback | Time in callback | Gap between frames (median) | Rate |
|---|---|---|---|
| nothing | 0 ms | 33.6 ms | 29.8 fps |
| copy the frame | 0.84 ms | 34.3 ms | 29.1 fps |
| scale and convert (the code as it was) | 5.15 ms | 38.7 ms | 25.9 fps |

The gap is one frame period (33.3 ms) plus the time the callback keeps the frame. The same sum predicts the earlier results at every size: 6.98 ms gives 24.8 fps (measured 24.8), 3.53 ms gives 27.1 (measured 27.0). NVIDIA Broadcast's camera has one frame buffer and waits a full period after getting it back, so it does not catch up.

Ruled out:

- Windows timer resolution: raising it to 1 ms with `timeBeginPeriod(1)` changed nothing (26.1 fps either way, gaps not in 15.6 ms steps).
- The physical camera or Broadcast's effects: with an empty callback the same camera delivers 29.8 fps.
- Keeping a reference to the sample and converting on another thread, without copying: no gain (26.1 fps), because the camera waits for its single buffer to be released.

Fix, in `host/capture.cpp`: the camera's callback only copies the frame and returns; a worker thread owned by `Capture` runs the frame callback (scale, convert, hand to the sender) on the copy. Three buffers rotate so nothing is allocated per frame.

Self-test after the fix, camera delivering 1920x1080 (3 s runs):

| Output | Rate | Gap between frames (median) | Scale and convert |
|---|---|---|---|
| 1920x1080 | 29.0 fps | 34.4 ms | 4.90 ms |
| 1280x720 | 29.1 fps | 34.2 ms | 7.61 ms |
| 960x540 | 29.2 fps | 34.2 ms | 5.05 ms |
| 640x480 | 29.2 fps | 34.1 ms | 3.84 ms |
| 640x360 | 29.2 fps | 34.3 ms | 3.81 ms |

The remaining gap to 30 is the copy (about 0.8 ms) plus about 0.2 ms that is there even with an empty callback; 29.8 fps is the most this camera gives any program. Installed with `--install` at 10:49 on 2026-12-16. Not yet observed with the VM connected.

### Resume here

The camera works in the Camera app, Teams and Google Meet. What is left is verification, not building:

1. Remote participants: confirm from a second device that others in a Teams call and a Meet call see the video. VCamSample's README reports Teams showing a preview while remote participants see nothing, cause unknown. The user has only reported that the camera works, not what the other side sees.
2. Failure handling: with the host program stopped (`cameratunnel-host.exe --stop`), the VM camera should show the dark placeholder instead of hanging, and the picture should return within a second or two of starting it again, without restarting the app.
3. Persistence: the camera is still listed after a VM reboot; the host program is running after a host logoff and logon (Run entry "Camera Tunnel Host").
4. Removing the camera from the VM has never been run. `uninstall-guest.cmd` is gone; Remove in the VM app replaces it (see the user interface round below).
5. The frame-rate fix has only been measured with the host self-test. With the VM streaming, `host.log` reports sent and captured frame counts per session; divide by the session length to confirm about 29 fps there too.
6. One `VM disconnected before the stream started` line appeared at 10:31:30 on 2026-12-16, a second before a good session. It looks like the app opening and closing the camera while probing; not investigated.

Not built and not planned for now: the Ubuntu VM receiver, a microphone.

## User interface round (version 1.1)

Started 2026-12-16. The plan, the decisions and a detailed Status section are in [PLAN-UI.md](PLAN-UI.md); the signed-off mockup is [mockups/ui.html](mockups/ui.html). This section is the short version.

What it adds:

- **Host:** a tray icon with four states (ready, live, paused, camera problem), a right-click menu, three notifications, a pause switch that closes the camera, a choice of camera, and a small panel (`host/panel/`, C# with WinUI 3) opened from the icon. The panel talks to the host program over a named pipe.
- **VM:** one file, `cameratunnel-guest.exe`, with the camera DLL inside it: a window with Install, Update and Remove, and a tray icon that shows whether the tunnel is working. It replaces `guest/setup/`, `install-guest.cmd` and `uninstall-guest.cmd`, which were deleted.
- **Wire format:** `Status::Paused` on the video channel, and a second VMCI port (47001) on which the VM app asks the host program for its state.

What changed against the first round's design above:

- The layout table and the "Guest setup" section describe the first round. The current layout is in [CLAUDE.md](../CLAUDE.md).
- "No NuGet packages" now has one exception, the host panel, decided by the user.
- The host program starts at sign-in through a per-user Run entry, not a scheduled task, and now shows a tray icon instead of running hidden.

Status on 2026-12-17:

| Step | State |
|---|---|
| 1. Mockup | Signed off by the user |
| 2. Toolchain (.NET SDK, Windows App Runtime) | Done |
| 3. Host: status, settings, pause, camera choice, control pipe | Done, reviewed |
| 4. Host: tray icon, menu, notifications | Done, reviewed |
| 5. Host panel | Done, reviewed |
| 6. Wire format and VM status channel | Done, reviewed |
| 7. VM app | Done, reviewed |
| 8. Docs, rules, hand-off | Done |
| 9. Final review of the whole round | Done on 2026-12-17: final security review, maximum code review, a second security read and a short read of the fixes; all findings fixed or listed with the reason |

Every code step ended with a code review and a security review; the findings and what was left are listed per step in [PLAN-UI.md](PLAN-UI.md).

Not yet done for this round:

- **Installed on the host and in the VM** (2026-12-17). The camera works in the Camera app and Google Meet, and the VM window shows the state correctly after one fix (the camera's name as Windows lists it; see [PLAN-UI.md](PLAN-UI.md)).
- **Not yet checked in the VM:** pause and resume, the notifications, the three `status-test.exe` checks, a VM restart, and Remove. The checks for the user are listed under Verification and in the Status section of [PLAN-UI.md](PLAN-UI.md).
- The open checks 1 to 6 above still stand.

## Host setup round (version 1.2)

Started 2026-12-17, planned and tracked in the Status section of [PLAN-UI.md](PLAN-UI.md); the mockup additions are signed off. Why: the host program could only be installed from a command line and had no Start menu entry, so after Quit it could only be started from a hidden folder.

What it adds:

- **Setup window** in `cameratunnel-host.exe`: double-clicking the file anywhere but in its installed folder opens it, with Install, Update, Reinstall, Remove, Open or Start, and the sign-in checkbox. No administrator rights.
- **Start menu entry and Installed apps entry.** The Start menu entry opens the panel (starting the program if needed); the sign-in entry starts the program with `--run`.
- **The panel's two Microsoft runtimes** are checked: the setup window and the tray menu say when one is missing, and a dialog installs it (since 1.2.1; in 1.2.0 it opened Microsoft's page).
- **Blue dot for ready** on both sides' tray icons and the panel's badge.
- **Windows DLLs from the system folder only, also their own dependencies,** in both programs (a gap found in this round: a planted `SspiCli.dll` was loaded).

| Increment | State |
|---|---|
| 1. Blue for ready, version 1.2.0, mockup additions | Done, approved (`f956de1`) |
| 2. Start modes and install extras | Done, approved (`745e013`) |
| 3. Setup window, runtimes dialog, tray changes | Done, approved (`7057cd6`) |
| 4. Docs and hand-off | Done, approved (`4d1ca58`) |
| 5. Review of the whole round (`/code-review medium` and `/security-review`, the user's choice) | Done, approved (`dd2a876`): four fixes, no security finding |

Installed on the host on 2026-12-17 at the user's request (1.2.0, with `--install` from the build folder, the same code as the setup window's Update). The user installed the 1.2.0 VM app the same day.

### Follow-up: the dialog installs the runtimes (1.2.1 and 1.2.2, 2026-12-18)

Asked for by the user after a second PC kept saying "Missing" although Microsoft's pages had been used. The mockup was signed off on 2026-12-18; built and checked the same day (details in [PLAN-UI.md](PLAN-UI.md)). The security review found one way to swap the checked installer before its start; fixed in 1.2.2. Open: the first real installation on a PC without the runtimes.

Host 1.2.2 installed on 2026-12-18 at the user's request, over 1.2.0; the settings were kept. The VM stays on 1.2.0, which needs no update. Not seen yet: a stream from 1.2.2 to the VM.
