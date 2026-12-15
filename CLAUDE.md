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

## Layout

| Path | Purpose | State |
|---|---|---|
| `common/protocol.h` | Wire format shared by both sides | written |
| `common/vmci_socket.h/.cpp` | Wrapper over Winsock and `vmci_sockets.h` | builds; listen works on the host |
| `tools/vmci-spike/` | Throwaway transport test; guest side run by `scripts/run-spike-guest.cmd` | builds; not yet run in the VM |
| `host/` | `cameratunnel-host.exe` | step 3 |
| `guest/camera/` | `cameratunnel-guest.dll` | step 4 |
| `guest/setup/` | `cameratunnel-guest-setup.exe` | step 4 |
| `scripts/` | `install-guest.cmd`, `uninstall-guest.cmd` (run as admin in the VM) | step 4 |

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
- No heavy work before `Start`. `Pause` returns `MF_E_INVALID_STATE_TRANSITION`.
- Never block the camera service: if the host is unreachable, deliver a dark placeholder frame at 30 fps and retry the connection every second.
- A DLL in use by the camera service is locked. Run `uninstall-guest.cmd` (or stop the `FrameServer` service) before replacing it.

## Testing

Nothing can be tested end to end from the host alone. The guest half runs inside the VM, which Claude cannot operate.

- Hand files to the VM by copying them to `F:\camera-tunnel\` on the host. Drive F is shared folder F in the VM.
- The user runs anything inside the VM and reports the output. Give exact commands, and say when admin is needed.
- Host side alone: `cameratunnel-host.exe --console --selftest` (step 3).

## This machine

- Host: Windows 11 Pro, RTX 3060, NVIDIA Broadcast 2.3.0, VMware Workstation 26.0.1.
- DirectShow camera name: `Camera (NVIDIA Broadcast)`. It offers RGB32 and RGB24 only, 640x360 up to 3840x2160, up to 60 fps.
- Physical camera: HIK 2K Camera (USB `2bdf:0281`). It must stay connected to the host, not the VM, or Broadcast has no input.
- VMCI header: `C:\Program Files\Common Files\VMware\Drivers\vmci\sockets\include\vmci_sockets.h`. Referenced from there (`VMCI_SDK_INCLUDE` in CMake), not copied into the repo.
- Target VM: one VMware Workstation guest (its `.vmx` path is specific to this machine and deliberately kept out of this repo). Windows 11, 4 vCPUs, 8 GB, VMCI enabled, guest `vsock` and `vmci` drivers loaded. Do not edit the `.vmx` while the VM is running.
- ffmpeg: `F:\ffmpeg-8.0.1-full_build\ffmpeg-8.0.1-full_build\bin\ffmpeg.exe` (handy for listing DirectShow devices and formats).

## References

- smourier/VCamSample (MIT): the model for the virtual camera media source.
- santleme/hvcam: camera over vsock with a latest-frame-wins buffer.
- Microsoft docs: `MFCreateVirtualCamera`; "Frame Server custom media source".
- VMware VMCI Sockets Programming Guide.
