# Camera Tunnel for Ubuntu, with one host program for every VM (version 1.3.0)

Approved by the user on 2026-12-18. The Status section at the end is updated after every increment.

## Context

Camera Tunnel brings the host's NVIDIA Broadcast camera into a Windows 11 VM. The user also has an Ubuntu VM and wants the camera there, with **one host program for all VMs**. Sharing the camera with several VMs at the same time is wanted but optional (user, 2026-12-18).

**Outcome:** the user opens one `.deb` file in the Ubuntu VM. From then on Chrome there lists the camera "NVIDIA Broadcast (Host)", after any number of restarts, and an icon in the top bar shows what is going on. The same host program serves Windows and Ubuntu, in the end both at once.

**Known facts**

- The Ubuntu VM reaches the host program over VMCI: the status question was answered on 2026-12-18 (the user ran the test).
- VM: Ubuntu 24.04.5, kernel 7.0.0-44, Wayland, BIOS firmware (so no Secure Boot and no module signing to deal with), no camera device, `v4l2loopback-dkms` 0.12.7-2ubuntu5.2 offered, not installed.
- That package version is Ubuntu's fix for kernel 7.0. Older ones did not build there and left kernel updates half installed. Ubuntu also publishes ready-built modules with its kernels (`linux-modules-v4l2loopback-generic-hwe-24.04`; seen for kernel 7.0.0-42, not yet checked for -44).
- The wire format is plain little-endian bytes: it works on Linux as it is.

**Decided by the user (2026-12-18)**

- Built on GitHub's build servers, test builds on a separate branch.
- An icon with a menu, no status window.
- Only Chrome/Chromium has to work (Meet and Teams in it). Others may work but are not tested.

## What it needs from the user

1. **GitHub's command-line tool on this PC** (`winget install GitHub.cli`, a UAC prompt), and the user signing in to it (`gh auth login`). Without it I cannot read build logs or download the package. Asked for separately when increment 1 starts.
2. **A VMware snapshot of the Ubuntu VM** before the camera driver is installed, so that a driver problem can be undone in a minute.
3. Running commands and tests in the Ubuntu VM and reporting back; I cannot operate it.

## Design

### In the Ubuntu VM

| Part | What it is |
|---|---|
| Camera device | `v4l2loopback` from Ubuntu's own packages: one device, named "NVIDIA Broadcast (Host)", `exclusive_caps=1` (Chrome needs it), loaded at every start. The ready-built kernel module is preferred, the self-compiling `dkms` package is the fallback. |
| `camera-tunnel-service` | C++20. A systemd **user** service, started at sign-in, with the user's rights only. Receives frames from the host and writes them to the device. |
| `camera-tunnel-tray` | C++20, GTK 3 and `libayatana-appindicator3` from Ubuntu. Icon and menu. Only reads state; the camera never depends on it. |
| `camera-tunnel_1.3.0_amd64.deb` | Installs all of it, with the module options and load-at-boot files, and removes it cleanly. |

- **The real camera is on only while an app uses it.** At rest the service holds the device with a dark picture and has no video connection to the host. When an app starts using the camera it connects; when the app stops, it disconnects at once.
- **How it notices use, the main technical risk:** newer `v4l2loopback` versions report it with an event; version 0.12.7 apparently does not. The service asks for the event first, and otherwise counts opens and closes of the device (`inotify`), ignoring the very short ones Chrome makes while listing cameras. Increment 1 measures this before anything is built on it.
- **Same behaviour as the Windows camera:** dark picture at 30 fps while the host is off, paused or busy; a new try every second; never blocks the app.
- **One picture size, 1920x1080.** A loopback device has one fixed format; Chrome scales it. Increment 1 checks NV12 in Chrome; if Chrome refuses it, the service converts to another format.
- **No network:** the service's unit allows only VMCI and local sockets (`RestrictAddressFamilies=AF_VSOCK AF_UNIX`), and it connects only to the host (CID 2). Sizes and headers from the host are checked as in `guest/camera/receiver.cpp`.
- The service writes its state to a small file in the user's runtime folder; the tray reads that, and asks the host for its status on port 47001, like the Windows tray.

