# PURR OS 1.2: transparency report

**Status of this page: draft for 1.2, to be finished and checked at release time.** Lines marked **(confirm at release)** are the ones that depend on what has been run on a device by then. Nothing here is a promise about the future; it says what is true today and where the rest of the story is written down.

This report exists so that anyone can see, without having to ask, what PURR OS is made of, what it does when things go wrong, what we changed in other people's work, which mistakes we made on the way from 1.1 to 1.2, and what is still unproven. It is written in the same plain way as the [README](README.md), and the credits it refers to are in [Special thanks and credits](README.md#special-thanks-and-credits).

## 1. The state of the OS

The README uses three words for how far a piece has got, and this report uses the same three:

| Word | Meaning |
|---|---|
| **Tested on the host** | The C host tests and the Python tests pass on a development computer. |
| **Compiled** | It builds for the chip. It has not necessarily run. |
| **Run on a device** | It has been seen working on real hardware, and the board is named. |

**Boards in 1.2:** the LilyGO T-Deck Plus (the reference board), the Waveshare ESP32-S3-ePaper-1.54, and the Heltec V3 node. The PURR OS Mini (the CYD 2.4C remote display client) is built and signed but has never run on hardware, so it is not part of 1.2.

| Piece | T-Deck Plus | Waveshare 1.54 | Heltec V3 node |
|---|---|---|---|
| Boot chain, signed images, recovery | run on a device | a board file and partition table exist; what has run on the board **(confirm at release)** | see `plan9.md` for what was run on the bench **(confirm at release)** |
| The iPod shell and the shared screens | run in the emulator; the device test for 1.2 is part of the release **(confirm at release)** | compiled; the four-shade menu is shown in the host renderer first **(confirm at release)** | no screen |
| The fast e-paper driver | not applicable | run on the owner's V2 board (2026-12-06): drives the panel; a standard-to-fast switch fault is being fixed **(confirm at release)** | not applicable |
| Light sleep and the power policy | policy host-tested; light sleep is not defaulted on until measured **(confirm at release)** | not yet | not yet |

**Tried on the Waveshare V2 only.** The fast display driver has been tried on the Waveshare ESP32-S3-ePaper-1.54 **V2** only. It is on by default for that board, with the escape hatches in section 2. We cannot say how another panel revision reacts.

## 2. How the OS handles certain situations

