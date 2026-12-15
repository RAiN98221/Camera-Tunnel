# Camera Tunnel

Use the host's NVIDIA Broadcast camera inside a VMware Workstation Windows 11 VM, without network streaming.

**Status: in development.** The project is set up and the wire format is defined. Nothing is buildable or installable yet. See [docs/PLAN.md](docs/PLAN.md) for the design and progress.

## Why

NVIDIA Broadcast needs an NVIDIA GPU, which a VMware guest doesn't have. VMware Workstation only passes USB cameras through to guests, so Broadcast's software camera never shows up in the VM.

## How it works

```
Host                                              Windows 11 VM
Camera (NVIDIA Broadcast)                         Browser, Camera app, ...
        |                                                  ^
cameratunnel-host.exe  ==== VMCI socket ====>  cameratunnel-guest.dll
(capture, convert to NV12)   (raw frames)      (virtual camera "NVIDIA Broadcast (Host)")
```

- The host program reads the Broadcast camera and sends uncompressed frames over VMware's VMCI channel. That channel links host and guest directly: no IP network and no video encoding.
- The guest component registers a Windows 11 virtual camera that plays those frames, so apps in the VM see an ordinary webcam.
- The host opens the camera only while something in the VM is using it.

## Requirements

- Host: Windows 11, VMware Workstation, NVIDIA Broadcast.
- Guest: Windows 11 (build 22000 or later) with VMware Tools.
- Building: Visual Studio 2026 Build Tools with the C++ workload, kept up to date (`winget upgrade --id Microsoft.VisualStudio.BuildTools --exact`).

## Build

```
cmake --preset msvc
cmake --build --preset release
```

Install, uninstall and troubleshooting instructions will be added when the components exist.

## Credits

The virtual camera follows the approach of [VCamSample](https://github.com/smourier/VCamSample) by Simon Mourier (MIT). The latest-frame-wins buffering idea comes from [hvcam](https://github.com/santleme/hvcam).

## License

MIT. See [LICENSE](LICENSE).