### Host program

- `accept()` gets the VM's own number (CID) from VMCI. **A new connection replaces only one from the same VM.**
- First stage: while one VM streams, another is refused with a new answer, `Status::Busy`. The installed Windows VM app needs no update for that: it treats an unknown refusal as "not now", shows the dark picture and tries again.
- Second stage, **several VMs at once**: one shared capture, opened for the first VM and closed after the last; one sender thread per VM with its own size and buffers, so that a slow VM loses its own frames only. At most 4 VMs at a time, one stream each. Pause and a camera change act on all.
- Two VMs asking for the same size share one conversion (about 5 ms per frame); different sizes are converted once each.
- Status: each VM is told about its own stream only. The host's tray and panel say how many VMs use the camera.
- All existing limits stay: 2 s for the request, 5 s per send, rate-limited log lines.

### Building

- `linux/` has its own `CMakeLists.txt` (the top-level one is MSVC only). It shares `common/protocol.h` and `common/version.h`. The Windows sources are not reworked for Linux; `linux/vsock` is the small counterpart of `common/vmci_socket`.
- `.github/workflows/linux.yml`: Ubuntu 24.04, warnings as errors, tests, package. Runs on pushes only, read-only permissions, no secrets, actions from GitHub itself pinned to exact versions.
- Tests there use a stand-in for the host program, and the real `v4l2loopback` if it loads on GitHub's machine. If it does not, that part is tested only in the user's VM, and I will say so.

### Rules that change in `CLAUDE.md` (written in increment 1)

- The Ubuntu app may use packages from Ubuntu's own archive (GTK 3, the indicator library, `v4l2loopback`). Windows VMs still need nothing else installed. No packages from anywhere else.
- GitHub's servers build the Ubuntu app and nothing else. The programs themselves still connect to nothing.
- GitHub CLI joins the table of dependencies to keep current.

## Increments

Each one: build without warnings, checks, `/code-review medium`, fixes, commit and push to `origin/main`, hand-off copy where there is one, report, **stop for approval**. Test builds before that go to the branch `linux-wip`. Every commit is scanned for personal details.

1. **Proof in the VM, plus the mockup.**
   - Workflow, and a small test program `camera-tunnel-probe`: puts a moving test picture in the device and prints what it notices when apps open, list and use it.
   - The user: snapshot, install driver and probe, look at it in Chrome and Meet, restart once, send the output.
   - Mockup in `docs/mockups/ui.html`, for sign-off: the Ubuntu icon and menu in every state, and the host wording for two VMs. No UI code before that.
   - **Go or no-go.** If Chrome does not show the camera, or use cannot be noticed reliably, I stop and come back with options.
