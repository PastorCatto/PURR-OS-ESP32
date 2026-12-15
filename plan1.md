# plan1: boot chain, per-image signature trailer

**Source of truth for this work.** Re-read this file after any context compaction before doing
anything. Update the Status table and append to the Session log as work happens, and before a
compaction dump everything new that is not already here. If this file and the code disagree,
find out which is right and fix one of them in the same step.

Last updated: 2026-10-25. Nothing in this plan is committed. **The new bootloader, boot package
and signed slots are running on the T-Deck Plus** (full flash done, see Hardware results below).

## Goal

The bootloader launches `kernel`, `kittenos` and `loader` after only a shallow check (first byte
is `0xE9`). Make it verify a real PURR signature on each, with the `off`/`warn`/`enforce` policy
from `bootloader/SPEC.md` section 6, and report the result in the handoff. Then SECURITY.md's
main gap closes.

## Design (decided)

**Trailer, not header.** These slots are real ESP-IDF app images and the stock loader needs the
ESP magic at partition offset 0, so the PURR header cannot go first.

- The signature lives in the **last 4096 bytes (one sector) of each partition**: a verbatim copy
  of the signed container header that the release file (`.cat`/`.kitt`) already carries, then
  `0xFF`.
- The ESP image (the container's payload) stays at offset 0, untouched.
- Container facts: `purr_image_header_t` is 173 bytes; `header_size == payload_offset == 173`
  for everything `purrstrap` builds (`purrstrap/lib/image.py` `make_image`).
- Verification treats the partition as the container it was cut from: header bytes come from the
  trailer, payload bytes from partition offset 0. The ordinary `purr_image_verify()` then does
  the rest (chip, type/role, version floor, key, revocation, payload hash, signature).
  Implemented in `PurrOS/components/coreos/src/purr_trailer.c` (virtual reader).
- Max image size per slot = `part_size - 4096`.
- The partition decides what it may hold, not the header: kernel = `PURR_IMG_MODULE` +
  `PURR_MOD_KERNEL`; kittenos = `PURR_IMG_RECOVERY`; loader = `PURR_IMG_MODULE` +
  `PURR_MOD_LOADER`. All boot-role keys (`purr_role_may_sign`).
- `PURR_V_BAD_MAGIC` from the trailer verifier means "no trailer" (slot flashed straight from a
  build); anything else means a trailer that is present and wrong.

**Full payload hash, not "sign IDF's appended digest".** The earlier pitch bound the signature to
the SHA-256 that IDF appends to every app image, to avoid hashing ~1 MB at boot. Decided against
for the first cut: it would depend on IDF's loader verifying that digest, which has not been
checked in 5.3.5, and reusing `purr_image_verify` unchanged is host-testable. Cost: software
SHA over the image in the bootloader (estimate 100 to 400 ms for ~1 MB, not measured). Revisit
as an optimization once measured (digest binding, or the hardware SHA block).

**Policy** (`secure_mode` from `purrcfg`; `SECURE_OFF_ONCE` treats it as `off` for this boot):

| Slot result | off | warn (default) | enforce |
|---|---|---|---|
| verified | boot | boot | boot |
| not verified (including no trailer) | boot | boot, warning recorded | slot unusable (falls down the ladder); usable only if `IGNORE_ONCE`, with warning |

- `IGNORE_ONCE` and `SECURE_OFF_ONCE` are consumed (cleared) this boot, before the jump.
- Default stays `warn`, so the dev flow (`idf.py flash` of raw images) keeps booting with a
  warning.
- Every path is gated, including `FORCE_RECOVERY`/`FORCE_LOADER`/`CONTINUE_INSTALL` and the
  boot menu's choice: a final check on the slot actually being launched.
- The boot package's menu must not offer a slot that fails the same predicate in `enforce`.
- **Known risk:** `enforce` with unsigned slots gives "no bootable app found" and a reset loop
  (`boot_fail_count` keeps climbing). The `bootloader/SPEC.md` open question (wait vs halt)
  decides this; do not default release builds to `enforce` until the writers sign every slot.

**Handoff state precedence** (`bootloader/SPEC.md` section 7): `FAILED_WARNED` (chosen slot
failed but policy let it boot) > `AUTO_REINSTALL` > `FORCED_RECOVERY` > `VERIFIED` (chosen slot
verified; `key_id_used` = its key) > `CONFIG_DEFAULT` > `UNCHECKED`.

**Writers** (all must write the trailer after the payload; each already erases the whole slot
first, so the trailer sector is clean):

- `PurrOS/main/commands.c` netinstall, around lines 1000-1060 (kernel, loader; bootpkg writes
  the whole container and is NOT part of this change).
- `PurrOS/main/recovery_loader.c`, `install_kittenos()` around line 365, and the component
  installer around line 564.
- Each: check `payload_size <= slot->size - 4096`, write the header copy at
  `slot->size - 4096`, read it back and compare.
- `purrstrap`: a way to produce a flashable slot image (payload, `0xFF` padding, trailer) for
  development flashing with esptool.

## Status

| # | Item | State |
|---|---|---|
| 0 | Ladder spec matches code; handoff written (bootloader) and read (kernel, `purrcfg` command); `bootpkg` 56 KB, `purrcfg` moved to 0xD000, `nvs` 16 KB; mmap fix; one shared bootloader component for `bootloader/`, `PurrOS/`, `Kernel/` | done, uncompiled with IDF, untested on hardware |
| 1 | `purr_trailer.h/.c` (shared verifier) | done, host-tested |
| 2 | `test_trailer.c` host test (42 checks) | done, passes |
| 3 | Bootloader: `purr_slotverify.c/.h` (aligned flash reader, key bag) | done, compiles; not run on hardware |
| 4 | `purr_boot.c`: policy, flag consumption, `purr_slot_usable()`, final gate, handoff VERIFIED/FAILED_WARNED + key id | done, compiles; not run on hardware |
| 5 | `purr_bootpkg_run`: menu takes the same predicate | done, compiles |
| 6 | Writers write + read back + verify the trailer: `main/purr_slot_trailer.c/.h` helper; `net_install` (commands.c), `install_kittenos` and `fetch_and_install_module` (recovery_loader.c); the loader's "already good" checks for kernel/kittenos now also require a valid trailer unless `secure_mode` is off | written; compile check pending (PurrOS build) |
| 7 | `purrstrap coreos slot-image` (whole-partition image with trailer, sizes from the board CSV) | done; checked end to end with the real boot key and the C verifier (ok / bad-hash / no-key on tampering) |
| 8 | Specs: `bootloader/SPEC.md` sections 2.1, 3.1, 6, 7; `SECURITY.md` (section 4.1, tables) | done; `PurrOS/SPEC.md` mention still todo |
| 9 | Full firmware builds (PurrOS tdeck_plus full/recovery/minimal built; Kernel/ not built); hardware checks | PurrOS builds done; first hardware boot done (below); remaining checks listed below |

## Findings from the first real IDF build (2026-10-25)

- **CMake and Ninja** are not installed by IDF's `install.sh` on macOS (it expects Homebrew,
  which Intel Macs no longer have). Fixed with `python tools/idf_tools.py install cmake ninja`
  from `~/esp/esp-idf-v5.3.5` after `. ./export.sh`; they live in `~/.espressif/tools`.
- **`CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE` is a hex option.** `16` meant `0x16` and failed
  IDF's multiple-of-4 assertion. Now `0x10` in all three `sdkconfig.defaults`.
- **IDF wipes the whole RTC retain block** (custom area included) at the end of
  `bootloader_utility_load_boot_image()` if its CRC is invalid, which it is on a cold power-on.
  A handoff written before the jump would have been erased on cold boots. `purr_handoff_write()`
  now makes the block valid first (reset + CRC update when the reboot counter is 0), then writes
  `custom`. `CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_IN_CRC` must stay off (a `#error` checks it);
  the custom area is outside IDF's CRC, so no reseal is needed after writing it.