The full tables are in the README, in [What happens when something fails](README.md#what-happens-when-something-fails) and [How security works](README.md#how-security-works). In short:

- **A bad update or a bad boot.** Every download is checked against its size and SHA-256 and read back before anything is erased. A failing slot is counted, and the boot ladder moves from the kernel to KittenOS to the recovery loader after three tries each. The recovery loader can reinstall over Wi-Fi.
- **A withdrawn release.** The publisher marks it withdrawn in the manifests; devices stop offering it and tell anyone running it.
- **A driver that stops the device.** It is set aside on the next start and listed in Device Manager; the drivers that ship with the system (display, touch, keyboard) are never set aside.
- **A bad signature.** In `warn` mode the device boots and records a warning; in `enforce` mode the slot is refused and the device falls back.
- **A locked device.** A device that is dev-locked is never weakened from the device itself; there is no setting that undoes it.
- **Permissions.** An app asks for what it needs, and the user is asked (Allow always, Just once, or Don't allow) before it can use it. The 1.2 shell redraws the question in the iPod style; the safe answer is meant to be selected first **(confirm at release)**.
- **A screen that looks wrong (fast e-paper mode).** The driver gives up on its own if the panel stops answering or a frame fails, and drops to the standard mode with a message. A boot key held at power-up forces the standard mode whatever the setting says. One tap in Settings > Display goes back to standard. The warning of the driver's authors is shown where the choice is made: *use at your own risk; custom waveforms and high refresh rates may cause permanent image retention or panel damage; long-term panel life has not been validated.*
- **Power.** The device sleeps the screen after the timeout; light sleep is a switch that stays off until it has been measured on a real unit. We measure with the battery gauge over a fixed time, which is coarse, so only large differences are counted.

## 3. The open policy

- **Licences.** PURR OS is free software under the GNU General Public License, version 3. The Android 2.2 style shell is Apache 2.0, out of respect for the Android Open Source Project. **Every component carries its own licence and we never assume one:** the per-item list is [THIRD_PARTY.md](THIRD_PARTY.md); a licence we cannot see is asked about before anything is used.
- **How other people's work is taken in.** A library is copied in **unchanged first**, in its own commit, with its licence, its copyright lines and its authors' names untouched, and a file saying where it came from (`UPSTREAM.md`: address, commit, date). Anything we change goes in a patch list next to it (`PURR-PATCHES.md`) and into its own commit, so a plain `git diff` against the original shows exactly what is ours. Where a fix could help the original project, we offer it to them.
- **Credit.** Everyone whose work is used or who taught us something is on the credits wall with their name or handle, their project, a link to more of what they do, what we took and under what licence. If a credit is wrong or missing, tell us and it is fixed. A person is credited with what they have published about themselves, no more.
- **Keys and secrets.** Private keys and passphrases are never in the repository, in a script, in a commit message or in a plan; a passphrase is given to one signing command at a time. The devices hold only public keys. In November 2026 the signing keys were rotated (boot, developer and hub keys are now numbers 3, 4 and 5; release 1.1 was signed with them; the old keys 1 and 2 are deprecated, not revoked). Revoking them is the open last step, recorded in `plan3.md`.
- **Reports.** If something breaks, or is not credited properly, say so; every release lists the bugs found since the last one (section 5).
- **Names and numbers.** A release that has been tested stays exactly as it was tested. The owner names the version numbers. For 1.2 the core (kernel, KittenOS, loader) is 1.2; apps and system services keep their own numbers and patch notes.

## 4. How the developer modes are triggered

(Written from [SECURITY.md](SECURITY.md) sections 6.1 and 6.2; check them there for the exact rules.)

- **Development mode** is off by default and never goes below `warn`. It is switched on by an administrator who confirms at the keyboard, or by a configuration baked in before flashing. It shows on the boot menu (`DEVELOPMENT MODE`), in the handoff and in the secure status, and the secure status then reads **DEVELOPMENT** instead of **GENUINE**.
- **What it allows.** It relaxes `enforce` to `warn`, nothing further; a development server on the local network can supply the system; and **unsigned apps** may run if the separate switch is on. Such an app is marked `UNSIGNED (developer mode)` on the Apps page and runs with the same permissions as any other app. Development mode is **never** allowed to touch modules, drivers or the kernel's own trust.
- **Dev-locked is final.** A device whose signed trust block locks developer mode out can never be put in it again. Loosening anything without development mode needs the owner's key.
- **Changes to the trust state** (replacing a key, changing the mode) are signed requests once the mode is `warn` or `enforce`, and verification can only be turned on if the key bag holds a valid key for each role, so nobody can lock themselves out by accident.
- **Sideloading.** Apps reach a device through the Developer Portal or the Store, both under the rules above; neither is a way around them.

## 5. What we modify in other people's work

This is the whole list. If something is not on it, we have not changed it.

| Item and author | What we changed | Why | Temporary? |
|---|---|---|---|
| **esp32-ws154** (kuslota, MIT): the fast e-paper display library | Patch 1: the component manifests ask for ESP-IDF 5.3 or newer instead of 5.5. Patch 2: a version guard around a per-transfer SPI clock field that ESP-IDF 5.3.5 does not have | so it builds on the ESP-IDF 5.3.5 that 1.2 ships on | **Yes**, both are removed at the ESP-IDF 6.1 bump in 1.3 |
| **Liberation Sans** (Red Hat, Google's Arimo, SIL OFL 1.1) | Rendered once into fixed-size bitmap fonts (`PurrOS/main/ipodfonts/`), named `ipod_font_*` | the firmware needs bitmap fonts; the TrueType files are not in the repository | No |
| **Roboto, Noto Emoji** (SIL OFL 1.1) | Subset; hinting removed; Noto Emoji fixed to its regular weight | size | No |
| **Space Grotesk, Space Mono, Source Sans 3** (SIL OFL 1.1) | Rendered into fixed-size bitmap fonts | the firmware needs bitmap fonts | No |
| **Android 2.2 icons** (Android Open Source Project, Apache 2.0) | Each resampled once, offline, to the size the shell draws it at, and renamed | no scaling on the device | No |
| **micro-ecc** (Kenneth MacKay, BSD-2-Clause) | The curves other than P-256 are switched off | size | No |
| **MiniWin** (John Blaiklock, MIT) | One include line | a PURR hook | No |
| **QEMU** (Espressif's fork, GPL-2.0) | Our device models added (ESP32-S3 SPI, I2C, analog master, ADC, GPIO, a socket bridge); source offered with every emulator build | so the emulator can run the OS | No |
| **windows-10-mobile-lvgl** (Felix Biego, MIT) | Nothing: its images are used unchanged, as **placeholder art** | its Windows and Lumia imagery is Microsoft's, not Felix's to license; it is to be replaced | **Yes**, replaced by our own art |

## 6. Bugs and mistakes between 1.1 and 1.2

Collected from the git log and the plan files; each says what it did and what happened to it. (The log has the rest; this is the list a reader of the release notes should see.)

- **The emulator crashed under load.** QEMU's re-entrancy guard rejected accesses that arrived while a device model had let go of the emulator's global lock, and the firmware saw that as a crash. We first suspected the firmware; the cause was in the emulator, and in the way we were running it (overlapping runs sharing one temporary folder had muddied the diagnosis). Fixed by switching the guard off for the two affected device models (I2C and SPI); recorded in the emulator documentation.
- **The Heltec node's loader overflowed its heap.** Fixed: the module's variable size now comes from a purrstrap trailer that is left out of memory, and file reads use per-file buffers.
- **The built-in Store could have overflowed an app already embedded in a device.** A struct that the Store app and the kernel share was about to grow. Reverted in favour of a new state and a field that already existed, so old and new Store apps keep working together.
- **A screenless build broke.** A Store change called the graphics library, which headless boards do not have. Guarded for colour-display boards only.
- **Apps: scans and installs shared a buffer**, and **a failed vouch check was remembered as "no"**. Both fixed.
- **The Mini (CYD) had random touches** (fixed by a touch filter) and **its desktop crashed on the second open** (the desktop now starts by a restart).
- **A gamepad driver needed debouncing**, and a lock-screen chip and battery display had mistakes. Fixed.
- **The new iPod shell's first run in the emulator showed invisible rows**, because a width was read before the layout had run; and **the back control on the lock screen returned to the home page without asking for the password**. Both were found in the shell's first emulator run, in a pre-release build, and fixed before any release: back does nothing on the lock screen.
- **A 1.1 boot check misread** a line when the serial dump header landed inside it. Fixed with the 1.1 release.
- **The build tool on Windows**: two compiler and path problems found when building the system from source. Fixed.
- **The Waveshare's first flash showed a blank screen.** The board file did not include `sdkconfig.h`, so the setting that tells the kernel not to open the panel's SPI bus was undefined; the kernel opened the bus, the fast driver found it taken, failed, and the safeguard dropped to standard and then gave up. Found on the first flash (2026-12-06), fixed with the include, and the safeguard behaved as designed. A check for the same mistake in the other board files is on the list.
- **Switching the Waveshare from standard to fast left parts of the screen wrong until a reboot** (reported from the owner's own test of the driver). A fix is built (one mode per picture, and the panel restarts on every mode change); it has not been tried on the board yet.
- **Still open or unproven:** the signing-key revocation step (plan3); light sleep on hardware; the fast e-paper driver beyond the V2 board; the Mini on real hardware; any build that was only compiled. The plans list each with what has and has not been tried.

## 7. What is not done and what is risky

- The fast display modes drive the panel with custom waveforms. They are the authors' own words above: use at your own risk. They are on by default on the Waveshare board by our choice, with the safeguards of section 2.
- Light sleep is off until it has been measured.
- Some pieces are only compiled or tested on the host; the table in section 1 says which, per board.
- ESP-IDF 6.1 is staged for 1.3. 1.2 ships on 5.3.5, so that everything tested stays valid. Developers building for 1.2 should expect the toolchain to change in 1.3.

*Corrections and questions are welcome; if something in this report is wrong, it will be fixed and the fix noted here.*