2. **Working camera.** The service and the `.deb`; host program: CIDs and `Status::Busy`. The user checks Chrome, Meet, pause and resume, host off and on, two restarts.
3. **Icon and menu**, as signed off.
4. **Several VMs at once** in the host program, and its wording in the tray and panel. If it does not work out, stage one stays and nothing else is lost.
5. **Review round.** `/code-review medium` over the whole round, the one `/security-review`, fixes, documents, version 1.3.0 in the hand-off folder (the `.deb` goes into `Guest\`).

## Files

- New: `linux/` (`CMakeLists.txt`, `vsock`, `loopback`, `usage`, `service`, `tray`, `text`, `packaging/`, `tests/`), `.github/workflows/linux.yml`.
- Changed on the host: `host/server`, `host/status`, `host/vmstatus`, `common/vmci_socket` (CID of a connection), `common/protocol.h` (`Status::Busy`), then `host/tray.cpp`, `host/control` and `host/panel/` for the number of VMs.
- Changed elsewhere: `common/version.h` and the two other places with the version, `docs/mockups/ui.html`, `CLAUDE.md`, `README.md`, `docs/PLAN.md`, `docs/TODO.md`.

## Verification

- **On GitHub:** build, unit tests (headers, refusals, reconnects, wording), service against the stand-in host, package install and removal.
- **On this PC:** `status-test selftest` extended with two made-up VMs (same VM replaces, other VM refused, later both served, one stalled), host self-test at all five sizes, the existing tray, panel and pipe tests. Frame rate and processor load with one and two receivers.
- **In the Ubuntu VM (user):** the camera in Chrome and Meet; the host icon green only while the camera is in use, also after opening and closing Chrome's camera settings; pause; host off and on; restart twice; remove the package.
- **Both VMs at once (user):** Meet in each, both moving, about 29 fps in each; close one, the other goes on; the host icon turns back only after the last.
- **Windows VM (user):** the installed 1.2.0 VM app still works with the new host.

## Risks

| Risk | What I do about it |
|---|---|
| The service cannot tell "listing cameras" from "using the camera" | Measured first, in increment 1 |
| A kernel update breaks the camera driver | Prefer the ready-built module; snapshot; the menu says so when the device is missing |
| Another program in the VM already uses `v4l2loopback` (OBS) | None in this VM; the installer does not overwrite someone else's settings and says so |
| Two 1080p streams are too much for the PC | Measured in increment 4; the shared conversion helps; otherwise one VM at a time |
| Changes to the host disturb the working Windows VM | Replacement within one VM stays as it is; checked with the installed VM app before release |

## Status

- **Increment 1, built and tested on GitHub's machine on 2026-12-18; the check in the user's VM and the sign-off of the mockup are open.**
  - Written: `linux/loopback` (the camera device), `linux/usage` (whether an app uses it), `linux/probe.cpp` (the test program), `linux/probe-setup.sh` (sets the driver up in the VM, and undoes it), the workflow, and two mockup boxes: "Inside the Ubuntu VM" and "one host for several VMs".
  - **The main risk is gone, as far as it can be seen outside the VM.** GitHub's machine runs a kernel 7.0 too and gets the same driver package as the VM (0.12.7-2ubuntu5.2). The driver itself reports how many apps are streaming: Ubuntu patched that in, with an event number of its own (`V4L2_EVENT_PRIVATE_START`; upstream's differs). Listing the cameras does not count, so nothing has to be guessed from opens and closes; that fallback was written, reviewed and removed again.
  - **Chrome** lists "NVIDIA Broadcast (Host)", takes NV12, and shows the moving picture at 30 fps in 1280x720, scaled from 1920x1080. Use is noticed when the page starts the camera and ends when it stops.
  - **Three traps of the 0.12 driver:** (1) a writer that uses `write()` is never noticed to have gone, and with `exclusive_caps` the device then refuses every later one until the module is loaded again; so frames go in through mapped buffers, and the tests start the probe again after an ordinary end and after a kill. (2) It hands back the newest buffer instead of the oldest, so every frame would be written into the one an app is reading; the buffers take turns instead. An app that asks for fewer buffers changes which memory a number means; it is asked for before every frame. (3) It has only two buffers unless it is loaded with `max_buffers`, so there was nothing to take turns with: it is loaded with eight. `tests/held_frame_test.cpp` keeps each picture for 50 ms and looks whether it changed: 25 of 25 did with the first version, 18 of 25 with turns but two buffers, none now. `tests/check_frames.py` looks for repeated and out-of-order pictures (it cannot see trap 2: the recorder copies too fast).
  - Reviews (`/code-review medium`, twice, because the first led to a rewrite): four findings in the removed fallback; then the newest-buffer fault, five in `probe-setup.sh` (it could remove another program's driver, could not undo after a kernel change, would not have survived a kernel update, said "Done" without a camera, no word about Secure Boot) and the line ends of scripts. All fixed.
  - Not known until the VM is tried: kernel 7.0.0-44 itself, Chrome with a window under Wayland, a restart.
