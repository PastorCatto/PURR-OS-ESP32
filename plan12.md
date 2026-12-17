# plan12 - PURR OS inside an Android app: open the app, the OS is already running full screen

> **plan12 exists by an explicit owner approval (2026-12-17: "I'm approving plan 12.md").** Same kind of override as plan11. Other new work still folds into plans 1 to 11.

Status: **design only, written 2026-12-17. Nothing is built. Work on it starts after 1.2 is released** (owner). What 1.2 owes it is listed under "What 1.2 must provide" and is tracked in plan1.md D20.

## The idea (owner, 2026-12-17)
An Android app, sideloaded, that runs PURR OS in the emulator. You open it and you are in the OS: no menus, no emulator controls, the OS takes the whole screen and is already booting. It has network. It runs on **ESP32-S3 first**; later an "under the hood" switch to **ESP32-P4** gives the OS more performance inside the same app, because it is only emulation on top of Android and can be given more beef. The OS is a **dual ESP32-S3 setup, two virtual machines**: one draws the display, the other runs everything else. The display VM also carries a small debug firmware that can control the second VM: start it, stop it, and when it is not responding rescue it, including flashing it with an updated image to restore it, all from the container, with no cable.

## Builds on plan11 (do not repeat it)
plan11 already designs the two things this needs: the **display link** (a framed, CRC-checked byte stream between a *source* and a *sink*: tiles, UI operations, input and control commands) and the **emulator as the second device** (`ESP32-Emulator`, a Rust application around Espressif's QEMU fork; S3 only; the VM board has a W5500 Ethernet controller and no Wi-Fi radio; P4 QEMU support is unknown). In this plan:
- the **display VM is a sink** (plan11's `mirror` profile, grown into the shell host), the **core VM is the source**;
- the link between them is plan11's link over a virtual UART between the two VMs;
- the sink may run a different skin and resolution than the source (plan11 mode 2), which is how a phone-sized screen is drawn from a core that does not know about it.

## Architecture
```
 Android app (Kotlin; full screen, immersive; sideloaded, outside the Play Store)
  |  Surface <- frames          touch/keys -> input
  |  native library: the emulator (aarch64), one process, two machines
  |    VM-D  display VM : sink firmware + supervisor firmware      (S3, later P4)
  |    VM-C  core VM    : the whole PURR OS, no display            (S3)
  |    link   VM-D <-> VM-C : plan11's framed link over a virtual UART
  |    manager port (host side, to VM-D only): reset/enable lines for VM-C and a flash-programming channel
  |    network: VM's wired Ethernet (W5500 model) -> user-mode NAT -> the phone's sockets
```
- **Why two VMs and not one:** the owner's design (two ESP32 devices as one system, plan11 decision 4), and it makes the rescue story real: a hung core cannot take the thing that can reset it down with it.
- **The supervisor** (small firmware on VM-D, console-less): on a real board it would hold the other chip's EN and IO0 lines and talk the ROM bootloader's serial protocol (Espressif's `esp-serial-flasher` does exactly this from an MCU), so it is written against that interface. In the app, the host's manager port **emulates those two lines and the UART**, so the same supervisor firmware runs unchanged on a real dual-S3 board. Its powers: power on, power off, reset, hold in the bootloader, check a heartbeat from the core (the link's own keep-alive), write a new image into the core's flash, and read the core's console log. A locked device's rules are not weakened: the supervisor cannot turn developer mode or any key or trust setting on, and it writes only images the core's own boot chain still verifies (plan1.md, plan3.md).
- **Rescue ladder** (what the user sees, nothing else on screen): the link heartbeat stops -> the display VM keeps the last frame and shows a small "OS not responding" strip -> Reset -> Power cycle -> Restore (flash the core's image from the app's own store, then boot). Nothing here needs the phone's USB.
- **Full screen:** the sink draws at the phone's real size (a virtual panel as large as the phone needs; plan11 notes this is a board-file change), using the new default shell's UI scale (1x to 3x, plan1.md D20), portrait first.
- **Network:** the OS already runs on wired Ethernet in the VM build (`purr_net_eth.c`); the app gives the emulator's user-mode network access to the phone's network (outbound; port forwards for inbound if ever needed). No radio is emulated: "Wi-Fi" in the OS is a switch over that wire, as in the VM today.
- **S3 then P4:** one chip-neutral adapter contract (frames, transfers, link), as plan11 advises. PURR OS has no P4 target yet, IDF 5.3.5 treats it as a preview target and P4 QEMU support is unverified, so the P4 stage is gated on those three, not scheduled.

## What must be proven first (before any app code)
1. **The emulator runs on Android aarch64 at a usable speed**, two machines at once. QEMU needs executable memory for translation; apps may map anonymous executable memory (the runtime does), but this must be tried on a real phone. The fallback is an interpreter (slower). Measure: boot to the home screen, frames per second of the shell, battery use after ten minutes.
2. **One process or two**, and how the manager port reaches VM-D (a socket pair inside the library).
3. **Display path:** VM-D's frames to an Android Surface, and touch/keyboard back, at the phone's size.
4. **Network through user-mode NAT** from inside an app (no root, only the INTERNET permission).
5. **P4:** whether any QEMU build runs it (`qemu-system-riscv32 -machine help`, as plan11 notes), and a PURR OS P4 target. Until then, S3 only.
6. **Distribution:** sideloaded; "somewhat Google compliant" (owner): no code downloaded and executed outside what the app ships and what the OS's own signed update chain installs, targets a current API level, no privileged permissions. The OS images inside the app are the signed release images; the app does not weaken the locked-device rules.
7. **Licences:** QEMU is GPL 2; shipping it in an app has source-offer duties; the licence is per component (THIRD_PARTY.md) and the emulator project is the owner's.

## What 1.2 must provide (so this plan can start on a finished OS)
- The **new default shell** (plan1.md D20) with **UI scale 1x to 3x** and layouts that work at phone sizes, not only 320 x 240.
- The **sink profile** (plan11) and the link, built.
- An **S3 core build with no display** (no panel, no touch, no keyboard) that boots and idles on the link: partly there (headless VM kernels), to be made a named profile.
- The **supervisor** firmware is new work of this plan.
- The companion app (plan1.md D16) and this app may share the Kotlin Multiplatform base; they are separate apps unless the owner says otherwise.

## Phases (proposed)
| Phase | What | Gate |
|---|---|---|
| 0 | The proofs above, on a real phone, with the existing single-VM emulator | numbers in this file |
| 1 | One VM (core + built-in display) full screen in an app, with network | boots to home, usable |
| 2 | Two VMs and the link; display VM draws at phone size | home screen drawn by VM-D |
| 3 | Supervisor and the manager port: reset, power, heartbeat, rescue ladder | a hung core is recovered with no cable |
| 4 | Restore: flash the core's image from the app | a wiped core flash comes back |
| 5 | The P4 switch | gated on proof 5 |

## Open (owner)
- One app or two with the companion app; the name of the app; where the OS images and the user's data live on the phone (the core's flash is a file) and how it is backed up.
- Keyboard: the phone's on-screen keyboard to the OS, or the OS's own on-screen one.
- Whether the user ever sees the second VM (a "service" screen) or never.
- Multi-window or split-screen behaviour on the phone (the app is one full screen).

## Status
| Phase | State |
|---|---|
| 0 to 5 | not started (after 1.2) |