- **The RTC API guesses held:** `rtc_retain_mem_t.custom` is a `uint8_t[]`;
  `bootloader_common_get_rtc_retain_mem()` is usable from the app (IDF's own test app does).
- **Bootloader size:** the committed bootloader was already 32,688 bytes against the 32,768
  limit (80 bytes free). With the trailer verification and handoff it was 34,400. Setting IDF's
  own bootloader log level to WARN (`CONFIG_BOOTLOADER_LOG_LEVEL_WARN`) while the PURR files
  override back to INFO (`#define LOG_LOCAL_LEVEL ESP_LOG_INFO` at the top of each of their .c
  files) brings it to **32,336 bytes, 432 free**. That is almost nothing: the next bootloader
  feature will need the partition table to move (or software SHA replaced by the hardware/ROM
  SHA, which is also much faster). The bootloader already uses `-Os`.
  **Side effect:** IDF's own INFO lines (for example "Loaded app from partition at offset ...")
  no longer print; the PURR lines (`purr_boot: PURR OS bootloader`, `booting app slot N`,
  `slot @0x...: ok`) still do.
- The layout has no spare room before `kittenos` at 0x20000: table 4 KB, nvs 16, purrcfg 8,
  otadata 8, phy_init 4, bootpkg 56 = 96 KB exactly. Growing the bootloader means shrinking or
  dropping something (`otadata` is the candidate: the PURR bootloader ignores it, but
  `esp_ota_set_boot_partition` in netinstall needs it today).
- Scratch build dirs (outside the repo): `.../scratchpad/blbuild` (bootloader, tdeck_plus),
  `hbuild` (the committed bootloader, for comparison), `posbuild` (PurrOS tdeck_plus-full).

## Hardware results (2026-10-25, T-Deck Plus, first boot after the full flash)

Flashed (all hash-verified): PURR bootloader at 0x0 (32,336 bytes), new partition table at
0x8000, signed boot package at 0x12000, KittenOS (recovery profile) at 0x20000, the full OS in
`kernel` at 0x1A0000, the recovery loader (minimal profile) at 0x380000, each slot image with
its signature trailer. `nvs`/`purrcfg`/`otadata`/`phy_init` area (0x9000..0x20000) erased;
`root`, `netrec`, `ui_assets` untouched. Signed with the boot key (id 1). Images and slot
files are in the session scratchpad `.../scratchpad/flash/` (not in the repo).

Boot log, in order: `purr_boot: PURR OS bootloader`; `secure_mode: warn`; `bootpkg 0.1.0 loaded
(key id 1, ok)`; boot menu drawn (`BlackDeck+ (tdeck_plus)`, secure boot HW off); `slot
@0x1a0000: ok`; `booting app slot 0`; the full OS ran (`internaldirtytrailer-5`).

- **Trailer verification works on real hardware** (signed kernel slot verified).
- **Measured cost: about 2.0 s** at first (menu "booting the chosen slot" at 4873 ms, `slot ...
  ok` at 6857 ms). A timing build split it: 328 ms flash reads, about 1300 ms software SHA-256
  (the bootloader runs at 80 MHz), about 250 ms the signature check. **Fixed in `plan3.md` item 2:
  hardware SHA plus 4 KB read-ahead brings it to 656 ms.**  (My guess that hashing was a small
  part, and that the hardware SHA would also save bootloader space, was wrong on both counts:
  hashing was most of it, and the software SHA stays linked for the header hash.)
- Expected one-off noise: `phy_init: failed to load RF calibration data` (erased nvs), and
  `drivers: hello_driver.cat ... built for driver bus ABI 0` (a stale file on `root`).

Still to check on the device (needs the keyboard):
- [x] (2026-10-25, hardening) rollback: an older validly signed kernel is flagged `below-version-floor` in warn mode (`plan3.md` item 3).
- [x] `purrcfg` in the text shell shows the handoff as `verified` (2026-10-25, user-confirmed on the T-Deck Plus): the bootloader writes it and the kernel reads it back.
- [ ] `reboot recovery` boots the recovery-profile KittenOS from the `kittenos` slot (and that
      it verifies); `reboot loader` boots the loader.
- [ ] Menu: pick KittenOS and "internet recovery" from the boot menu.
- [ ] A tampered slot (flip a byte in flash) shows `FAILED_WARNED` in `warn`, and is refused in
      `enforce` (set `secure_mode` via a signed request / `IGNORE_ONCE`).
- [ ] Failure ladder: seven power-cycles before the OS marks healthy escalates to the loader.
- [ ] `net_install kernel` / the recovery loader write a working trailer (not exercised yet).

## Hardware / build checklist (earlier, now mostly done)

- [ ] Delete cached `sdkconfig` in each build dir (new RTC and log defaults do not apply otherwise).
- [x] Bootloader builds and fits (432 bytes free). Still to see on a device: `purr_boot: PURR OS bootloader` in the log.
- [x] RTC API: `custom`, size option and `get_rtc_retain_mem` verified in the IDF source.
- [ ] The app side links `bootloader_common_get_rtc_retain_mem` (PurrOS full build in progress).
- [ ] `purrcfg` shell command prints a handoff.
- [ ] Reflash: bootloader, partition table, bootpkg region; erase `nvs`; `purrcfg` resets to defaults.
- [ ] Signed slot boots `VERIFIED`; unsigned slot boots with a warning in `warn`; unsigned
      slot is refused in `enforce`; tampered byte in the image fails.
- [ ] Measure verify time at boot.

## Open decisions

- `enforce` with nothing bootable: reset loop vs halt vs serial prompt.
- Digest binding as a speed optimization, once the cost is measured.
- Whether to also sign `purrcfg` trust fields (separate follow-up, see SECURITY.md section 11).

## Commands

- Host tests: `cd PurrOS/components/coreos/test/host && IDF_PATH=$HOME/esp/esp-idf-v5.3.5 python3 run.py [name-filter]`.
  Baseline before the trailer work: 17 test files, all pass.
- IDF: `. ~/esp/esp-idf-v5.3.5/export.sh` (v5.3.5 installed at `~/esp/esp-idf-v5.3.5`).
- Standalone bootloader build (from `bootloader/SPEC.md` section 6): `idf.py -B build_<board> -D SDKCONFIG=... -D IDF_TARGET=... -D SDKCONFIG_DEFAULTS=... build`; flash only
  `build_<board>/bootloader/bootloader.bin` at `0x0`.

## Facts worth keeping

- Signing keys: `signing_keys/boot.key`, `developer.key` (encrypted, gitignored). The old keys
  were deleted. The passphrase is not stored in any file.
- Working tree has about 90 files of CRLF churn from the Windows to Mac move; do not commit it
  blindly.
- Notes from earlier this session: `BOOTLOADER_SESSION_NOTES.md`, `SECURITY.md`,
  `UI/DISPLAY_NOTES.md`. Display plan: `plan2.md`.

## Session log

- 2026-10-25 (later): trailer verifier, host test, bootloader slot verification and policy written
  and compiled. IDF installed (cmake/ninja gap fixed). Found and fixed the RTC hex-size and
  cold-boot wipe problems. Bootloader size handled with WARN log level. Writers, purrstrap,
  specs still to do.
- 2026-10-25: design settled with the user (trailer approach approved); full-hash decision made
  by me, user not yet told in detail. `purr_trailer.h/.c` written.

## Boot screens redesign (2026-10-27)
Decided with the user: one minimal frame for every boot screen. Cat's-eye mark, letter-spaced "PURR OS" wordmark, board
and version line; the entry rows in the middle (menu only); a thin progress bar low on the screen with one line of text
above it (stage and percentage, or the countdown and "any key stops"); the small status chips UNDER the bar. The bar is
always in the same place: it fills while something is verified or installed and drains while the menu counts down. Chips:
policy (ENFORCE / WARN / OFF), SIGNED, HW secure boot (only when on), input (kbd ok / NO KBD, or BOOT / PWR on e-ink);
DEV MODE is a filled amber chip. The sign-in-screen idea and the Lumia theme mockups were dropped (the OS already has its
UI; boot only complements it).
- Done: `bootpkg/src/pkg_ui.c/.h` (the look, hw_fill/hw_text only, 320x240 and 200x200 layouts), `pkg_main.c` menu rewritten
  on it, "Starting <slot>" hand-off screen, `purrstrap` builds it with `-DPKG_VERSION`. Package ~5.8 KB of 32 KB.
  Host renderer of the REAL code: `tools/boot/render_real.py` (PNGs in `out/boot-preview/`); `tools/boot/preview.py` is the
  original mockup. Ran in the VM (signed package loads, menu counts down, kernel boots); the look itself was checked on
  rendered PNGs, not on the VM screen.
- Done later the same day: (1) **verification progress**: bootloader services version 3; while it verifies the slots the
  bootloader calls the package's entry with `nparts < 0` (purr_abi.h, "a progress call"), only to a package whose version is
  0.2 or later; the package brings the display up on the first call and the menu continues on the same frame without
  clearing it. The bar steps per slot ("Verifying Kernel" 0 %, "Verifying KittenOS" 50 %, "Verified" 100 %); inside a slot
  there is no progress (`purr_slot_verify` is one call). Skipped on the e-ink board (each refresh takes seconds).
  (2) **re-install progress** in the recovery loader: `main/recovery_screen.c` compiles `bootpkg/src/pkg_ui.c` against the
  kernel display; stage line, bar by component (3 steps) plus bytes of the download in progress (new
  `purr_fetch_set_progress` hook in the kernel fetch code), RECOVERY / WIFI / SIGNED chips, a FAILED chip on halt.
  (3) **kernel start screen**: after the display is up the kernel shows the same frame with stage lines (starting services,
  network, preparing the shell, "Hold space: text shell", starting PURR OS) instead of log text; the text console returns
  for a text login, the space-bar escape, or a fallback from the graphical shell (which now also unmutes it).
  The bootloader is built in `out/boot_tdeck_plus` (the old `bootloader/build_*` folders came from Windows).
- Checked: host-rendered PNGs of the real code (T-Deck Plus and the 200x200 e-ink layout); all three boot packages build;
  bootloader, full, minimal (loader) and recovery profiles build; the VM boots through bootloader -> package 0.2.0 ->
  verification -> menu -> kernel screen -> automatic sign-in -> LVGL. NOT checked: how it looks on the VM or device screen,
  and the re-install screen has not run (it needs the recovery manifest server and a forced recovery boot).
- Still open: accent follows the OS accent (needs it stored in purrcfg; amber for now); a Montserrat subset for the
  wordmark (the pixel font differs from the shell's type); the display module re-initialises the panel at kernel start, so
  there can still be a brief blank between the package's hand-off and the kernel screen; progress inside a slot's
  verification; the image script patches only bootloader, package, kernel and trust block (loader and KittenOS slots keep
  the old builds, so the new re-install screen needs those two slots rebuilt into the image to be seen).

## KittenOS internet recovery: first-run setup (OOBE) (2026-10-27)
Decided with the user: the recovery experience is one wizard in the existing LVGL UI (W10M theme, the Settings app's own widgets,
now shared as `PurrOS/main/purr_w10m_widgets.c`), in two parts because recovery has two stages. Minimal: no header, no step
counter, one accent title and the page's controls.
- **Part 1, recovery loader (no filesystem):** (1) "Uh-oh, something went wrong. We need to recover this device." with the reasons
  the bootloader flagged, OK; (2) connect to Wi-Fi (scan list, a remembered network connects without a password, wired skips); (3) "The legal stuff & cool people" (legal and credits), a plain
  text file that is NOT built into the firmware: the loader has no filesystem, so it downloads `OTA/legal.txt` from the recovery
  server next to the manifest once Wi-Fi is up (lines starting with # are editor notes; if it cannot be fetched the page says so and
  carries on), and the installed system keeps it as `/etc/legal.txt` for Settings > About; (4) "Okay, getting this sorted out":
  progress while the restore runs. Restore everything (kernel too) when the reasons say the system cannot be trusted
  (`purr_reason_needs_full_restore`), otherwise only PURR OS.
- **Part 2, KittenOS first boot (has a filesystem):** pick a colour (accent grid + dark/light, restyles live), the account (replaces
  the text first-time setup), date and time, done. The rest of the system keeps installing in the background (a line and a thin
  bar in a small header) while the user answers; Finish waits for it, then restarts into PURR OS.
- **Reasons from the bootloader:** `purr_handoff_t.recovery_reasons` (PURR_RR_*: UNSIGNED, ALTERED, DAMAGED, ROLLBACK, REPEATED,
  NO_SYSTEM, REQUESTED, CONFIG, SYSTEM) in `purr_abi.h`; wording and the verify-result mapping in `purr_reason.c`;
  `purr_handoff_set_reasons`. Host tests: `test_reason` (34 checks) and `test_cfg` pass.
- **Done:** `purr_oobe.c/.h` (the pages, platform actions behind `purr_oobe_ops_t`, slow work as polled jobs), `legal.txt`,
  `purr_reason`, host LVGL renderer `tools/lvgl_host/render.py` (real LVGL 9.2 + the real theme and widgets + the real OOBE pages,
  PNGs in `out/lvgl_host/`; Settings now uses the shared widgets and the full firmware still builds).
- **Not done (needs approval of the look first):** the bootloader filling in `recovery_reasons` (purr_boot.c: slot verdicts, ladder,
  request, no system, config) and `purr_handoff_write`; the loader running this wizard (LVGL + theme in the minimal profile, real Wi-Fi
  scan/connect/remember, restore as a polled job reporting progress, replacing `recovery_screen.c`'s drawing); KittenOS first boot running
  part 2 (account creation job, the background stage-2 install as a job, restart); the loader's LEGAL job (fetch `legal.txt` beside the manifest, cap 16 KB), the restore also installing it as /etc/legal.txt,
  Settings > About > Legal reading /etc/legal.txt; the accent saved in purrcfg so the boot screens can follow it. None of it has run
  on the VM or a device.

### Update (same day): FRESH, reasons from the bootloader, tone
- **`PURR_CFGF_FRESH`** (purrcfg flag, bit 9) is ON BY DEFAULT: `purr_cfg_defaults()` and purrstrap's initial purrcfg
  (`keys trust-block`; `--installed` leaves it off, used by `tools/vm/mkimage_dbg.sh` because that image holds a working
  system). Meaning: "never reached a healthy boot of the full OS". Cleared only by the full OS in `purr_mark_boot_healthy`
  (not by the bootloader, the loader or KittenOS, so it survives the whole install). With FRESH set and no usable system the
  bootloader flags `PURR_RR_BLANK` and the loader's first page reads "Hi there, first time? This is a network install..." instead
  of "Uh-oh, something went wrong." (`purr_reason_is_first_run`: BLANK with no sign of damage or tampering).
- **Bootloader now fills `recovery_reasons`** (purr_boot.c `recovery_reasons()`): damaged / unsigned / altered / rollback from the two
  system slots' verdicts, NO_SYSTEM, BLANK, REPEATED (the failure ladder), REQUESTED (FORCE_LOADER or the boot menu's pick),
  CONFIG. Only computed when the loader is the slot being launched (it verifies the slots, so it is skipped on normal boots).
  `purr_handoff_write` takes the reasons. Builds; a normal boot in the VM is unchanged; the loader-launch path (the reasons
  themselves) has NOT been run: it needs a device or VM with the system slots erased and a key press at the boot menu.
- Copy is casual ("Let's get you connected", "We'll hop on Wi-Fi...", contractions) and the legal page is titled "The legal stuff &
  cool people". Host tests: the whole coreos suite passes (test_reason 42 checks); purrstrap trust-block and key tests pass (30).

### Update (same day): the wizard is wired in, and a dev server can host recovery
- **Wired in.** The recovery loader (minimal profile) now runs the setup wizard part 1 on LVGL (`recovery_loader.c`, jobs: Wi-Fi scan,
  connect + remember, dev server scan/verify, legal download, restore; `oobe_job.c` is the worker, `oobe_ui.c` the LVGL bring-up).
  KittenOS first boot (recovery profile, no accounts) runs part 2 (`oobe_firstboot.c`: colour, account via
  `purr_login_account_add_first`, date and time, done) while stage 2 installs in the background (`purr_stage2_take_pending` and
  `purr_stage2_step` in commands.c). The text flows stay as the fallback (waveshare e-ink, or LVGL failing). Unattended recovery
  (the ladder) opens on the install page and joins the saved network.
- **Found and fixed: the loader had no screen at all.** Since the display became a loadable module (commit 45c46edc) the loader, which has
  no filesystem, never bound a display ("display did not come up"). `purr_loader_load_drivers()` now loads the baked-in display, keyboard
  and touch modules from memory (`load_relocatable_image` split out of `load_relocatable_file`, verified like any module).
- **Dev server hosts recovery** (`purrstrap dev recovery`, `dev serve`): `/recovery/<file>` (plain names only, no way out of the folder),
  recovery.manifest + modules.manifest generated from the images in the folder (the device's C parser reads them), legal.txt.
  The server now announces itself network-wide every 3 s (`--announce`, 0 = off; limited broadcast plus each interface's), and
  `dev find` listens like a device (try it from another computer on the same AP). Devices (`purr_lan_discover.c`, also used by the
  portal) probe AND listen on the discovery port.
- **Gated by a bootloader flag.** `PURR_CFGF_DEV_RECOVERY` (purrcfg bit 10, `keys trust-block --dev-recovery`): the bootloader honours it
  only in development mode and reports `PURR_SECST_DEVREC` in the hand-off. Only then does the wizard add its extra page (after Wi-Fi,
  before the install): it finds servers, shows name + address + id, checks the server has recovery files for this board
  (`purr_recovery_verify`), the owner taps one and "Use it" (or "Use the internet instead"). The choice is remembered beside the
  saved network (netrec source record) so KittenOS stage 2 pulls from the same server (`purr_recovery_src.c` supplies the manifest,
  module index and legal URLs to the loader and commands.c). Images are still checked against the boot key before anything is written.
- **Checked:** whole C host suite and purrstrap tests pass (dev-recovery tests: manifests, safe names, the server serving only its folder,
  announcements); every profile and the bootloader build (loader 28 % free, KittenOS 23 %, full 14 %); in the VM the normal OS still
  boots, and a forced recovery shows the wizard (bootloader reasons 0x40, 3 drivers loaded from memory, LVGL, theme, "wizard part 1 is up").
  `tools/vm/mkimage_dbg.sh` has SCENARIO=normal|recover|first and DEV_RECOVERY=1; `out/vm-recover-devrec-flash.bin` is the recover image.
- **Not checked:** nothing has been clicked through: Wi-Fi scan/connect, the dev server page against a real server, the legal download, the
  restore itself (it needs a reachable server and writes flash), KittenOS first boot (account, stage 2 background install), the "first
  time?" page end to end (SCENARIO=first). The VM's Wi-Fi is simulated and may not reach the dev server (discovery also probes 10.0.2.2).

### Update (same day): recovery installs only KittenOS; release folder
- **Staged recovery.** The loader no longer restores everything at once. It installs KittenOS plus the boot package (best effort: a
  failure there never stops the restore) and restarts. KittenOS then asks for the account (setup wizard part 2) and installs the kernel
  and the modules in the background (stage 2). `restore_components(include_kernel)`: 0 by default and unattended, 1 only for the
  text flow's F key. The reasons from the bootloader no longer choose the scope.
- **Why a release folder.** The published OTA was stale (kernel 0.6.1, KittenOS 0.2.8, loader 0.1.0, no boot package), so a device
  that recovered from it went BACK to an old system. `tools/release/make_release.py` builds a signed, self-checking release:
  new tdeck_plus images at 1.0.0 (real-device builds out/stdfull, stdmin, stdrec: Wi-Fi, official URLs, no VM/debug flavor), the boot
  package 0.2.0, legal.txt, a recovery.manifest that also carries the other boards' entries unchanged, and the modules release
  unchanged. Output went to ~/Desktop/PURR-OS-release (JumpingJaguar1/ and JumpingJaguar2/ = the two release tags the firmware reads).
- Checked: every manifest entry matches its file (size + sha256); the device's C manifest parser reads the new manifest; each image
  verifies against the boot key. NOT checked: running the real-device images on a T-Deck (the VM runs the VM-flavor builds). Tight:
  the real KittenOS image has 3 % of its slot free, the loader 8 %.

## Recovery app, kitten user, user account control, Security tab (2026-10-27)
Built and compiled (vmrec, stdrec, vmfull); NOT run in the VM or on the device yet.
- The card-stack UI no longer starts in the recovery profile (KittenOS). `main/recovery_app.c` replaces it: W10M theme and
  Settings widgets, "Hi, welcome to recovery.", the bootloader's reasons, Restart / Reinstall (keep data) / Reinstall and erase
  everything (wipes root + saved Wi-Fi, sets FRESH, FORCE_LOADER) / Security.
- KittenOS signs in as a built-in `kitten` standard account (`purr_login_kitten`, uid 254, memory only), never nobody.
- User account control: `purr_login_elevate` (login.c). An administrator's name and password turn the session into theirs until
  the device restarts. Reinstall and erase also open without a password when the system is damaged/missing/repeatedly failing
  (`recovery_gate_open_for`) or there are no accounts; Security always needs an admin.
- Security tab: the only way to weaken the bootloader. "Weaken" = developer mode (relaxes enforce to warn), refused when the
  signed trust block says DEV_LOCKED. Default wipes root + saved Wi-Fi first; "keep my data" needs an "I understand" switch.
  "Restore full security" clears it. `secure dev on` (shell) and the Settings dev-mode switch no longer turn it on.
- Open: VM/hardware run; host test for `recovery_gate_open_for`; whether tighten (`secure relax`) should also move here.

## Hardware crash loop after a restart (2026-10-27, from the owner's serial log)
Log: `cpu_start: Multicore app`, then `Guru Meditation Error: Core 1 panic'ed (IllegalInstruction)`, PC 0x40375d9d,
backtrace 0x40375d9a = `esp_restart_noos` (the same address in all three std builds), then the bootloader and boot menu again, in a loop.
Reading: the previous run called `esp_restart()` from a task on core 1; IDF then resets core 0 first and core 1 last, and core 1 was
left spinning in the final `while (true)` of `esp_restart_noos`. The next app's `start_other_core` (cpu_start.c) only resets the app
CPU if its clock is off, so it was never restarted, and when the new image overwrote the IRAM under the loop, core 1 executed
garbage. The VM does not model this (the emulated reset is clean), which is why it never showed there.
Fixes: (1) the bootloader parks the app CPU first thing (`park_app_cpu()` in `purr_boot.c`: run-stall, reset, clock off), which is the
real fix and needs the bootloader reflashed (it does not ship in OTA slot updates); (2) the restart tasks of the loader, the first-boot
wizard and the recovery app are pinned to core 0. Both build; VM boot checked (both cores start, recovery app comes up). NOT yet
verified on the device: that needs the new bootloader flashed and a restart from the wizard.

## "Couldn't start that" on the device (2026-10-27, owner's report)
On the T-Deck, creating the account and every recovery action failed with "couldn't start that" / "Could not start that." Cause: every
background job (`oobe_job.c`) asked for a 40 KB task stack from INTERNAL RAM, one contiguous block; with Wi-Fi up that was not available
(the VM, wired, has plenty, which is why it never showed). Fix: per-job stack sizes (accounts, password check, flash erase 12 KB; Wi-Fi and
small downloads 16 KB; image installs 32 KB, measured use ~13 KB restore, ~22 KB stage 2), one retry, and if the task still cannot be
created the job fails at once with "Not enough memory to do that (N KB free)" instead of a generic message, plus a log line with free and
largest internal blocks. The wizard and the recovery app also log internal RAM at start, so the next device log shows the real numbers.
Not verified on the device. If the largest block is still too small for the 32 KB install stack, the next step is to free internal RAM in the
KittenOS profile (find who holds it) or run installs in a task with a smaller footprint.

The fixed images are release 1.0.2 (`~/Desktop/PURR-OS-release-1.0.2`; 1.0.1 had only the bootloader fix).

### Memory follow-up (2026-10-27, after the device showed "Not enough memory ... 30 KB free")
The largest free internal block on the real device was about 30 KB, just under the 32 KB install stack, so the per-job sizes were not enough.
Two changes: (1) `oobe_job_host_run()`: the main task (32 KB stack, idle while the wizard is up) runs the install-sized jobs (restore,
stage 2) itself, so they need no new internal RAM; `oobe_job_abort` long-jumps back to the host loop there instead of deleting the task;
smaller jobs still get their own 12 or 16 KB tasks. (2) `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` for the T-Deck Plus (`sdkconfig.board.tdeck_plus`):
TLS buffers in PSRAM (a session holds ~25 KB of internal RAM). PSRAM stacks were ruled out for jobs that write flash (cache is off during
a flash write). VM: the unattended recovery still completes with the restore on the main task. Release 1.0.3 holds these fixes
(`~/Desktop/PURR-OS-release-1.0.3`). Not yet confirmed on the device; the wizard logs internal RAM at start, so the next log gives the numbers.

Correction (2026-10-27): on the device the legal.txt download timed out right after a good TLS handshake ("Connection timed out before data was ready"),
and downloads had worked before the TLS buffers were moved to PSRAM. Reverted `CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC` (internal again); the job host already removed
the need for that memory. Release stays 1.0.3 (owner: no version bump; the earlier 1.0.3 folder is `PURR-OS-release-1.0.3-old` on the Desktop). Whether the
timeout was the PSRAM TLS buffers is a guess: not confirmed until a device run downloads legal.txt and the images.

## One way to restore: the loader, automatically (2026-10-27, owner's design)
Owner: the auto loader should be the only thing that restores; it has the RAM, nothing else can interfere with the download; KittenOS should not
download the image itself or force the interactive loader. Built:
- Reset = `PURR_CFGF_BAD_KERNEL | PURR_CFGF_BAD_KITTENOS` (new persistent purrcfg flags) + FORCE_LOADER + AUTO_REINSTALL, set by the recovery app's
  Reinstall (keeps data) and Erase (also FRESH). The bootloader refuses a slot marked bad (`marked_bad()` in `purr_boot.c`, only while the loader slot
  is present) so an interrupted reinstall can never fall back to the old system; the boot menu greys it out too. The mark is cleared per slot by
  `purr_slot_trailer_write` once the new image is in. The saved Wi-Fi is kept on erase so the automatic restore can run.
- Loader: every entry is a restore and runs automatically from the saved network or the wire, kernel included (`restore_components(1)`). With no saved
  network the wizard runs in setup mode (`PURR_OOBE_PART_LOADER_SETUP`: reasons, Wi-Fi, dev server page if allowed), saves it, sets AUTO_REINSTALL and
  restarts; the automatic restore then runs on a fresh heap. An in-place reset (kernel marked bad, not FRESH) sets no CONTINUE_INSTALL, so it goes
  straight to PURR OS with the data and modules untouched. After an erase or a first install KittenOS still carries on (account, colour, modules).
- KittenOS stage 2 only fetches the kernel if the slot is empty or marked bad (`purr_kernel_installed()`), so an older loader still works.
- Gone from the loader flow for now: the legal page (it needs the network, and the setup now has none). Put it in KittenOS part 2.
Verified in the VM: blank device, wired: loader installs the kernel and KittenOS, restarts into KittenOS stage 2. NOT run: the setup mode (needs Wi-Fi),
the BAD-flag path and the in-place reset (needs a device with accounts and a click on Reinstall), none of it on the T-Deck.
Follow-up for less duplicate code: commands.c `net_install` for the kernel is now only a fallback.

### Legal page moved to KittenOS (2026-10-28)
The loader no longer shows the legal page. It is page 2 of KittenOS's first-boot wizard (colour, legal, account, time, done). The text is
fetched by the stage 2 install job right after it gets the network (`fetch_legal` in `oobe_firstboot.c`, same `legal.txt` URL as before), so
there is no second TLS session; the page polls that job and falls back to "couldn't load, read it in Settings". Builds: stdrec, stdmin, vmrec
(stdrec ~8% free). Not run in the VM or on the device. Dead code left in the loader: `job_legal`/`op_legal`.

### Closed (2026-10-28, owner)
Owner verified the whole reset and restore flows on the device several times (that is how the bugs above were found). Plan1 is complete.
The one leftover, the bootloader reset crash-loop (core 1 not parked), moves to plan3 item 6.

## Flash map v2: LittleFS gets everything that is not a slot (owner, 2026-11-06; designed, nothing built)

**Owner's rule.** Only the kernel, the recovery loader and KittenOS keep dedicated slots, besides what the system itself requires (the bootloader, the partition table, `nvs`, `purrcfg`, `phy_init`, `bootpkg` and `netrec`: all read before or without a file system). Everything else (pictures, UI packs and themes, shells, apps, drivers, modules) lives in LittleFS; a small partition only if something cannot.

**Today (T-Deck Plus, 16 MB, `PurrOS/partitions/tdeck_plus.csv`).** `nvs` 0xB000 (16 KB), `purrcfg` 0xF000 (8 KB), `phy_init` 0x11000 (4 KB), `bootpkg` 0x12000 (56 KB), `kittenos` 0x20000 (1.5 MB), `kernel` 0x1A0000 (1.875 MB), `loader` 0x380000 (1.5 MB), `netrec` 0x500000 (4 KB), **`ui_assets` 0x501000 (5 MB)**, `root` (LittleFS) 0xA01000 (**0x5FF000, about 6 MB**).

**Proposed.** Drop `ui_assets`; `root` starts at 0x501000 and runs to the end of flash: **0xAFF000 bytes, about 10.75 MiB, nearly twice today's** (+5 MB). Nothing else moves. The raw picture partition and `netinstall uiassets` go away: the per-shell packs, themes and shells are files in LittleFS (plan7.md).

**What it costs.** (1) A partition-table change **cannot be an OTA** (the table is at 0xA000, bootloader OTA is off): a **cable flash, and a full erase of `root`** (its start moves from 0xA01000 to 0x501000), as with every layout change so far (the comment in the CSV). (2) Places that know the old layout: `purrstrap/scripts/uiassets.py` (it writes the pack for the raw partition), `main/purr_ui_assets.c` and `.h`, `main/main.c`, `main/commands.c` (`netinstall uiassets`), `tools/hw/make_hw_image.sh`, `tools/vm/mkimage_dbg.sh` (the root erase range for the blank-device scenarios), `bootloader/partitions.csv`, `partitions/tdeck.csv`, `docs/02-flash-map-and-partitions.md`, the SDK board profile and the emulator's image layout. (3) The LittleFS lookahead buffer (`look_buf`, 32 bytes = 256 blocks per pass) is small for 2,800 blocks; raise it to 64 or 128 bytes. (4) KittenOS is within 15 KB of its slot (1,557,184 of 1,572,864 bytes), so its slot is not a candidate for shrinking. The 8 MB Waveshare board keeps its own table.

### Flash map v2: approved for 1.0.29, and the contract everything is built to (owner, 2026-11-06)

The owner approved it ("everything in 0.29, all in one go, I don't mind a cable flash") together with the per-shell packs, the themes and the SDK. **Shared names, so the parts agree:**
- **New T-Deck Plus table:** `nvs` 0xB000/0x4000, `purrcfg` 0xF000/0x2000, `phy_init` 0x11000/0x1000, `bootpkg` 0x12000/0xE000, `kittenos` 0x20000/0x180000, `kernel` 0x1A0000/0x1E0000, `loader` 0x380000/0x180000, `netrec` 0x500000/0x1000, **`root` 0x501000/0xAFF000** (ends at 0x1000000). No `ui_assets`.
- **Pack file:** the format `purrstrap uiassets` writes today (12-byte header, 40-byte directory entries, raw RGB565 data, CRC32 over the directory and the data), unchanged, called `pack.bin`.
- **Where packs live (LittleFS):** `/ui/<shell>/pack.bin` is a shell's default pack (`<shell>` is `w10m` or `android`); `/ui/themes/<id>/pack.bin` and `/ui/themes/<id>/theme.conf` are installed themes (three at most); `/ui/active.conf` holds `theme=<id>` (absent or empty = none); on the SD card the same tree under `/sdcard/ui/themes/`. Lookup is layered: the active theme's pack first, then the shell's default pack.
- **Release components** (recovery manifest, signed by the system key, installed by the loader's second stage into the file above, written with `purr_fs_write_kept`): `ui_w10m` and `ui_android`. The old `uiassets` component and `netinstall uiassets` go away. The Windows pack is built by `tools/ui/w10m_pack.py` (from the upstream MIT project) and the Android one by `tools/ui/froyo_pack.py`.
- **Theme config** (`theme.conf`, `key=value` lines): `name`, `author`, `licence`, `version`, `shell` (`w10m`, `android` or `any`), `accent` (index or `#RRGGBB`, optional), `dark` (`1`/`0`, optional).
- **Not in 1.0.29:** loadable shells (plan7.md); they are the work after it.

**Revised the same day (owner: "a little more space for the kernel, the loader and KittenOS, so they can grow"): the final flash map v2.** Each of the three slots is 256 KB larger, and LittleFS starts later: `nvs` 0xB000/0x4000, `purrcfg` 0xF000/0x2000, `phy_init` 0x11000/0x1000, `bootpkg` 0x12000/0xE000, **`kittenos` 0x20000/0x1C0000 (1.75 MB)**, **`kernel` 0x1E0000/0x220000 (2.125 MB)**, **`loader` 0x400000/0x1C0000 (1.75 MB)**, `netrec` 0x5C0000/0x1000, **`root` 0x5C1000/0xA3F000 (about 10.2 MiB, to the end of flash)**. Headroom at the time (1.0.29 builds): kernel 323 KB free (it was 61 KB), KittenOS 277 KB (was 15 KB), loader 335 KB (was 73 KB). The numbers in the contract above (`root` 0x501000/0xAFF000 and the old slot sizes) are superseded by this paragraph; the slot offsets are not hard-coded in the firmware (the bootloader reads the table), only in the partition files, the image scripts, the SDK board profile and `purrstrap`'s `SLOT_BYTES`.

### Boards for OS 1.1 (owner, 2026-11-08; the T-Deck set published to the dev server, the Waveshare table written; nothing run on a device)
- **T-Deck (original):** `sdkconfig.board.tdeck` and `boards/tdeck.c` brought in step with the T-Deck Plus (LVGL heap memory, fonts, PSRAM for TLS, the Android default; the battery, keyboard backlight, raw keyboard, SD slot, LoRa radio and trackball devices; no GPS), and the game key table now covers it. A `tdeck` set (kernel, KittenOS, loader, signed `1.1` with key id 3) sits next to the `tdeck_plus` set in the dev server's manifests; the boot package, bootloader, system modules and picture packs for it are the Plus files under `-tdeck` names (the signed headers carry the chip, not the board). Not run on an original T-Deck. `sdk/boards/tdeck.toml` does not exist yet.
- **Waveshare ESP32-S3-ePaper-1.54:** the partition table is now in the flash map v2 shape (`kittenos` 0x160000, `kernel` 0x180000, `loader` 0x160000, `root` 0x461000 / 0x39F000), each slot 256 KB larger as on the T-Deck, in both `PurrOS/partitions/waveshare154.csv` and `bootloader/partitions/waveshare154.csv`; `sdkconfig.board.waveshare154` has the same memory policy as the T-Deck boards; `purrstrap dev recovery` checks the board's own slot sizes (`BOARD_SLOT_BYTES`). Measured: KittenOS 1.19 MB, loader 1.13 MB. **The full profile does not link for this board** (no UI stack: `purr_notify_add`, `purr_catrt_msg_init`, `w10m_*`, `purr_shell_*`, `purr_repo_dev_*` and the theme functions are only built for the T-Deck boards), so the kernel slot is not measured. **Open:** the e-paper shell (no colour LVGL), stubs or `#if`s so the full profile links, an `sdk/boards/waveshare154.toml` (the SDK's board tool only knows colour displays), a cable flash of the new table.



## Ready-to-go image: the second-stage first run without a network (2026-11-21)
A device image that carries everything (kernel, KittenOS, loader, drivers) and its apps does not need the internet install. The image's root file system holds `/boot/preload/<name>.cat` (signed apps) and `legal.txt`; the trust block has `--first-run`, so the bootloader starts KittenOS once, and the first-run wizard (part 2) offers the apps (Apps page), creates the account, lets the person connect to Wi-Fi or skip, sets the clock and colour, and plants the chosen apps for the new account; the last page waits for that. The apps are ordinary signed packages installed through the app manager: the sideload rule is unchanged, this is how an image maker ships a device with its apps already on it. Build: `PRELOAD_DIR=<folder> FULL=1 tools/hw/make_hw_image.sh` (or `tools/vm/make_root.py --preload`). Details and the open items (the SDK's Studio, the Froyo skin's order) are in plan7.md, "2026-11-21".

### All boards on flash map v3 (owner, 2026-11-25; working toward 1.2, not yet released)
- **What:** the 8 MB Waveshare e-paper board gets the `drivers` partition too: `drivers` data 0x42 at 0x7EC000 for 0x14000 (the last 0x14000 bytes of its flash, ten 8 KB slots), and `root` shrinks from 0x39F000 to 0x38B000 bytes, keeping its start 0x461000. Both copies of the table (`PurrOS/partitions/waveshare154.csv` and `bootloader/partitions/waveshare154.csv`) carry it. Every board now follows one rule, and the 16 MB boards were already v3 (tdeck_plus, tdeck, playtime).
- **Why it is cheap:** the board has no driver of its own yet, so its drivers image is blank slots; the kernel finds the partition by name and subtype, so nothing in the code changed. `purr_drvpart_present()` answers yes there from now on.
- **Cost:** a partition-table change cannot be an OTA: the board needs a cable flash and a full erase of `root`, as for every layout change.
- **Checked:** the golden table `sdk/tests/data/partition-table-waveshare154.bin` was regenerated with ESP-IDF's `gen_esp32part.py` and the SDK's table writer matches it byte for byte. The shape test (`sdk/tests/test_image.py`) covers all four boards. Not built or run on a device.
- **Still open for 1.2:** the released Jaspar blank images (1.1, T-Deck and T-Deck Plus) are flash map v2 and have to be rebuilt as v3; devices already in the field need one cable flash; the old-layout fallback in `commands.c` (`builtin_driver_file`) stays until every device has moved.


## Remote display: small boards as the screen of a PURR host (owner, 2026-11-25; branch PURR2.0; spec written, wire code in progress, no firmware for the client yet)
- **What:** a board with a screen and no memory to spare boots a tiny signed image and behaves as the **screen and touch panel of a PURR host** (a T-Deck Plus or any stronger S3). First client: the **CYD 2.4C** (classic ESP32, 4 MB flash, no PSRAM, 320 x 240, CST816S touch), the same resolution as the T-Deck, so mirroring is 1:1. Second: the **Heltec WiFi LoRa 32 V3** (S3, 8 MB flash, no PSRAM, 128 x 64 monochrome OLED, LoRa), which needs a kernel and image of its own and a UI of its own (it cannot mirror a 320 x 240 shell).
- **Decision (owner): pixels, not widgets ("option A")**: the host sends the changed rectangles of its own screen (flat fills, RLE or LZ4 compressed), the client writes them to its panel and sends touches back. It works with any shell and needs no LVGL, no assets and no framebuffer on the client. The earlier design built around copying the UI to the client ("option B") is not pursued; a bitmap cache and a copy-region command are reserved in the protocol so traffic can be cut later without a new version.
- **Hard requirement (owner): the host stays connected to Wi-Fi while it serves a display.** Mode 1 (default): both join the user's network and find each other with a UDP broadcast (port 47802, as the dev-server discovery does on 47800), asking nothing more of the host's radio. Mode 2 (no shared network): the host runs an access point on its router's channel (the S3 can run client and access point at once on one channel) only while a client is paired and asking. Not measured yet: the RAM and power cost of Mode 2.
- **Spec:** [RemoteDisplay/SPEC.md](RemoteDisplay/SPEC.md) (discovery, the message set, flow control, damage merging, codecs, pairing with a six-digit comparison, session encryption, input rules while locked, the client image, tests). **Wire code:** `Modules/vdisplay/purr_rdisp.c` (plain C shared by host and client), host-tested in `test_rdisp.c`.
- **PURR OS Mini (owner, 2026-11-25):** the client image has its own name and project, `PurrOSMini/` (README there): the same PURR bootloader (so a Mini is a secure client: its image is signed and checked like any other), no recovery loader and no file system, a small touch UI of its own to join Wi-Fi and find a host. Built for the CYD 2.4C: the bootloader (38 KB) is too big for the table offset 0xA000 on a classic ESP32 (the bootloader starts at 0x1000), so **this board's table is at 0xC000** (`PurrOS/partitions/cyd_24c.csv`, `bootloader/sdkconfig.board.cyd_24c`). The first image (0.1.0, 750 KB) builds and is signed with the boot key as the `kernel` slot; **run on a real CYD on 2026-11-25** (bootloader accepts it, screen, touch and Wi-Fi start, the Wi-Fi list draws; a bus-lock bug and the boot-health report were fixed on the board; touch mapping, joining Wi-Fi and the host search still to confirm); no emulator test is possible (the emulator's CYD board has no screen or touch model). The streaming test script was dropped (owner: no port forwarding on Qubes for now).
- **Order:** (1) spec and wire code, host-tested; (2) a CYD board file and the client image (panel, touch, link) and a small script on a computer that streams frames, to measure throughput and latency on real hardware (the emulator has no Wi-Fi); (2b) done: wire code + `test_rdisp.c` (8,446 checks) and `tools/rdisp/measure.py` (a whole screen is 4 to 13 KB on real screenshots, so the panel at about 31 ms is the limit, not the link); (3) DONE in a first form (2026-11-25): the host service `purr_rd_host.c` (flush hook, shadow screen, discovery, session, remote touch), a Settings switch (System, "Remote display", off by default on a real device), emulator-tested end to end with `tools/rdisp/test_client.py`; pairing, encryption and a "Displays" page still to do; the host's remote display service (a second consumer of LVGL's flush, the pairing prompt, Settings page "Displays"); (4) the cache; (5) the Heltec profile.


## Proximity rebuild, Mini modes, a second display (owner, 2026-11-25; DESIGN ONLY: nothing below is written yet)
- **What the archives hold ("our proximity stuff"):** `archive/DP9/code/source/modules/`: **proximity** (734 lines: ESP-NOW beacons, "who is near me right now", and the single owner of ESP-NOW's one global receive callback, so every other frame type rides its dispatch), **pairing** (2,383 lines: "trust this specific nearby device", four-digit confirmation code on both screens, states PENDING_OUTGOING / PENDING_INCOMING, a home-base device), **proximity_rpc** (516 lines: reliable request and response over ESP-NOW, with a sequence id and a timeout), **homebase** (156 lines: present and absent edges of the paired device, from the proximity table), **app_manager_remote** (494 lines: "Remote Apps", launch an app on another device) and **msn_relay** (relay a mesh through a paired radio companion). Weaknesses to fix: **unencrypted** frames (PMK/LMK "deferred"), a four-digit code, no keys, written against the old Cupcake/module API.
- **The old window manager:** `archive/ui_backends_v1/modules/miniwin/` (3,501 lines of PURR glue) over the **MiniWin** library by John Blaiklock (**MIT licence**, in `MiniWin/`; its mcufont fonts carry their own licence file): the "WCE Classic" theme (Windows CE grey, a 22 px taskbar, a "Meow!" start button with Programs and Restart, taskbar buttons, a RAM clock), docs in `archive/docs_0.11/archive/04_MiniWin_Shell.md`. MiniWin and its notices must be recorded in THIRD_PARTY.md when it comes back (mixed licences: per component).
- **The Mini boots into the iPod UI (owner, 2026-11-25; not a boot menu):** the Click Wheel look is its home screen, the way the main menu is the home screen of the Click Wheel shell. First entry **Virtual display** (find a host and connect), second **Mini PDA** (reboots into the desktop image), then Wi-Fi and Touch calibration. **Mini PDA is for a device that cannot reach a host and needs basic configuration or to run a few basic apps.** A host that is not found no longer traps the user in the searching screen: Back always returns to the iPod home. **At power-up (owner, 2026-11-25) the Mini quietly reconnects to a host it already knows (once pairing exists: a paired host; until then, the host it used last) and shows the iPod home only when none answers, with "Sorry, couldn't find a host. What would you like to do?" above the list.** A first start with no known host goes straight to the home.
- **Mini PDA = a second image (the desktop), chosen through the bootloader that is already there:** the CYD's table gets a second app slot (`kittenos`, the factory slot, 0x1C0000, 1.6 MB, 4 MB flash has the room) and the Mini asks for it with the bootloader's one-shot request flag in `purrcfg` (the same mechanism that reaches KittenOS and the loader on the other boards); the PDA image has a "back to the Mini menu" that clears it. Both slots are signed and checked like every image. The PDA image is MiniWin and the WCE Classic look, a slim app list, no LVGL, **Wi-Fi off unless an app asks**.
- **Hard fact for "apps in internal RAM" (read from the real CYD's boot log):** about 141 KB + 111 KB + 14 KB of data RAM and only **33 KB of IRAM** (the only RAM the CPU can run code from on a classic ESP32) are free with Wi-Fi up. So a PURR app cannot be loaded into RAM and run there as the S3 does into PSRAM. Two ways: **(1)** built-in mini apps compiled into the PDA image (Clock, Calculator, Notes, Files, Settings: small, run from flash, data in RAM): certain and quick; **(2)** loadable apps **executed from flash** (flash mapped into the instruction space, code linked for a fixed address at install time, data and stack in RAM): possible on this chip, a real piece of work (a new loader, `purrstrap` linking at a fixed address). Plan: (1) first, then (2) once we know how much RAM is left.
- **A second display, not a mirror (owner):** the protocol gets a display mode: **mirror** (today) or **extend**. On the host that is a second LVGL display with its own draw buffers whose flush goes to the client (LVGL 9 supports several displays); the shells draw on the first only, so the first content of an extended display is a **companion screen** the host chooses (clock, notifications, now playing, a launcher) and, later, an app window sent to it. HELLO and WELCOME get a mode field; mirror stays the default.
- **Proximity rebuild (plan):** a plain-C core in coreos, host-tested like `purr_rdisp.c`: the frame format, beacons, the known-devices table with ageing, the pairing state machine (a **six-digit comparison** of both public keys, ECDH P-256, **AES-GCM** on every frame after pairing: this also delivers RemoteDisplay/SPEC.md section 4), reliable RPC with sequence ids and timeouts, presence edges. A small transport interface over ESP-NOW for the S3 kernel and the classic-ESP32 Mini (ESP-NOW works while the host stays on its router, on the router's channel). Its first users: **Remote display discovery and pairing without a shared Wi-Fi** (so a CYD with no host in reach can still find one that is near), then Remote Apps and the home-base presence.

- **Proximity requirements added by the owner (2026-11-25, design only):** (1) **Apple-style pairing**: bring two devices close, both ask, both confirm, done: a very high received signal strength is the "close" gesture (a threshold, tuned on the bench), then the six-digit comparison on both screens. (2) What pairing unlocks, sent as signed items the receiver checks itself: **Wi-Fi credentials** (the sender confirms), **apps, games, themes and looks, shells, drivers and modules** (the repository item types already exist: `app`, `theme`, `shell`, `module`, `driver`; a signed container is verified by its signature on arrival, so sharing needs no new trust, only a paired peer and the receiver's install rules). (3) **Remote control**: a terminal (the PURR CLI over the link, administrators only) and a display, **over Wi-Fi or ESP-NOW**; the CYD as a display is one case. (4) **Headless devices** (the Heltec V3 style: no screen, one button) and the **VM as a first-class peer**: the emulator speaks the same stack over the network, so a developer can pair, control and push software to a headless device without a screen of its own. (5) **Auto-pair with no interaction for headless builds.**
- **Design notes on those (not decided):** one **secure session with channels** (control, display, terminal, files, share) over any transport: TCP on Wi-Fi or Ethernet (the VM), or ESP-NOW with fragmentation (250-byte frames) for the small channels (pairing, control, terminal); the display channel prefers Wi-Fi. **Auto-pair must not mean "anyone nearby can claim me".** Proposed rule: a headless device accepts a pairing without a person in four cases only: **(a) trust by signature**: the peer presents a pairing certificate signed by a key this device already trusts (the developer key, for a VM or a computer holding it, which is what makes the developer flow zero-click and fits the existing developer-mode trust block); **(b) claim**: an **unowned** device (factory fresh or reset) accepts the **first** claim from a peer that is very close, within a short window after boot or after its button is held, and from then on it has an owner; **(c) owner-sponsored**: the owner device tells it to trust another; **(d) dev-mode LAN**: only while developer mode is active for the boot. An owned device never auto-accepts an unknown peer. The old archive code had none of this (unencrypted, no keys).

- **How proximity and the virtual display ship (owner, 2026-11-25):** the proximity stack is a **new signed module** for the T-Deck Plus and the other S3 hosts, **updated through the Store and kept by the driver manager** (repository item type `module`); the **virtual display is a separate driver** (display class, a "virtual display" device) for the higher-end host, also a Store item. Neither is in the kernel. What that needs, read from the code: today's module table (`purr_module_abi.h`, `purr_core_table_t`) is CLI-shaped (shell output, Wi-Fi scan and connect, app scanning, net install) and has **no sockets, no ESP-NOW, no crypto, no display hook**; a freestanding module has no libc. So the kernel gets, once, a small **link services** table (it cannot be updated through the Store, so it must be right): ESP-NOW send and receive with the signal strength, UDP and TCP sockets, random numbers and the crypto primitives (ECDH P-256, ECDSA, AES-GCM through mbedTLS), a timer or task, files for the peers, log, the settings registry, the saved Wi-Fi credentials (to share), a pairing prompt on the screen, the installer for a shared item, a command-line attach (the remote terminal), and for the display: **a tap on the flush callback, a repaint request, pointer injection, and a second display** (LVGL 9 supports several). `purr_rd_host.c` then moves out of the kernel into the display driver, leaving only the generic tap in `purr_lvgl.c`. The same plain-C core is compiled **into the Mini** (no module system there) so both ends speak the same code.
- **Order:** (1) **core in plain C, host-tested**: DONE for frames, the beacon, the nearby table with ageing and the "brought close" gesture, and cutting messages into ESP-NOW pieces (`Modules/proximity/purr_prox.c`, `test_prox.c`, 929 checks); next in the core: the pairing state machine (six-digit comparison, ECDH, AES-GCM session, the four auto-pair cases), reliable request and response, channels; (2) the kernel link services table; (3) the module on the T-Deck, tested in the emulator over a UDP stand-in for ESP-NOW (the emulator has no ESP-NOW), so the VM is a peer from day one; (4) the virtual display driver (mirror, then extend); (5) the Mini adopts the core and replaces "the last host" with real pairing; (6) sharing (Wi-Fi, items), the remote terminal, headless auto-pair.

- **The 70% rule (owner, 2026-11-25): kernel changes where unavoidable are fine, but at least 70% of the software must be in the module (and the driver).** Made measurable: `tools/prox/split_report.py` counts source lines (no blanks, no comments) of the files listed in it as **kernel side** (compiled into the kernel image, which the Store cannot update) and **module side** (a signed module or driver, plus the plain-C cores that go into them and into the Mini), prints the table and **exits 1 below 70%**; a file is added to its list when it is written. To keep the kernel share low: the link services are **thin primitives only** (sockets, ESP-NOW with signal strength, the crypto primitives, files, log, a prompt, a display tap), with all protocol, pairing, channels, sharing, terminal, display streaming and the pairing prompt's content in the module; the two plain-C cores moved out of the kernel library into `Modules/proximity/` and `Modules/vdisplay/` (compiled into the kernel image only until the driver takes `purr_rd_host.c` over). **Today:** kernel 458 lines (`purr_rd_host.c`, temporary), module 1,071: 70%, and the share rises when `purr_rd_host.c` (444 lines) moves into the driver. Not counted: the few lines of hooks in existing kernel files (the flush tap in `purr_lvgl.c`, the Settings switch).

- **Auto-connect decided (owner, 2026-11-25):** the four auto-pair cases above are **confirmed** (trust by signature, first claim of an unowned device, owner-sponsored, developer-mode LAN), and paired devices reconnect quietly. **A setting, "Allow auto-connect on any network", off by default:** off, auto-connect and auto-pair happen only on a network the device already trusts (or by the close-range gesture, which needs no network); on, they are allowed on any network. **Network information given by a paired device is assumed trusted** (the owner's word): the receiver saves a Wi-Fi network a paired peer shares and marks it trusted without a prompt. Caution recorded: the sender is authenticated (paired, signed channel), so the weak point is a paired device that is itself compromised or a sender who picks the wrong network; the receiver shows a one-line notice when a network is added this way, and Settings lists networks added by a peer and who gave them, so it can be undone. The unowned-claim rule stays proximity-gated whatever this setting says.

- **Remote setup (the remote OOBE; owner, 2026-11-25):** once a headless device is paired and has been handed Wi-Fi credentials, **it can ask for its setup, and the connected device walks through it**: create the user, get everything situated and updated, then the headless device restarts. Also decided: **keep the one-line notice and the Settings list for networks added by a peer.** Design from the code: the setup wizard (`purr_oobe.c`) already calls a table of operations (`purr_oobe_ops_t`: jobs for scan, connect, restore, create the account, load the legal text, dev-server scan and verify, plus the app list and app choices) and the real work is behind it (`oobe_firstboot.c`, `oobe_job.c`). So the **controller runs the same wizard on its own screen with ops that are proxies**, and the **headless device runs the real ops when asked**, over a new **provisioning channel** (job start, poll, app list and choice, restart); no setup logic is written twice. The headless device's beacon carries the role flag **`PURR_PX_ROLE_SETUP`** (added to the core) while it has no account, and a paired controller shows "Set up <name>" for it. Rules: only a paired, authenticated controller (the owner by claim, or a sponsored one) may drive it; the password travels only inside the encrypted session; **once an account exists the channel refuses** (changing an owned device goes through the normal administrator shell, or a factory reset); the headless device restarts at the end and re-announces without the flag. Where it lives: the channel protocol and the proxy ops in the **module** (70% rule); the kernel exposes only a pointer to the existing ops table through the link services.

## Status 2026-11-25 (late): the link is built end to end, first hardware test pending

Done and host-tested (`test_drv_proximity.c`, 84 checks, plus `test_prox*`): the link manager `Modules/proximity/purr_px_link.c` (beacons, nearby table, policy, pairing, sessions, Wi-Fi share, secure streams) with its io table; the T-Deck driver module `Modules/drivers/proximity_module.c` (27 KB, class `PURR_DRV_CLASS_LINK`, virtual device `prox0`, bus ABI 10 link services in `purr_link_bus.c`); the shared ESP glue `Modules/proximity/esp/purr_px_esp.c` (ESP-NOW with RSSI, UDP, random; used by the kernel and the Mini). Kernel side: `purr_link.c` (pump, pairing prompt with the six digits, wrappers), Settings > Network > Nearby devices, and the display host `purr_rd_host.c` now takes a paired device's secure stream ("PRS1" + hello, sealed records, `[len16][record]`) and refuses the plain stream once anything is paired. The Mini links the same manager (`mini_px.c`): hosts in range, pairing UI, sealed display session; "last host" is gone. The driver is also embedded in the T-Deck image (`out/link/proximity.cat`, signed with the developer key) so it needs no download; a newer one from the driver index replaces it. Pairing a stranger needs the person to open Settings > Network > Pair a new device (60 s) or bring the devices close.

Split: `tools/prox/split_report.py` says 79% module side.

Not done: remote terminal, remote OOBE, headless auto-pair, sharing apps/themes (only Wi-Fi), the display host moved out of the kernel into a virtual display driver, extended (second) display, Mini PDA, Mini accepting a network handed over. Test images: `~/p-private/link-test/` (`tdeck_kernel_slot.bin` at 0x1E0000, `mini_kernel_slot.bin` at 0x20000).

## Mini main menu and boot screen (2026-11-26) — built, signed, NOT flashed

The Mini boots to a black screen with the sitting-cat logo (option D, `tools/mini/gen_logo.py` renders `mini_logo.c`) and a progress bar, then reconnects quietly to its paired host and shows the main menu: a status bar (Wi-Fi bars, "PURR OS", the paired host with a green dot when it is in range), an optional one-line strip ("Couldn't find your host..."), and the rows Virtual display, Apps (greyed until a host is paired), Mini PDA, Wi-Fi (shows the network), Settings (forget paired devices, touch calibration, about). Apps and Mini PDA are placeholders ("coming soon" / "not in this version yet"): the app protocol (the host sends an app's widget tree, the Mini draws it with its own widgets and sends events back; see the `ui` catcall in `purr_catcalls.h`) is the next design step and is not built. Drafted screens: the canvas "PURR OS Mini: main menu and apps (draft)". The image is `~/p-private/link-test/mini_kernel_slot.bin` (flash at 0x20000); the owner said to leave the CYD alone for now.

## Mini PDA desktop and remote setup (2026-11-26) — built, signed, NOT flashed; the node side is not built

Mini PDA now opens a desktop (teal, three icons, a taskbar with Menu): **Remote setup**, Wi-Fi, Settings. Remote setup lists devices whose beacon says they are asking for setup (`PURR_PX_ROLE_SETUP`), pairs with the chosen one (six digits on both screens), connects a secure session and walks through: a name, the first account (user, password twice), a Wi-Fi network (this Mini's own, or one chosen), whether to install Meshtastic on it, and finish (it restarts). The messages are `Modules/proximity/purr_px_setup.{c,h}` on the setup channel (host test `test_prox_setup.c`, 71 checks): the node side is a small state machine with the rules that setup is only accepted while the device has opened it, that **an account is never replaced** (a device that has one refuses SET_ACCT), that names and passwords are printable ASCII within limits, and that every message gets an answer. Files: `PurrOSMini/main/mini_setup.c`, `mini_ui.c` (desktop, setup list, two-button choice, a keyboard for any text), `mini_px.c` (setup nodes, connect, send, receive). **Not yet:** the node that asks (it must set `PURR_PX_ROLE_SETUP` in its beacon while it has no account, open setup after pairing, and answer with the ops that really make the account and restart: the T-Deck's `oobe_firstboot.c`/`oobe_job.c` for a full device, a small version for the Heltec), and no board has been tried with it. Image: `~/p-private/link-test/mini_kernel_slot.bin`.

**Mini Terminal (owner's request, 2026-11-26):** a fourth icon on the Mini PDA desktop opens a terminal (`PurrOSMini/main/mini_term.c`): a dark scrollback screen (40 columns, 60 rows kept, tap the upper or lower half to scroll), a typing strip that opens the on-screen keyboard (`mini_ui_text`, up to 100 characters a line), and the **local commands** (`help clear version uptime mem wifi ip host connect exit`; they change nothing). `connect` opens a **shell on the paired host**: a shell-only session over the encrypted stream (RemoteDisplay/SPEC.md section 4a), the account name and password typed on the keyboard, then every line runs on the host (the T-Deck) with the rights of the account signed in there; `!help` and `!disconnect` stay local. Host side in `purr_rd_host.c` (`remote.shell` setting, off by default, admin only; refused while locked; a worker task with an internal stack per line; three wrong passwords end the session). Plain-C core with tests: `Modules/vdisplay/purr_rdterm.{c,h}`, `test_rdterm.c` (58 checks). **Not run on a device**; known limits: a command that stays silent for more than 4 seconds is cut off on the Mini's side (the socket's receive timeout), no full-screen programs, no history or tab completion yet, the output of a line is text only.

**Mini PDA desktop = MiniWin with real windows (owner, 2026-11-26: "it should load MiniWin directly instead of LVGL and have the windows"):** the Mini image never had LVGL (everything in `PurrOSMini/main` is drawn straight to the panel with `mini_gfx`); what the owner saw on the CYD is a stand-in: an icon grid whose apps each take the whole screen. The real thing is the **MiniWin** window library (John Blaiklock, MIT, vendored in `archive/ui_backends_v1/modules/miniwin/MiniWin/`, 149 C files; mcufont fonts under their own licence file; both to be recorded in THIRD_PARTY.md when it comes in) with the old PURR glue (`miniwin_wince_desktop.c`, 1,252 lines: the "WCE Classic" desktop, taskbar, "Meow!" start button) as the model. Stages, each built and committed on its own: **(1)** vendor the core (miniwin, message queue, touch, tree container, utilities, gl with the 9/12/16 px bitmapped fonts, the ui controls, the one- and two-button dialogs; no docs, no other boards' HALs) into `PurrOSMini/miniwin/`, and write the HAL over `mini_lcd` and `mini_touch` (the old HAL is 387 lines over `fill_rect`/`push_pixels`; ours maps to `mini_lcd_fill`/`mini_lcd_write_le`); a root window, a taskbar and nothing else, to measure the RAM (the CYD has about 141 KB of data RAM free with Wi-Fi up, and MiniWin's static arrays are sized by `MW_MAX_WINDOW_COUNT`/`MW_MAX_CONTROL_COUNT`: set them small, 6 and 40 to start). **(2)** the existing screens become windows: Terminal (a text area, the key row from `ui_keyboard`), Wi-Fi (a list box), Settings, Remote setup. **(3)** the Click Wheel home stays the first screen; Mini PDA opens the MiniWin desktop (the second-image idea above stays a later option if the RAM does not fit). The drawn desktop in `mini_ui.c` stays until stage 2 replaces it. Not started; first step next session.

**MiniWin stage 1 built (2026-11-26, not flashed):** `PurrOSMini/miniwin/` carries the MiniWin core, the 9/12/16 px fonts, mcufont, the title bar bitmaps and the button, label, list, text, scroll and check controls (about 60 KB of flash); `hal_mini.c` is its hardware layer over `mini_lcd` and `mini_touch` (the Mini's own four-cross calibration gives screen pixels, so MiniWin's three-point calibration is never asked for); `miniwin_config.h` sets 8 windows, 40 controls, 4 timers, a 64-message queue; `mini_wm.c` is the user side (teal desktop, a taskbar with a Menu button, one window "PURR OS Mini" with a label). One line of `miniwin.c` was changed (an include became a prototype, the PURR breadcrumb hook; recorded in THIRD_PARTY.md). RAM: **+4.7 KB of .bss** (77.4 KB to 82.1 KB, 0.8 KB of .data), so the CYD's data RAM is not the limit. Reached from the old drawn PDA desktop through a new **Windows** button on its taskbar (`mini_ui_desktop` returns 5); the Menu button of the MiniWin desktop comes back. Image 0xCE600 bytes of the 0x1A0000 slot. **Stage 2 next:** Terminal, Wi-Fi, Settings and Remote setup as windows (the Terminal needs a text area: the `ui_text_box` control plus the on-screen keyboard window `ui_keyboard`), then the Windows button replaces the drawn desktop. Not run on a device.

**MiniWin stage 2 built (2026-11-26, not run on a device):** the apps are windows now (`PurrOSMini/miniwin/mini_wm.c`). The desktop is the teal root with a taskbar of five buttons: **Menu** (back to the Click Wheel home), **Terminal**, **Wi-Fi**, **Setup**, **Prefs**; each opens its window (one at a time; opening it again brings it back). **Terminal:** a black text area (15 rows of the 9 px font, the scrollback of `purr_rdterm`), buttons Type, Up, Down, Clear; Type opens MiniWin's on-screen keyboard dialog (its text length raised from 20 to 100 characters, the one change in `dialog_text_entry.h`); the local commands run as before; `connect` takes the account and the password through two keyboard dialogs and then opens the shell on the paired host (`mini_link_shell`), the main loop keeps MiniWin running while the session is open and `!disconnect` closes it. **Wi-Fi:** Scan fills a list box (up to 8 networks, a star marks one with a password), tapping one asks for the password (a keyboard dialog) and joins it. **Setup:** a text and a Find button that run the existing full-screen remote setup flow and come back. **Prefs:** version and memory, Forget (paired devices) and Touch (the four-cross calibration, full screen). RAM: .bss 86.0 KB (was 77.4 KB before MiniWin), flash image 0xD0B60 of 0x1A0000. Open: the passwords show in the clear in the dialog (MiniWin's keyboard has no star mode), the Remote setup list is still the old full-screen one, the drawn desktop is still there behind the Windows button until the windows are proven on the device, no icons in the desktop yet.

**MiniWin: the Windows 95 look and desktop icons (2026-11-26, built, flashed to the CYD):** the theme is the classic one recreated, not copied from any artwork: silver (0xC0C0C0) surfaces, white and dark-grey bevels on buttons, windows and the taskbar, a navy title bar (grey when the window is not in front), a teal desktop; all in `miniwin_config.h` colours and the `bevel()` helper of `mini_wm.c`. The apps are **icons on the desktop** (Terminal, Wi-Fi, Setup, Prefs: four small original pictograms drawn from rectangles and lines, a label under each, a navy highlight on the touched one): one touch opens the app (a double tap would be hard on a touch screen). The taskbar has only a **Start** button (a menu of the four apps and "Back to the menu") and a sunken tray with the name. No Microsoft artwork, logo or flag is used (UI art rule: new art is original). The 95 look of the title bar buttons and the window frame is MiniWin's own (flat black frame); a raised frame would need a change in `miniwin.c`.

**MiniWin touch and entry (2026-11-26):** the Start button did not answer on the CYD because MiniWin runs its own three-point touch calibration on first start and puts it on top of the Mini's already calibrated touches (serial log: raw y 149 came out as 132, y 7 as 21: the bottom edge was off by about 17 pixels). `mini_wm_run` now stores the identity matrix and "calibrated" in MiniWin's settings before `mw_init`, so MiniWin never calibrates and reads exactly what the Mini's own calibration (Prefs, Touch) gives. **Mini PDA now opens the MiniWin desktop directly** (the drawn desktop and its Windows button are no longer reachable; `mini_ui_desktop` and `mini_term.c` stay in the source, unused); the Start menu ends in "Back to home screen" (no shutdown or restart). Logging of the root messages stays in for now (serial, `mini-wm`).

**MiniWin taskbar of the old WCE Classic shell (2026-11-26):** the taskbar is the layout of `archive/ui_backends_v1/modules/miniwin/miniwin_wince_desktop.c` again: 22 px strip, the raised **"Meow!"** button (52 x 18) at the left, a groove, **one button per open app window** (the front one sunken; a touch brings a window forward, restores a minimised one, minimises the front one), and a sunken 48 x 18 box at the right with the free memory in kB (repainted every 3 s). The menu opens upward from Meow!: "Programs >" (a second box with Terminal, Wi-Fi, Remote setup, Preferences), a separator and "Back to home screen" (no shutdown, no restart). The taskbar is a window of its own (`tb_paint`, `tb_message`) that grows upward while the menu is open, so it draws over the apps. The desktop icons are unchanged. Built and flashed to the CYD, not seen yet.

**MiniWin: Control Panel and Remote login (2026-11-26):** the Meow! menu has a **Control Panel** above Programs (Control Panel opens a window; Programs > Terminal, Wi-Fi, Remote setup; then Back to home screen). The Control Panel window lists the advanced settings: **Remote login to a server** (its own window: the paired server, whether it is in range, logged in or not, Log in and Log out buttons; Log in opens the Terminal and asks for the account and password, then the shell on the server runs there; the server is the paired PURR device, the login is the one of RemoteDisplay/SPEC.md section 4a, so remote.shell must be on there), **Wi-Fi network**, **Touch calibration** (the four crosses) and **Paired devices and system** (the old Preferences window). The fourth desktop icon is now the Control Panel ("Panel"). Fixes for "the windows are broken": the taskbar was raised in front of an app window right after it opened, which took the focus away from the app (the app's first touches only gave it back); not done any more; MiniWin's window limit is 12 and its control limit 48 (a text dialog needs two windows more and eight apps would have used the old limit of eight). Built and flashed to the CYD, not seen yet.

**iPod home and desktop split (owner, 2026-11-26):** (1) **The desktop is a start of its own.** The iPod home's last row is "Reboot to desktop": it sets an NVS flag (`mini`/`desktop`) and restarts; the next start takes the flag (clears it first), brings up Wi-Fi and runs MiniWin (`mini_wm_run`); the desktop's "Back to home screen" restarts again. MiniWin is therefore started once per power-up, which ends the crash on opening the desktop a second time (mw_init is not meant to run twice), and a crash in the desktop lands on the home screen, never in a loop. (2) **The iPod home is clean:** the bar says "PURR OS Mini"; rows **VirtualGPU** (one word), **Photos**, **Music**, **Video**, **Settings**, **Reboot to desktop**; Photos, Music and Video are placeholders ("Coming soon"; the Photos app of the T-Deck, Apps/photos, is a host app: a Mini viewer for pictures on its SD card is not written). **VirtualGPU** opens a screen with two modes: **Second display** (today the same remote display session as before: a separate extend mode needs the protocol's display-mode field, RemoteDisplay/SPEC.md) and **Mirrored apps** ("Coming soon": the host's app list drawn here needs the app streaming design). (3) **Wi-Fi is folded into Settings** (Wi-Fi, Forget paired devices, Touch calibration, **Touch test**, About); the old Wi-Fi and Apps rows are gone. (4) **Touch test** (Settings): a dot at each calibrated touch with the numbers (calibrated and raw), for the report that a chunk of the screen answers in the same spot: it shows whether the panel or the software does it. Not seen on the device yet. **Next:** the node's setup channel (the name that does not stick: the Heltec ignores the setup messages, so the Mini gets "no response"), the Control Panel's system and server tools, removing the Prefs window.

**MiniWin on-screen keyboard and Control Panel icons (2026-11-26):** (1) the keyboard of the desktop is **our own window in the lower part of the screen** (`kb_open` in `mini_wm.c`: a text field of 20 px and five rows of keys, each 32 x 24: digits, letters, a shift, a symbols page, Space, Cancel, OK; it is modal; the answer goes to the window that asked as the same OK and Cancel messages MiniWin's dialog used), instead of MiniWin's small 232 x 130 dialog; **passwords are shown as stars**. (2) The **Control Panel is a grid of big icons** (four across, three down, a pictogram 32 px and a label under each, one touch opens): Login, Setup, Wi-Fi, Touch, System, Updates, Drivers, Packages, About. Login and Setup are the remote login and the remote setup; Wi-Fi, Touch (the four crosses) and System (paired devices, memory) work; **Updates, Drivers and Packages say "Not built yet"** (system update, driver update, holding packages at a version, deploying packages to other systems: they need the server's update service and a protocol for them, plan8.md); About is text. Built and flashed to the CYD, not seen yet.

**Why the node did not appear in Remote setup (2026-11-26):** ESP-NOW frames only reach a receiver on the same Wi-Fi channel. The node in setup mode has no router and sits on channel 1; the Mini had joined its router (its saved network) and sat on the router's channel, so it never heard the node's "set me up" beacon. Now: the node forces channel 1 when setup mode starts (`purr_link.c`) and logs every 10 s "channel, devices heard" (`purr_node_setup.c`), and the Mini's Remote setup (`mini_setup_run`) drops its Wi-Fi connection and sets channel 1 before it looks. The Heltec log after the change: channel 1, setup mode on, 0 devices heard (the CYD still had the old build). Open: after setup the Mini has to rejoin its network (the Wi-Fi window does it); a router on channel 1 hides the problem.

**Server Tools (owner, 2026-11-26):** the iPod home gets a **Server Tools** row **only while a host is paired** (rows are now built per call: VirtualGPU, Photos, Music, Video, Server Tools, Settings, Reboot to desktop; row height 28). `mini_srv.c`: asks for the account and the password on the server (the keyboard shows stars), opens the **shell session on the paired host** (`mini_link_shell`, RemoteDisplay/SPEC.md section 4a; needs the Wi-Fi network joined and `remote.shell` on at the server) and offers a menu of tools, each of them commands of the server's own shell whose text comes back to the screen (`mini_ui_view`: wrapped, scrollable): **Terminal** (type a command, see the answer, repeat), **System** (version, info, uptime, mem), **Memory and storage** (mem, df), **Apps** (apps), **Network** (net, wifi list), **Accounts** (whoami, id), **Log out**. The desktop's Control Panel > **Login** window has Log in, Log out and three of the same tools (Info, Apps, Net) whose answers go to the Terminal window. Built, not flashed (the CYD was not attached), not tried. Open: the tools list is a fixed set of commands: updates, drivers and holding or deploying packages (the Control Panel's "not built yet" icons) need commands on the server that do not exist yet; a file browser; showing which account is signed in; keeping the session open between the home and the tools (it closes on Back).

**Pivot (owner, 2026-11-26, late evening): the T-Deck Plus becomes the manager, the Waveshare 1.54 the next full device.** What the owner asked for, in the order I mean to take it (none of the bigger items is started; the small ones below are):

1. **Now, small (done or next attach):** the Heltec's kernel with the node `wifi` command, the shell over the link and a **status page** on the OLED (name, set up or not, paired and heard, radio, Meshtastic, Wi-Fi, uptime and memory, redrawn every five seconds after the boot logo; built, flash it when the Heltec is on the cable). A **touch filter** for the Mini (`mini_touch.c`: a touch counts after two reads in a row at about the same place, one dropout is bridged, a jump of more than 80 pixels is noise): the CYD's panel has started to report touches at random places; built, not flashed. If the CYD's panel keeps failing, a replacement is the fix; the Touch test in Settings shows the pattern.
2. **A Nodes app for the T-Deck Plus** ("manage and set up nodes"): everything about proximity leaves the system Settings and becomes an **ordinary app**, sold in the App Store and **preloaded for our testing**, so it is a privacy choice, not something forced on a person. Needs a `link` **catcall** (nearby, paired, pair, forget, options, connect, send, recv: a thin layer over `purr_link_*`, like the `radio` catcall; the pairing question itself, the modal that shows the six digits, stays in the system because the driver needs a place to ask) and the app: nearby devices (pair), paired devices, **set up a node** (the T-Deck side of remote setup: the wizard `mini_setup.c` has, with the T-Deck's own Wi-Fi to hand over), **node tools** (the terminal, status, Wi-Fi of a node over the link session, as Server Tools of the Mini does), the Wi-Fi share. Plan8.md holds the Store side.
3. **Server login as a separate user account** (Froyo): on Froyo the user logs out and logs in to the server, over **Wi-Fi, ESP-NOW or Meshtastic**, and the account is limited by the transport: **Wi-Fi** full speed; **ESP-NOW** limited; **LoRa** only the remote app's **secondary display**: apps render locally on the T-Deck and only the commands travel. Builds on plan9.md "Remote administrator sessions on mid-tier and up".
4. **The Waveshare 1.54 as a full device** (ESP32-S3-ePaper-1.54, 8 MB flash, PSRAM): the iPod home on it (a mono 200 x 200 e-paper: a new drawing backend under the Mini's `mini_gfx`/`mini_ui` code, slow refresh, no gradients), then an app that handles **virtual displays** and behaves the way the CYD does (the VirtualGPU).
5. **Second-screen apps**: apps loaded on a second device and run there (the apps rendered on the second device, the commands sent back). It needs the app streaming design (widget tree or draw commands over the link, a store of what the second device has, signed apps sent to it) and is **not a thing for one night**; the first step is a design page in RemoteDisplay/SPEC.md and a draft of the messages.
6. **The iPod UI on the Heltec V3** (simple UI on a 128 x 64 OLED and one button): later; today the node shows the boot logo, the status page and the pairing question.

**VirtualGPU modes (owner, 2026-11-26):** one name, three modes, in this order: **1 Mirror** (built; the host's screen on the client), **2 Extend** (a virtual secondary display; the host handles it: a second LVGL display, a companion screen, Settings > Display for the arrangement), **3 Secondary GPU** (the client is the GPU, the host the CPU: the host sends a description of the screen, the client draws it and sends events back; the base of the second-screen apps and of the LoRa limit of the server login). Written up in RemoteDisplay/SPEC.md section 7b (a `mode` byte in HELLO, planned). The Mini's VirtualGPU screen shows the three: Mirror runs, Extend and Secondary GPU say "Coming soon". The old "Second display" and "Mirrored apps" rows are gone. **Extend is the next one to build** (host side first: the second display and its frame sender; then the HELLO `mode`).

**Touch filter result (2026-11-26, owner):** with the glitch filter in `mini_touch.c` flashed, the CYD's random touches stopped ("that seems to have fixed it"). The panel is still worn, so the filter stays in; the Touch test (Settings) is the check if it comes back.

## Mini iPod Video Mini: the drafts drawn for real (2026-11-27, built and rendered on the host, NOT flashed)
The Mini's home is the Mini 1 board now: rows with a name and a chevron and **no summary line** (owner), the chosen row in the accent gradient, a dark gradient **preview pane** on the right with the picture (a rounded square in the item's colour with its letter) of the chosen row; a first tap on a row chooses it and shows its picture, a tap on the chosen row or on the pane opens it. The accent is the draft's blue (`MINI_ACCENT*` in `mini_gfx.h`; was orange). Rows: Virtual display, Images, Music, Video, Server Tools (only with a host), Settings, Mini PDA. Settings and the other lists lost their summary lines too. Checked with the new **host renderer** (`tools/mini/hostrender/`: the real drawing code, a frame buffer, a script of taps, PNG out): home, no host, Settings, Pair. **Not built for the Mini:** the lock screen and the password screen of the Mini drafts (the CYD has no accounts to lock; a PIN for the Mini is a decision for the owner), the accent from an account (blue is fixed), the per-app colours.


### Mini additions, 2026-11-28 (built, seen in the host renderer; NOT run on the CYD: it is not flashed without the owner)
- **Accent colour:** Settings > Accent colour: eight colours, a tap applies at once; kept in the settings (`accent`), applied at every start before the first screen. The accent is now a variable (`mini_accent`, `mini_accent_set` with a lighter and a darker shade) instead of a fixed blue.
- **Password lock:** Settings > Password lock: set (two matching entries), change, remove (both ask for the current password) or lock now; the password is kept as a salted SHA-256 stretched 4000 times, never itself. When one is set the Mini shows a lock screen at power-up and does not go on (the desktop restart included) until it is typed; a wrong password is said and costs a pause that grows (1.2 s, 5 s, 15 s). No clock on the Mini, so the lock screen has none. Not done: locking after the screen has been idle.
- **Terminal soft keys:** a row of eight keys under the Terminal's keyboard: Up and Dn walk the last eight lines typed, `/ - . | ~ >` type themselves (the remote shell is line based, so there is no Tab, Esc or Ctrl).
- **Server apps and pages:** Server Tools' Apps entry and a node's Pages entry paint the server's apps from their descriptions (plan6.md).

## 1.2 restructure: refine the foundation, then build upwards (owner, 2026-12-14; PLAN ONLY, nothing changed yet)
**Ask:** "redo the core operating system ... a more optimal restructuring to support our new feature set": keep what works, tidy what grew by accretion. 1.2 ships with this and the UI overhaul (plan6.md). The old archives stay.

**Audit so far (read-only, 2026-12-14):**
- Tests are green: every CoreOS host test, 215 purrstrap tests. The pure logic lives in `components/coreos` (41 files, 9,400 lines, host-tested): that layer is sound and is the model for the rest.
- `PurrOS/main` is one flat folder of about 150 `purr_*` files (72,600 lines) with no sub-structure: shells (`purr_ipod`, `purr_w10m*`, `purr_android*`, `purr_tp*`, `purr_wh*`), catcall implementations (`purr_catrt_*`), platform glue, apps' built-ins, OOBE, Store, power. Dependencies are by `#include` of whatever is nearest (the most included headers: catrt 27, ui_service 26, settings 26, lvgl 23, kernel 21, net 20).
- `commands.c` is 7,304 lines and 236 functions: the serial/CLI command table, but also the real implementation of file ownership, apps, the developer folder, Wi-Fi, net install, the bootloader swap, trust status, accounts, security, modules, the app runtime platform and driver crash tracking. Logic that has no business being a CLI file.
- 144 `CONFIG_PURR` conditionals in `main` and 28 distinct options: board, shell and profile variation is done by `#if` inside files rather than by choosing files.
- The UI: see the audit in plan6.md.
- Not yet audited: flash use per slot and per profile, dead code and unused symbols, docs against code (docs/01-20), the catcall surface and its permission checks, the kernel component (7,000 lines), the drivers and Modules (15,500 lines), power paths.

**Proposed shape (to approve):** `main/` split into folders by layer, lowest first, each depending only downwards: (1) `platform/` boards, power, SD, display and input drivers' glue; (2) `services/` fs, accounts, network, Wi-Fi, apps, modules, updates, trust, bootloader swap, moved OUT of `commands.c` into files with a header each, so `commands.c` is only the CLI table calling services; (3) `catcalls/` the `purr_catrt_*` files; (4) `ui/` the new core (plan6.md) and `shells/<name>/` one folder per shell; (5) `apps/` the built-in apps (Settings, Store and companion, OOBE). Anything with logic that can run on a host moves into `coreos` with a host test first. Board variation by CMake file lists, not `#if`, wherever a whole file differs.

**Rules for the restructure:** behaviour preserving first (every step must leave all host tests and the VM boot test green, and the built images byte-comparable where nothing functional changed); no flash-format change, no key or trust change, no bootloader change without its own migration; a locked device is never weakened; one layer per commit series; plans and docs updated in the same step as the code.

**Order and approval gates:** (1) finish the audit (flash per slot, dead code, docs against code, catcall permissions, drivers, power) and write findings here; **gate: owner reads the audit**; (2) design: the target tree, the layer rules, the UI core API, what leaves `commands.c`; **gate: owner approves the design**; (3) core restructure in small commits (services out of `commands.c` first), VM run after each; (4) the UI core on top, iPod shell, Settings pilot, then Store, Developer Portal, OOBE, apps; (5) remove the old iPod/W10M sheet code, measure flash; (6) rebuild all, sign, T-Deck full flash, Waveshare gate, docs, release.

**Requirement added by the owner (2026-12-14): one file per board.** "Switch to single files for each new board and device: spit out a config file the SDK expects with the new hardware, and the OS just adopts it. At build time you edit a `config.yaml` or maybe a `toml`." The audit and the design must serve this.

**Where a board lives today (inventory, read-only):** (1) `sdk/boards/<id>.toml` (only `tdeck_plus` and `playtime`; `purr board build` turns it into the kernel board file and the `/etc/board.conf` profile; covers pins, buses, display, keyboard, touch, the essential drivers, the `status` of each part); (2) `PurrOS/components/kernel/boards/<id>.c` (5 files: heltec_v3, playtime, tdeck, tdeck_plus, waveshare154, partly generated, partly by hand); (3) `PurrOS/sdkconfig.board.<id>` (6) and `bootloader/sdkconfig.board.<id>` (6): flash size, PSRAM mode, partition table name, fonts, LVGL memory, default shell; (4) `PurrOS/partitions/<id>.csv` and `bootloader/partitions/`; (5) the Kconfig `choice PURR_BOARD` with derived capability options (`PURR_BOARD_COLOR_LCD`, the e-paper, node-session options); (6) CMake source lists chosen by those options (`main/CMakeLists.txt`) and about 144 `CONFIG_PURR` conditionals in the C files; (7) build tool knowledge: purrstrap, `make_release.py --board`, `make_hw_image.sh`, flash map v3 numbers. So adding a board means touching about eight places, and only (1) and part of (2) are data.

**Target:** the board file is the only place a person edits. Sketch (to be designed): `boards/<id>.toml` with `[board]` (id, name, chip, flash, psram), `[pins]`/buses/devices (as today), `[partitions]` (the flash map, or a named layout such as `v3-16mb`), `[capabilities]` (color_lcd, epaper, keyboard, touch, trackball, radio, gnss, node_session, ...), `[ui]` (default shell, screen size, input kind), `[bootloader]` and `[build]` extras. One generator (`purr board build`, shared by the SDK and purrstrap) writes everything derived: the kernel board `.c`, both `sdkconfig.board` fragments, the partition CSV, a generated `purr_caps.h` and a CMake fragment with the source lists. C code then tests capabilities (`PURR_CAP_*`), not board names or the Kconfig board choice, so a new board with known capabilities needs no source change. TOML, not YAML (the Python on both hosts reads TOML in the standard library; the SDK already does). The device side stays `/etc/board.conf` (discovered devices), unchanged.

**Questions the audit must answer:** which `#if CONFIG_PURR_BOARD_*` and capability branches are really about a capability and which are about one board's quirk (the latter become a named capability or a board file field); what a board file must express for the e-paper, the Heltec node and the Playtime that tdeck_plus.toml does not yet; whether partition layouts can be named and shared instead of copied; and how the release and image scripts read the same file so no board list lives in a script.

## 1.2 design (2026-12-14; DESIGN ONLY, GATE 2: waits for the owner)
The owner asked for a structured design, with one file per board and a cross-platform contract so a separate Android app can walk a person through the SDK, set up a new device and flash it over USB OTG, while the OS stays free to change inside (a new ESP-IDF is "a new update the app pulls"). The UI core is in plan6.md, the companion app in plan5.md; this section is the OS side and the contract between them.

### D1. Principles
1. **Layers, downward only.** platform -> services -> catcalls -> ui core -> shells -> apps. A lower layer never includes a higher one; a script (`tools/check_layers.py`, run with the host tests) reads the include graph and fails on a violation.
2. **Logic is host-testable.** Anything that decides something (parsing, policy, state machines, formats) lives in `components/coreos` with a host test; `main/` only wires hardware to it.
3. **Capabilities, not board names.** C code asks `PURR_CAP_COLOR_LCD`, never "is this a T-Deck". Board quirks become named fields in the board file.
4. **Data over `#if`.** A whole file that differs by board or shell is chosen by the generated CMake fragment, not by a conditional inside it.
5. **Frozen contracts, free insides.** What leaves the device or the repo (board file schema, release manifest, flash image layout, catcall ABI, shell ABI, description format) is versioned, additive within a major version, and tested by fixtures. Everything behind them may be rewritten.

### D2. Target tree of `PurrOS/main/` (first cut; file moves are mechanical and done a layer at a time)
| Folder | Holds (from today) |
|---|---|
| `platform/` | board glue: `purr_power_plat`, `purr_sd`, `purr_battery`, `purr_kbdlight`, `purr_radio_bars`, `purr_hwscan_plat`, `purr_drvpart_plat`, `purr_slot_trailer`, backlight and input drivers' glue, `purr_lvgl` (display port) |
| `services/` | what leaves `commands.c` (D3), plus `purr_settings`, `purr_netsettle`, `purr_sysupdate`, `purr_bootupdate`, `purr_lan_discover`, `purr_trust_os`, `login`, `purr_clock` |
| `catcalls/` | `purr_catrt*` (storage, power, media, radio, files, devices, msg, ui compat) |
| `ui/` | the new core: theme, toolkit, page stack, description renderer, key registry, compat mapper, fonts and pictures (`purr_ui_assets`, `purr_ui_config`, `purr_ui_service`) |
| `shells/<id>/` | one folder per shell (`ipod`, `w10m`, `android`, `type`, `wheel`, `epd`), each only its home, lock, status strip, navigation and its mapping of elements |
| `apps/` | built-in apps as descriptions plus providers: Settings, Store and companion, Developer Portal, OOBE and hardware setup |
| `cli/` | `commands.c` as the table only, `recovery_*`, `main.c` |

### D3. Taking `commands.c` apart (7,304 lines, 236 functions; section boundaries are in the file's own banner comments)
filesystem and file ownership (lines 139-415) -> `services/fsops`; apps (415-746) -> `services/apps` (on top of `coreos/appmgr`); developer folder (746-1003) -> `services/devfolder`; Wi-Fi (1003-1196) -> `services/wifi_cmd`; net install (1196-2031) -> `services/netinstall`; the bootloader swap (2031-2437) -> `services/bootswap`; secure status and trust (2437-2670) -> `services/trust_status`; accounts (2670-2990) -> `services/accounts`; security (2990-4832) -> `services/security`; purrctl (4832-5041) -> `services/purrctl`; modules (5041-6065) -> `services/modules`; app runtime platform (6065-6436) -> `services/apprt`; driver modules and crash tracking (6436-end) -> `services/drivers`. The CLI keeps only argument parsing and `purr_cli_printf` output. Each service gets a header and, where it has decisions in it, a `coreos` host test first. Done one section per commit, behaviour identical, the host tests and a VM boot after each.

### D4. The board file and the generator
One `boards/<id>.toml` per board, schema `schema_version = 1`: `[board]` (id, name, chip, flash_mb, psram_mb, psram_mode), `[power]`, buses, `[display]`, `[keyboard]`, `[touch]`, `[[device]]` (as today), `[partitions]` (`layout = "v3-16mb"` names a shared layout, or explicit `[[partition]]` entries), `[capabilities]` (list), `[ui]` (default shell, screen class, input kind: touch / keys / wheel / buttons / gamepad), `[bootloader]`, `[build]` (fonts, LVGL memory, extra source groups). Audit result that sets the capability list: of 75 board-name conditionals in the C code, 57 are `COLOR_LCD` (a capability) and only 18 name a board (Playtime 10, T-Deck Plus 3, Waveshare 2, T-Deck 2, Heltec 1); the other options are profile (full / minimal / recovery, 63 sites), shell (25), `EPD_FAST` (11), `NODE_SERVICE_SESSION` (8), `NET_ETH_W5500` (3). First capability set: `color_lcd`, `epaper`, `epaper_fast`, `touch`, `keyboard`, `trackball`, `wheel_input`, `gamepad_input`, `node_session`, `eth_w5500`, `lora`, `gnss`, `sd`, `battery_gauge`. The generator (one Python module shared by the SDK and purrstrap, `purr board build`) writes, into `out/board/<id>/`: the kernel `<id>.c`, `sdkconfig.board.<id>` for the firmware and the bootloader, the partition CSV, `purr_caps.h`, `board.cmake` (source lists) and the `/etc/board.conf` seed. Generated files are not committed; the build fails if the board file is invalid, with the checks `boards.py` already has plus capability consistency (a `touch` capability without `[touch]`). Kconfig keeps one string option `PURR_BOARD`. **Migration test:** for the six existing boards the generator must reproduce today's `sdkconfig.board.*`, partition tables and board `.c` (semantically; byte-for-byte where it can) before any hand file is deleted. Release and image scripts read the board file for the flash map, bootloader address and board list.

### D5. The UI core (detail in plan6.md)
Five layers (theme tokens; toolkit of about ten widgets written once; description v2 renderer + key registry; compat mapper for the old `ui` catcall; shells that own home, lock, strip and navigation only). Needed beyond v2 for the Store, Developer Portal and OOBE: a `wizard` kind (ordered steps, next/back, per-step validation), `text` (paragraph), `qr`/`image`, `badge`, a `confirm` dialog, progress with cancel, and section footers. All app and Settings screens are descriptions plus native providers served through the key registry (`purr_keys`: get, set, subscribe, permission check per key). Tier 2 `canvas` and the read-only `theme` catcall for apps that draw themselves; tier 3 is the existing full surface.

### D6. The cross-platform contract (what the companion app and the SDK both read)
A `spec/` folder in the repo is the single source of truth: JSON Schemas (board file, release manifest, repository index, `toolchain.toml`), the flash map versions (partition offsets and sizes per layout), and **test vectors** (valid and invalid board files with the exact errors expected, a sample manifest with its signature). The Python SDK and the app are both tested against the same vectors, so the two implementations cannot drift. Versioning: each file carries `schema_version`; additive changes within a major version; a reader refuses a higher major and says which app or kit version to update to. A release publishes `release.json` (version, per-board image list with sha256 and sizes, flash map version, `min_app_version`, the `toolchain` it was built with: ESP-IDF version, kit version) next to the existing signed manifests. Public keys are bundled in the app; private keys and passphrases never leave the signer's computer.

### D7. IDF upgrades and the app
Kernel, loader and KittenOS already update over the air. The second-stage bootloader does not (bootloader OTA is off: a wrong write at 0x0 bricks the device), so a new ESP-IDF, which changes the bootloader, reaches devices only by cable flash. That is exactly the companion app's job: it pulls the new `release.json`, shows what changes, and flashes bootloader, partition table and images at the right offsets over USB. The OS side keeps the promise by never making the flash map or the trust block depend on the IDF version.

### D8. Order, gates and tests
(1) audit finished and written here (flash per slot and profile, dead code, docs against code, catcall permissions, drivers, power); (2) **gate 2: owner approves this design**; (3) `spec/` and the board generator with the migration test (no firmware change yet); (4) `commands.c` taken apart, one section per commit; (5) layer folders and `check_layers.py`, replacing `#if` with capabilities; (6) the UI core and the iPod shell, then Settings, Store, Developer Portal, OOBE, apps; (7) remove the old iPod/W10M sheet code, measure flash (kernel slot is at 97.3 %); (8) release, T-Deck full flash, Waveshare gate. Tests at every step: all host tests, purrstrap and SDK tests, generator golden tests, layer lint, a VM boot and tour, and a flash-budget line printed per profile. **Risks:** a restructure of this size touching a 2.7 % flash margin (mitigation: measure after every layer; the W10M sheet removal pays for the toolkit); regressions on boards I cannot test (Waveshare, Heltec, Playtime: golden tests plus build-only checks); schedule (one release with both rewrites).

### D10. Modular and easy to maintain (owner, 2026-12-14: "modular, easy to update, way easier to maintain")
1. **Every module has the same four things:** a folder, a public header (the only thing others may include), a `README.md` of one page (what it is for, what it depends on, how to extend it), and a host test where it has logic. A module's private headers are not on other modules' include paths (enforced by the layer check, D1).
2. **Registries, not switches.** Where code today picks by `if/switch` on a board, shell, driver or app kind, it becomes a table that each module adds one row to: shells register an ops table (the shell ABI already is one), services register CLI commands (so `commands.c` has no list to edit), providers register the keys they serve, drivers register by `compatible`, element kinds register a painter per shell. Adding a thing means adding a file and a row, not editing five.
3. **One recipe per extension, written and tested:** *add a board* (write one toml, run the generator, run the golden test); *add a shell* (copy `shells/_template/`, register, list the elements it paints); *add an element kind* (reader, compiler, one painter per shell, a fixture); *add a service or a CLI command*; *add a catcall version*. Each recipe is a page in `docs/` and has a script or a template behind it, so the page cannot rot unnoticed.
4. **Size and shape limits checked by script:** no source file over about 1,000 lines without a written reason, no function over about 150, no module including a header above its layer, no `CONFIG_PURR_BOARD_*` outside the generated files. The script runs with the host tests and prints a table, so growth is visible before it is a tangle.
5. **Update safety:** each frozen contract (D1 point 5) has a version constant, a fixture, and a note in a `CHANGELOG` for that contract; a change that breaks a fixture cannot merge without bumping the version. The toolchain pin (ESP-IDF version, LVGL version, kit version) lives in one `toolchain.toml` read by the build, the release and the app (D6), so an upgrade is one edit plus a rebuild.
6. **Fewer build flavours.** Profile (full / minimal / recovery) stays, board and shell become generated inputs, and the test flavours (VM, debug) stay flags; the 28 `PURR_*` options are reviewed in the audit and each one is either kept, made a capability, or deleted.

### D11. Documentation is part of every step (owner, 2026-12-14: "after the audit, fold the documentation update into the plan")
**State today:** `docs/01` to `docs/20` and `sdk/docs/*` are stamped "Current as of PURR OS 1.1 (2026-11-08)"; several describe things that will move (11 the UI stack and shells says the iOS-style shell is "not written", though it is; 19 boards describes the old per-file board; 04 kernel and services, 05 catcall ABI, 06 app runtime, 16 apps, 17 sdk). The audit's "docs against code" pass lists, per file, what is wrong now; that list is added here when the audit is finished.
**Rule:** a step is not done until its docs are. Each step in D8 carries its docs:
| Step | Documents rewritten or added |
|---|---|
| spec/ and board generator (3) | 19 boards (one-file board), 02 flash map and partitions, 09 purrstrap, sdk/docs/03-boards, new `spec/README`, recipe "add a board" |
| commands.c split (4) | 04 kernel and services (the service list and where each lives), 20 tools and scripts, a README per `services/` module |
| layers and capabilities (5) | a new "code map" page (the folder tree, layer rules, how to run the layer check), 10 host tests, 18 emulator and VM |
| UI core (6) | 11 UI stack and shells (rewritten), 12 picture pack and fonts, 16 apps (elements, descriptions, providers), 05 catcall ABI (compat mapper, `theme`, `canvas`), recipes "add a shell" and "add an element kind", the SDK's app docs |
| removal and budget (7) | 15 power if touched, 01 boot chain if touched, flash budget table |
| release (8) | 08 updates and release channels (`release.json`, the app), 03 trust and keys, README, the credits and transparency pages, the changelog, every "Current as of" stamp set to 1.2 |
| companion app | its own docs: install, walkthrough, flashing over OTG, troubleshooting; plan5 kept in step |
**Checks:** a docs lint in the host tests (every relative link and every file or symbol named in a doc exists; every doc has a "Current as of" stamp; the stamp is not older than the last commit that touched the code it names, as a warning), and the test plan (`sdk/TEST-PLAN-2.0.md`) walked before the merge. Plans and docs are updated in the same commit as the code, as CLAUDE.md already requires.

### D9. Decided (owner, 2026-12-14)
(a) **App technology: multiplatform** (Kotlin Multiplatform core, Android UI first). (b) **Custom boards: built on the phone, no PC needed.** The app carries the full SDK and build support: a person changes a few settings, taps build, the phone compiles (the owner expects 10 to 20 minutes) and flashes over USB, or serves the image as an OTA from its own dev server (part of the SDK). Preferred: natively on the phone; fallback: a Linux ARM64 container (proot or a VM) on the phone; to be chosen by a prototype (D16). (c) The app serves OTA from the phone's own dev server as well as flashing over USB (answers the Wi-Fi question: yes, by serving, not by pushing). **Scope for now:** the OS, the app layout and handling, the command layer, the app manager, drivers and hardening (D12 to D15). The SDK rebuild comes after and is not designed here.
## 1.2 design, part 2: apps, drivers, commands and hardening (owner, 2026-12-14; DESIGN ONLY, part of gate 2)
**Owner's direction:** keep the core OS (it is solid); redo the app layout, the app manager (local and remote, from the earlier repository work, plan8.md), the commands, and driver management ("it works well, it needs to be a little hardened"); and look at all of it through the lens of GrapheneOS and a hardened mindset. "Some of our apps are going to be really [broken]" after the restructure, so apps get a migration path (D13.5).

### D12. Hardening, through the GrapheneOS lens
**What GrapheneOS does, and what carries over.** Its ideas, mapped to what this device can and cannot do (the ESP32-S3 has no MMU and no process isolation, one address space; that is the main limit and shapes everything below):
| Idea | PURR today (from the code read so far) | Proposed for 1.2 |
|---|---|---|
| Verified boot, rollback protection | signed boot chain (keys 3, 4, 5), trust block, dev-locked devices | audit rollback protection: a version floor in the trust block so an old signed kernel cannot be flashed back; the floor only ever rises |
| Smallest attack surface by default | Wi-Fi, CLI over USB serial, dev server, OTA, Store, proximity link, SD card are all present | an inventory table (what listens, on which transport, authenticated how, on by default or not); anything that listens is off until the owner turns it on; the USB CLI needs a signed-in admin (check) |
| Per-app sandbox and permissions | catcall boundary plus `purr_perm` (11 permissions, ask on first use, grants per user) | audit that every catcall checks its permission and validates every pointer and length an app hands in; fuzz the catcall boundary on the host (the fuzz folder exists); add a network permission (an app that did not ask has no network) and storage scoping (an app's own folder by default) |
| Memory-safety hardening (hardened allocator, mitigations) | freestanding apps loaded into PSRAM, relocator checked | stack protector and `-D_FORTIFY_SOURCE`-style bounds checks in the app toolchain and the OS build; heap canaries and poisoning in debug builds, a guard page where the chip's memory protection allows it; no writable-and-executable app memory where the loader can avoid it (audit what the S3 permits) |
| Sensors and radios as toggles | `link` and `radio` permissions exist | microphone, GNSS, radio, Wi-Fi and proximity each get a global kill switch in the status strip or quick settings, enforced in the service, not just hidden |
| No persistent identifiers, no telemetry | check | audit: no device-unique ID leaves the device without the owner asking (Wi-Fi MAC randomisation if the stack allows, the dev server and repositories get nothing but what a request needs) |
| Secure defaults, user-visible state | default account MEOW/MEOW on unattended install (on purpose), banner until changed | keep, but make the state visible and nag-free: a security status page (lock state, key ids, rollback floor, what listens, what apps hold which permission), one place |
| Exploit-resistant updates | signed OTA, bootloader OTA off | keep; add automatic reboot-to-install and an update that refuses a downgrade; hash-check after write |
| Auto-reboot when locked for long, USB port control | not present | an optional "lock then reboot after N hours" and a "USB data off while locked" policy, if the chip's USB-Serial/JTAG can be gated (audit) |
| Lockdown of the debug paths | dev mode off after install, locked devices never weakened | keep, and add a test that no code path weakens a locked device (a host test that tries every command as every role) |
**Threat model (to write in the audit):** a stolen locked device; a malicious app (signed or sideloaded); a malicious repository or a man in the middle on the network; a malicious SD card or file; a hostile device on the proximity link or Wi-Fi; a bad update. Each gets: what it can reach today, what stops it, what is missing.
**Deliverables:** `docs/` "Security model" page; `tools/check_security.py` host checks (catcall permission table complete, no `strcpy`-family calls in the catcall layer, every parser fuzzed); a hardening checklist per release.

### D13. Apps: layout, manager, local and remote
1. **One package layout, everywhere.** An app package is a signed container holding: `manifest` (id, name, version, abi, chip, permissions asked, licence), `app.bin` (the freestanding module, or none for a pure-description app), `ui/` (the compiled descriptions, plan6.md), `assets/`, and a `provides` list (catcalls or services it serves, e.g. a messaging service). The same package installs from the SD card, from the Store, from the phone's dev server or by the companion app. The on-device layout stays `<apps>/<id>/package.cat` (the filesystem is the truth; the registry is a rebuildable cache), plus `<apps>/<id>/data/` as the app's own storage scope.
2. **Manager as a library plus a service.** `coreos/appmgr` keeps the storage and registry (417 lines, host-tested); the new service adds: install, update, remove, rollback to the previous version, and a *transaction* (stage, verify, commit, with a journal so a power cut leaves the old version intact); dependency and `provides` resolution; permission diff on update (a new permission means asking again).
3. **Repositories (local and remote, from plan8.md):** one `source` abstraction with three kinds: a folder (SD card, local), a repository index over HTTP(S) (F-Droid style, JumpingJaguar), and a peer (the phone's dev server, a node). Every source returns the same signed index; `coreos/repo` and `repo_trust` (919 and 547 lines, host-tested) already do indexes and trust, they become the one remote path. Updates are checked on a schedule the owner sets, never silently applied for apps that hold sensitive permissions.
4. **Trust:** who may sign what stays as is (roles); added: per-repository pinned keys with rotation, a downgrade check on every package, and an "unsigned apps" switch that only an unlocked device may flip (never on a dev-locked one).
5. **Migration:** the catcall ABI and the old `ui` catcall stay, so signed apps keep working; an app that uses only catcalls needs no change. A list of the built-in and sample apps (Notes, Calculator, Clock, Files, Photos, Contacts, Messages, Store, storesvc, Beacon, Meshtastic, devices, gamedemo, surfdemo, viewdemo, rtdemo, hello, msgecho) is classified in the audit: *keep as is*, *convert to descriptions*, *retire* (the demos can become SDK samples).
6. **Where it is built:** the package format and the manager logic go into `spec/` and `coreos`, so the companion app and the SDK read the same format.

### D14. Driver management, hardened
Today (from the notes and code): drivers are `.cat` modules in a signed `drivers` partition (built-ins display, touch, keyboard, battery, backlight, trackball, planted in `/boot/drivers`), loaded by `compatible` from the board file or `/etc/board.conf`, with crash tracking and quarantine after a driver stops the device (2026-11-05). Proposed: (1) a **driver registry** keyed by `compatible`, one row per driver (the D10 registry rule); (2) **capabilities declared by the driver** (buses and pins it uses, the catcalls it serves, memory it needs) and checked against the board file before it loads, so a driver cannot touch a pin its board entry does not give it (the profile checks that exist for `/etc/board.conf` extend to every driver); (3) **staged load**: a driver is probed first in a guarded mode (watchdog, timeouts), then marked good; the crash quarantine stays and is visible in the security page; (4) **signature and version policy**: only the developer key and above may sign drivers, version floors apply as for apps; (5) the built-in set stays exempt from quarantine (known 1.0.24 hang); (6) driver updates go through the same manager transaction as apps (D13.2), with rollback.

### D15. Commands (the CLI) and the command layer
`commands.c` becomes a **registry**: each service registers its commands (name, help, role needed, handler) at start; the CLI only parses, checks the role, runs and prints. Every command declares the role it needs and the permission it maps to, so the "try every command as every role" host test (D12) can be generated from the table. The same registry feeds `purrctl`, the node terminal and the companion app's console, so there is one list of commands and one place to harden. Output is structured (a result code plus text) so the app can read it without scraping.

### D16. The companion app builds on the phone: what must be proven first
Honest limits, to be settled by prototypes before the plan depends on them: (1) **native execution on Android.** Since Android 10 an app targeting a modern API level cannot execute binaries from its own writable storage, and Google Play rejects workarounds; a Termux-style app works only when it targets an old API level or is distributed outside the Play Store. A **Linux container** (proot or a lightweight VM) avoids that but is slower. Recommendation: build the prototype both ways and measure. (2) **Toolchain on ARM64 Linux:** Espressif publishes `xtensa-esp-elf` for aarch64 Linux and ESP-IDF runs on it, so a container route is realistic; the IDF install (about a gigabyte) and the build cache are the storage cost. (3) **Time:** a full firmware build was over 10 minutes on the Mac; on a phone expect longer unless a prebuilt object cache per IDF version and ccache are used, so a settings-only change rebuilds only what the board file touches (the generated board, sdkconfig, partition table, caps header; the sdkconfig change itself recompiles a lot, which the prototype must measure). (4) **Keys:** building a custom board needs the person's own signing keys and passphrase on the phone; the passphrase is typed per build and never stored, as on the desktop (plan6 rule); the phone keeps the keys in the Android keystore. (5) **Dev server on the phone** for OTA: an HTTP server in the app; the device pulls from it through the existing net install path (a locked device accepts only what its trust chain allows). Decision rule after the prototypes: native if a build completes in under about 30 minutes and ships through a path the owner accepts for distribution; otherwise the container.

### D17. Order (adds to D8; the SDK rebuild is out of scope for now)
(1) finish the audit, now including: the threat model and attack surface inventory, the catcall permission and pointer checks, the app classification, the driver loader, the command table; (2) **gate 2: owner approves D1 to D17**; (3) `spec/`, board generator, golden tests; (4) command registry and `commands.c` split; (5) app package, manager transaction, sources; (6) driver registry and capability checks; (7) hardening items that need no hardware (rollback floor, permission and pointer checks, fuzz, security status page); (8) layer folders and capability conversion; (9) the UI core and conversions; (10) the prototypes for D16 run in parallel as soon as the app has a skeleton. Docs per step as in D11, plus "Security model" and "Apps and the app manager".

**Decided (owner, 2026-12-14): distribution and the build environment (D16).** The app is distributed **outside the Play Store** but kept "somewhat Google compliant" (follow Google's platform rules where they cost nothing; do not depend on a policy exception). An **embedded Termux-like environment inside the app** is accepted as the way to build on the phone; a Linux ARM64 container (proot style) inside the app is the same family and also accepted. Consequences to design for: (1) run the build as a **foreground service** with a persistent notification, because Android 12 and later can kill long background child processes (the "phantom process" limit) and a build takes 10 to 20 minutes or more; (2) the executables the environment needs (a proot-style launcher, a shell) ship inside the APK as native libraries, which Android allows to execute; the large toolchain and the IDF tree are data, run through that launcher, which is how current Termux-like apps cope with the restriction on executing downloaded binaries; (3) a clear storage and battery warning before the first set-up (the toolchain and IDF are about a gigabyte or more) and a "resume the download" path; (4) target a current API level where the build works, and test on at least one real recent Android version before we promise anything; (5) the prototype of D16 now compares only these two shapes (executables as native libraries plus launcher, or an old target API level) on build time, battery and reliability. The phone-side signing rule stays: keys in the Android keystore, the passphrase typed per build and never stored.

## 1.2 audit findings (2026-12-14, after the owner approved the design D1 to D17 as gate 2)
Done read-only; what was not covered is said at the end. Each finding names the step of D17 that fixes it.
1. **Tests:** every CoreOS host test, 215 purrstrap tests and the SDK tests ran green on 2026-12-14 (the SDK output was not read to its end).
2. **Catcall boundary (D12):** `catcall_get` (`purr_catrt.c:1286`) hands the table of any catcall to any app, with only two kind checks (`ui` and `game` need the matching app kind). Permission checks happen inside some catcalls (`power` 18 sites, `files`, `devices`, `store`, `messaging`, `radio`, `link`, `media`) and inside none of `storage`, `settings`, `ui` (compat) and `game`. Nothing checks that a pointer or length an app passes in lies in the app's own memory (`cc_read`, `cc_write` copy straight to or from the app's buffer; `settings.open` calls `strlen` on an app string). Because the chip has no MMU, a hostile app could hand a kernel address. Fix: step 7 (a pointer-range check in one helper, used by every catcall; a table of catcall to permission; a host fuzz of every entry).
3. **Network permission (D12):** no permission guards the network; any app that is given a catcall that reaches the network (the Store catcall is gated by `install-apps`, others are not) is not separated by one. Fix: step 7.
4. **Trust chain [corrected 2026-12-14 after reading the code]:** the rollback floor exists. `purrcfg` keeps a floor per component (8 slots); the OS raises it when a boot of that slot reaches healthy (`raise_floor`, `commands.c`); the bootloader applies it as enforce on every slot check (`purr_slotverify.c`); net install uses it in enforce mode. Gaps: (a) the OS-side verifiers that run before an image is written (six sites in `commands.c`: the swaps and installs at lines about 1636, 1798, 1965, 2131, 2320, 2488) and four in `recovery_loader.c` pass `version_floor = 0, enforce_floor = 0`, so a validly signed older image can be written and is only refused at the next boot; (b) apps and drivers have no floor at all (the 8 slots are for components); (c) the recovery loader may need to restore an older image on purpose, which is a policy decision for the owner. Fix: step 7 (pass the floor at the six OS sites; a floor per app and driver id; decide the recovery rule).
5. **Listeners (D12 inventory, first cut):** the device serves the proximity link and display host (`purr_rd_host.c`), LAN discovery (`purr_lan_discover.c`), the kernel's driver bus, and the console on USB serial. The HTTP dev server is on the host, not on the device. The CLI on USB serial is the one local entry point; role checks exist (`require_admin`, login) but I have not verified that every command declares a role: that is what the D15 registry makes checkable. Full inventory table: step 7.
6. **`commands.c` (D3, D15):** 7,304 lines, 236 functions, 13 banner-marked sections, all logic in one file; the CLI table and the services are not separated. Fix: step 4.
7. **Board conditionals (D4):** 57 of 75 board-name conditionals test `COLOR_LCD`; 18 name one board (Playtime 10, T-Deck Plus 3, Waveshare 2, T-Deck 2, Heltec 1); the other options in code are profile (full 32, recovery 24, minimal 7), shell (Type 12, iPod 9, Wheel 4), `EPD_FAST` 11, `NODE_SERVICE_SESSION` 8, `NET_ETH_W5500` 3, plus test and URL options. Fix: steps 3 and 8.
8. **Board data scatter (D4):** adding a board touches about eight places; only the SDK `.toml` (2 of 6 boards) is data. Fix: step 3.
9. **Flash budget (D8):** T-Deck Plus slots: kernel 0x220000 (2,228,224 bytes, 2.7 % free with the 2026-12-13 image), loader 0x1C0000 (98.1 % full), KittenOS 0x1C0000 (89.3 %). The loader is the tightest and has no UI core of its own planned; the UI core must be measured against the kernel slot after each layer (step 9) and the old iPod and W10M sheet code removed (step 9).
10. **Docs (D11):** 44 docs under `docs/` and `sdk/docs/`; all relative links resolve; all but three carry the stamp "Current as of PURR OS 1.1 (2026-11-08)" (15, 17 and 22 carry other stamps). Stale content already known: `11-ui-stack-and-shells` (says the iOS-style shell is not written), `19-boards` (old per-file board), `04`, `05`, `06`, `16`, `17`. The full per-doc list is written when each step touches the doc (D11 table).
11. **Apps (D13):** 18 apps in `Apps/` (beacon, calculator, clock, contacts, devices, files, gamedemo, hello, meshtastic, messages, msgecho, notes, photos, rtdemo, store, storesvc, surfdemo, viewdemo, plus `notes-ui-draft`); classification into keep, convert or retire is made in step 5.
12. **App manager (D13) [corrected 2026-12-14 after reading `purr_appmgr.c`]:** `coreos/appmgr` is 417 lines and host-tested; an install already is a transaction: it verifies, stages in `<name>.tmp`, checks the staged copy's hash, parks the old version as `<name>.old`, renames the new one in, and `purr_appmgr_recover` at boot puts the old version back after a cut (F-34) or clears leftovers; a package of an older or equal version is refused. What is missing for D13 is (a) keeping the previous version after a successful update so the user can roll back, (b) the permission diff on update, (c) the one source abstraction over folder, repository and peer (`repo` 919 and `repo_trust` 547 lines exist for the repository). Fix: step 5, smaller than first written.
13. **Repository size:** git tracks about 3 million lines in `archive/` and `PURR-OS-0.11/`; kept on purpose (owner).
**Not covered yet:** dead code and unused symbols, the driver loader read in detail, power paths, the per-profile flash numbers for the minimal and recovery profiles (needs builds), the SDK output, and the fuzz folder's coverage. Each is picked up where its step needs it (drivers in step 6, dead code in step 8, builds at each measurement).

## Step 3 progress (2026-12-14): spec/ and the board generator
Built: `spec/README.md`, `spec/board/README.md`, `tools/board/boardgen.py` (check, build, list), `tools/board/test_boardgen.py` (golden tests against the hand-written `sdkconfig.board.*` and Kconfig), new sections in `sdk/boards/*.toml` (`[memory]`, `[flash]`, `[ui]`, `[capabilities]`, `[sdkconfig]`) and three new board files (`tdeck`, `waveshare154`, `heltec_v3`; their pins and parts stay in the kernel `.c` files, marked `device_data = "kernel"`). **Decision of the day:** the board files stay in `sdk/boards/` (the kit and Studio read them there; moving them is part of the SDK rebuild); the generator reads them from there. **Not done:** the build does not use the generated files yet; bootloader sdkconfig and the kernel board file are not generated; named partition layouts; no C code tests `PURR_CAP_*` (step 8). Next in step 3: generate the bootloader fragment, a named-layout table, and a CMake `include()` of the generated file behind a switch so a build can use it without deleting the hand files.

## Step 4/7 first slice (2026-12-14): test commands out of release images, and a command check
- `PURR_DEV_COMMANDS` (Kconfig, default off): `plantmodules`, `planthelloapp`, `testdriverload`, `testkbdmodule` and `lvgldemo` plus the test blobs they carry (the hello app package, the hello driver) are compiled only when it is on. A released image no longer has bench commands (smaller attack surface, D12). Built on the scratch T-Deck Plus tree: the kernel image went from 2,168,384 to 2,165,360 bytes (about 3 KB). The boot path still uses `plant_temp_modules_ex` (only if missing); only the explicit command is gated. The VM and release scripts do not call these commands (grep, 2026-12-14).
- `tools/check_commands.py` lists every built-in command, its handler, its file, whether the handler checks for an administrator, and fails when a command whose help says "(admin)" has no admin check. First result: all "(admin)" commands check; many commands that touch hardware (`hwscan`, `sd`, `gps`, `radio`, `modem`, `hwdev`, `battery`, `purrctl`) declare no role at all (they run as whoever is signed in). Whether that is intended is a question for the D15 registry: each command will declare its role, and the check becomes a table check.

**Correction to D3 (2026-12-14, found while moving the accounts section):** the banner comments in `commands.c` do not match the code: the "Wi-Fi" section also holds `purr_net_setup`, the install confirmation menu and the start of net install; the "security, without a prompt" section is 1,848 lines; the "Modules" section is 1,024 lines with 39 references to statics defined elsewhere. The sections also share a few hubs: `s_fs` (the file system), `fail`, `need_fs`, `abs_path`, `require_admin`, `load_cfg`, `fs_allowed`. So the split goes in this order: (1) the hubs get a header (`services/cmd_common.h`, started: `fs_allowed`), (2) the self-contained clusters move (accounts: done, commit 09411741, kernel image +208 bytes and links), (3) the rest is cut along the real boundaries found by reading, not by the banners. Each move is a compile-checked, behaviour-preserving commit; a VM boot test is owed after a batch of moves, which needs the owner's go-ahead (standing rule: no emulator runs unless asked).

## Step 5 first slice (2026-12-14): rollback to the kept version (coreos/appmgr)
An update now parks the version it replaced as `<name>.prev` (one only; a later update replaces it) instead of deleting it. `purr_appmgr_rollback(fs, root, env, cfg, name, scratch, cap)` swaps the kept version and the current one in three renames, so the rollback can itself be undone; the kept package is verified again by the rules of an install (a damaged package, another app's package, a revoked key or a bad name is refused and nothing changes); `purr_appmgr_scan` ignores `.prev` folders, `purr_appmgr_remove` removes them, and a cut inside a rollback is resolved by the existing recovery (current version parked as `.old` first). Host tests: `test_appmgr` 143 to 174 checks, all pass; the T-Deck Plus scratch kernel builds and links (+128 bytes). **Not wired yet:** no command or screen asks for a rollback (the `apps` module and the Store need a "go back to the previous version" entry for an administrator, with a confirmation), and the extra flash a kept version uses is not measured (apps are small; the Store should show it). Also still to do for D13: the permission diff on update and the one source abstraction.

## Step 6/7 slice (2026-12-14): drivers may not drive flash, PSRAM or USB pins
Audit finding: the kernel's bus table (`purr_kernel.c`: `gpio_set_output`, `gpio_set_input_pullup`, `gpio_get`, `gpio_write`, `i2c_add_device`) passed any pin a loaded driver named straight to the IDF, so a driver (signed code, but running with the kernel's rights) could drive the chip's flash lines, and a negative or large pin number shifted a 64-bit mask out of range. Now `purr_pin_drivable(pin)` (kernel `purr_driver.c`, host-tested in `test_driver`: 136 checks) decides: refused are pins below 0 or above 48, USB 19 and 20, 22 to 32 (not on the chip or flash), and 33 to 37 only when the board's PSRAM is octal (`CONFIG_SPIRAM_MODE_OCT`; found in review: the Heltec V3's S3FN8 has no PSRAM and uses 35, 36 and 37 for the LED, Vext and the battery divider, so a single mask would have broken it). -1 ("this part has no such pin") is skipped silently as before; any other refusal is logged once per pin as a warning. The ESP32 (CYD) rule excludes 6 to 11, 24 and 28 to 31. Compiled on the T-Deck Plus scratch tree (kernel image +400 bytes). **Owed on a device:** boot a T-Deck Plus and read the log for "refused" lines (there should be none: every pin the boards use is allowed, checked against the board files by grep); the Heltec and Waveshare images were not built here. Still open for D14: a driver may still drive any pin that is merely drivable, not only those its board entry gave it (the per-driver ownership check needs the caller's identity), and the driver loader's staged probe.

**Note (2026-12-14): the test suites leave temporary folders.** Running the purrstrap and SDK suites leaves about a hundred folders in the temp directory (up to 46 MB each; the Claude temp area `/tmp` is a 1 GB tmpfs and filled up at 8:15 PM, which made one run fail with "no space left", and cost one rerun). Run them with `TMPDIR=/home/user/tmp/testtmp` and delete the folder afterwards. About 860 older entries from earlier days (`/tmp/tmp*`, about 700 MB) are still there; they were not removed because it is not known which belong to the owner's own work. A cleanup step in the test runners (remove what they create) is a small to-do under D10.

**Refinement of audit finding 4 (2026-12-14, after reading the six sites):** the kernel, KittenOS and loader updates go through net install, which does pass the floor and enforces it (`commands.c:1343`). Of the six `version_floor = 0` sites, two must not enforce (1965: the check that decides whether to raise a floor; 2488: the status report of the three slots), so the real gaps are the two module install paths (1636, 1798: system modules, which have no floor entries) and the two bootloader swap checks (2131, 2320: the bootloader has no version scheme yet, per the comment at `purr_slotverify.c:130`). So "downgrade protection before writing" needs (a) floor entries for modules and (b) a version scheme for the bootloader first; neither is a one-line change, and both belong with the D13 floor per app and driver id. The four sites in `recovery_loader.c` stay at zero until the recovery rule is decided. No code changed.

## Step 9 prerequisite built (2026-12-14): the key registry (`purr_keys`)
`coreos/purr_keys.h/.c` (host-tested, `test_keys`, 182 checks): the one place where a value a form screen binds to is named, typed, guarded and observed (D5). Keys are `sys.*` (served by the system) or `app.<id>.*` (an app's own; the registry refuses a name outside the namespace of whoever registers it, so an app cannot take a system name or another app's). Types bool, int (min, max, step), text (maxlen, no control characters), choice (index); a value is validated and normalised before a provider sees it. Guards: read-only, secret (only the system reads it; observers are told "changed" with an empty value), admin-only change, admin-only read, and a permission (`PURR_PERM_*`) an app must hold; an app reaches only its own keys and the system keys its permissions open, a system key with no permission is the system's alone. Observers by name prefix; `purr_keys_changed` for a provider's own changes; `purr_keys_unregister_app` when an app stops. Compiled into the T-Deck Plus scratch kernel: no size change (nothing uses it yet, the linker drops it). Next: the iPod shell paints `form` elements from `purr_uidesc` v2 and reads and writes their values through this registry; the first providers are `sys.net.wifi.enabled` and `sys.net.status`.

## Step 9 prerequisite built (2026-12-14): the form model (`purr_form`)
`coreos/purr_form.h/.c` (host-tested, `test_form`, 51 checks): turns a `form` screen of a v2 description plus the key registry into rows a shell paints, and turns input into what happens next. Row kinds: section, info, link, toggle, choice, slider, field, button, progress, status and a list placeholder; each row says whether it takes focus, its switch state, slider position and range, a field's hint or its masked value (a secret shows only stars), whether it opens something (chevron), and whether the caller may change it (`enabled`, from the new `purr_keys_can_set`). Input: `purr_form_activate` (a toggle flips, a choice asks for a pick page, a field asks for the text page, a link or button opens a screen or runs an action), `purr_form_adjust` (left and right move a slider one step, stopping at its ends, or set a switch), `purr_form_pick`, `purr_form_commit`; every change goes through the registry, so type, range and permission are checked once. A key without `sys.` in an element is the app's own (`app.<id>.<key>`). Host tests: `test_keys` 187, `test_form` 51. Compiled into the T-Deck Plus scratch tree (nothing uses it yet). Next: the iPod shell paints these rows (grouped rows, the iOS 6 switch, a bar for the slider, a pick page, the text page) and the Network page becomes the first description with `sys.net.wifi.enabled` and `sys.net.status` served by a native provider.


### Progress note (D6): release.json
`tools/release/make_release_json.py <release-dir>` writes `release.json` (schema 1, spec/release/README.md) from the manifests and the partition CSVs, verifying size and sha256 of every named file; `--check` only verifies. Run against the scratch 1.2 release: 36 components, 3 boards, 0 problems. Not yet part of `make_release.py`'s end step (owner packages the release); toolchain pins are passed on the command line until `toolchain.toml` exists.

### Progress note (D10): toolchain pin
`spec/toolchain.toml` pins ESP-IDF 5.3.5, the component-manager range and the LVGL range; `tools/check_toolchain.py` fails when `sdk/purrsdk/source.py` or `PurrOS/main/idf_component.yml` disagree (0 differences today). The companion app reads this file to know which compiler to fetch; `make_release_json.py` still takes the pins on its command line (to be read from here next).

### Progress note (D12): the pointer-range helper
`purr_userptr` (`include/purr_userptr.h`, `src/purr_userptr.c`, 34 host checks) is the one rule for "may this app touch this buffer": a per-app set of up to 6 ranges (image, stack, grants) with read/write modes; `purr_up_ok(set, p, len, need)` refuses NULL, wrap-around, a byte over either end, a write to a read-only grant, and a span across two ranges; `purr_up_str_ok` finds the NUL inside one readable range, so `strlen` on an app string cannot run off. Not yet wired: the runtime must fill the set when it loads an app (image and stack bounds) and each catcall that takes a buffer (`cc_read`, `cc_write`, `settings.open`, the `ui` and `files` entries) must call it; that is the next D12 step and will be done catcall by catcall with `spec/catcalls.toml` gaining a "checks pointers" column that `check_catcalls.py` verifies.

### Progress note (D12, 2026-12-15): the pointer rule is wired into the first catcalls
Each app's slot (`rtdev_t`) now carries a `purr_up_set_t`: its image (the data view and the code view, from the new platform hook `image`, sized by `heap_caps_get_allocated_size`) and its task stack (added when its task starts). `purr_catrt_ptr_ok` / `purr_catrt_str_ok` (purr_catrt.h) answer for the calling app, and answer yes when the caller is not an app task. Guarded so far: `console` (write, print), `app` (info, post_self), `settings.open`, `storage` (open, read, write, mkdir, remove, stat, list incl. the callback address), `files` (every path through `path_ok`, home, list, stat, read; `purr_catrt_files_load` uses the unchecked `read_impl` because its buffer is the kernel's). One log line per app on its first refusal. NOT yet guarded: `ui` (32 entries), `messaging` (31), `devices`, `power`, `radio`, `link`, `media`, `game`, `store`, `event`, `sched`. The scratch T-Deck Plus kernel builds (0x2111f0 bytes). Not yet run: the VM test (apps that pass globals and stack buffers must still work; a refusal shows as "outside the app's memory" in the log).
