# To do

Ideas that are agreed to be worth doing but not planned yet. Each one gets a plan (and a mockup, if it has any user interface) before code.

## Sound from the host in the VM, with NVIDIA's noise removal

Asked for by the user on 2026-12-18. It would lift the "Camera only. No microphone." rule in `CLAUDE.md`, so that rule changes first if this is built.

**Open question for the user:** the microphone with NVIDIA's noise removal (assumed here), or the host's own sound (music, a video) to share in the VM?

1. **Try it with settings first, no code.** VMware already passes sound between host and VM, and by users' reports takes the host's default recording device. Not tested with NVIDIA Broadcast.
   - [ ] In NVIDIA Broadcast on the host: choose the real microphone, turn on noise removal.
   - [ ] Host, Settings > System > Sound > Input: "Microphone (NVIDIA Broadcast)".
   - [ ] In the VM: reopen Sound Recorder, record speech with loud typing. Is the typing gone? Any crackling or delay?
   - [ ] If the typing is still there: set the VM's sound card to "Use default host sound card" (choose the headphones as the host's default output first) and try again.
2. **If that works: a small addition to the host panel.** It shows whether the default microphone is NVIDIA's, with a button that opens Windows' Sound settings. Mockup first. The button would be one more fixed address handed to the shell, which needs its rule in `CLAUDE.md`.
3. **Only if the sound is not good enough: our own sound tunnel.** Sending it over VMCI is easy. Making it appear as a microphone in the VM is not: Windows has no counterpart to `MFCreateVirtualCamera` for sound, so it takes a signed kernel driver of our own, or a third-party virtual cable in the VM, which breaks the "nothing else installed" rule.

## An Ubuntu app, with one host program for every VM

**Planned and approved on 2026-12-18: see [PLAN-LINUX.md](PLAN-LINUX.md), which replaces this list.** The host program stays one program for all VMs. Target: Ubuntu 24.04 under VMware Workstation.

- [x] **First check, no code (passed 2026-12-18):** the one-line status question from the Ubuntu VM (Python, `AF_VSOCK`, host CID 2, port 47001), to see that a Linux guest reaches the host program.
- [ ] The Linux app: receives the frames and writes them to a `v4l2loopback` device (a driver from Ubuntu's own packages, so "nothing else installed" would apply to Windows VMs only). The real camera must be on only while an app in the VM has the camera open; how to notice that is the first thing to settle in the plan.
- [ ] Installer (`.deb`) and tray icon. Mockup first.
- [ ] **Several VMs at once** (user, 2026-12-18: better, but optional; one VM at a time is acceptable if it does not work out). Planned as the last increment, in the host program, so that everything before it is useful without it:
  - Today one session owns the camera and a new connection replaces the current one, so two VMs using it would keep cutting each other off. Change: one shared camera, opened for the first VM and closed after the last, and one sender per VM with its own picture size.
  - A new connection then replaces only one from the same VM, and there is a fixed limit on VMs.
  - A slow or stuck VM must not slow down the others.
  - Status: the panel and the tray icon say how many VMs use the camera; each VM is told about its own stream only, not about the other VM's.
  - Until then, the second VM has to be refused ("in use by another VM") instead of replacing the first.
