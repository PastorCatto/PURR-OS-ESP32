# plan5: the PURR developer kit (SDK), a self-contained download

**Source of truth for this work.** Re-read after any context compaction. Update the Status table and
the Session log as work happens. Started 2026-10-26.

## Goal

One download that lets someone write, build, sign, run and ship things for PURR OS without this
repository and without ESP-IDF installed:

- **Apps**: pre-compiled, signed `.cat` images (`AppSDK/SPEC.md`).
- **Drivers**: loadable driver modules built against the driver bus ABI (`Drivers/SPEC.md`).
- **Flavors**: your own build of PURR OS, with your own keys, board, recovery manifest and network backend
  (`SECURITY.md` section 14).

And a way to **run all three without hardware**: the emulator, with the VM-flavor image, so a developer
sees their app work (and their driver, and their flavor boot) before touching a board.

## Owner decisions (2026-10-26)

- Scope: the **whole developer kit**: apps, drivers and flavor tooling behind one command.
- Delivery: a **self-contained, versioned download**. No ESP-IDF, no repo checkout, no Python install needed.

## What exists today (so we do not rebuild it)

| Piece | State |
|---|---|
| `AppSDK/SPEC.md`, `purrstrap apps new/build`, one template (`AppSDK/templates/unprivileged`) | partly built; the app ABI is minimal (`purr_app_abi.h`: `on_create`, `on_destroy`, one `console_print`) |
| `purrstrap modules build` (compile, relocate, pack for kernel modules, drivers, apps) | works, uses the ESP-IDF xtensa toolchain found on disk |
| `purrstrap keys` (generate, sign, verify, trust-block) | works; needs the `cryptography` package |
| `purrstrap coreos build --flavor vm`, `coreos package-component`, `coreos slot-image`, `bootpkg build` | work (plan4) |
| Emulator: Rust shell + patched QEMU, W5500 VM board, secure VM image under `Testrun/vm-secure/` | works (plan4) |
| ABI headers: `purr_abi.h`, `purr_app_abi.h`, `purr_module_abi.h`, `purr_driver_bus.h` (driver bus ABI v4) | exist, owned by coreos and kernel |

## What does not exist, and the problems that come with it

1. **The apps tool does not run here.** It needs Python 3.11 (`tomllib`); the machine has 3.9 (the IDF
   environment's). A self-contained kit ships its own Python, or vendors a TOML reader.
2. **The toolchain is 711 MB** (`xtensa-esp-elf`, the whole ESP-IDF one). The kit needs only the compiler,
   assembler, linker, `objcopy`, `nm`, `readelf` and `libgcc` for Xtensa. That trims to a fraction.
3. **The emulator is not relocatable.** The QEMU binary links MacPorts libraries by absolute path
   (`~/macports/lib/...`). A download needs them bundled and re-pointed, or QEMU built statically.
4. **The app ABI is a stub.** There is no catcall dispatcher, no mini-library, no event loop, so there is
   little for an app to do besides print. The SDK should document that honestly and grow with the runtime.
5. **No `run` path.** Nothing installs a `.cat` into the VM and starts it. Needs a way to put an app on the
   VM's `root` filesystem (or the app store partition) and run it from the shell.
6. **Keys.** A developer needs signing keys that the VM image trusts. The kit ships a published, clearly
   labelled **test key** (developer role) and a VM image built to trust it in development mode; production
   keys are the developer's own (`SECURITY.md` section 14).
7. **Host platforms.** macOS Intel is the only machine here. The layout should not assume it, but a first
   download is built for the host we have; others follow.

## Design

### The `purr` command

One entry point (a small launcher that runs the bundled Python), thin over purrstrap:

| Command | Does |
|---|---|
| `purr doctor` | check the kit is whole and the host can run it (toolchain, emulator, python, keys) |
| `purr new app <name>` / `driver <name>` / `flavor <name>` | scaffold a project from a template |
| `purr build` | build the project in the current folder (reads its manifest) |
| `purr sign` | sign with the project's configured key (the test key by default, in development) |
| `purr verify` / `purr inspect` | check a signature, show a header |
| `purr run` | build, sign, put the result in the VM, boot it in the emulator window and open the shell |
| `purr emulator` | open the emulator on a chosen image (default: the kit's VM image) |
| `purr keys new` / `keys test` | generate your own keys; show the published test key |
| `purr flavor build` | build your flavor's OS (needs the full OS source; see open question 1) |
| `purr package` | produce the release bundle for an app or driver |

### The bundle (one folder per host)

```
purr-sdk-<version>-<host>/
  bin/purr                   launcher
  python/                    bundled Python (3.11+) with cryptography
  toolchain/                 trimmed xtensa-esp-elf (compiler, binutils, libgcc, newlib headers if needed)
  include/                   the ABI headers, versioned: purr_abi.h, purr_app_abi.h, purr_module_abi.h, purr_driver_bus.h
  lib/purrstrap/             the existing build tool, pinned to this SDK version
  emulator/                  the emulator app, patched QEMU and its libraries, board files
  images/                    the VM image(s): enforce-mode, trusting the test key in development; blank eFuse file
  keys/test/                 the published developer-preview test key (insecure by design)
  templates/                 app, driver, flavor starters
  docs/                      reference and guides
  VERSION, SDK-MANIFEST      version, file list and hashes (the kit verifies itself)
```

### Versioning

The kit has one version. It records the ABI versions it contains (`PURR_APP_ABI_VERSION`, driver bus ABI,
module ABI) and a project pins the kit version it builds with, so an old project can rebuild with an old kit
(`AppSDK/SPEC.md` section 7). A built app or driver records the kit version in its manifest.

### Testing the kit

- Every template builds with the kit, passes the import check, and is signed and verified.
- A smoke test runs inside the emulator: install the built app into the VM, run it, check its console output.
- `purr doctor` runs in CI on each host the kit ships for.

## Phases

| # | Phase | Result |
|---|---|---|
| 1 | Make the existing tools run self-contained: fix the 3.9 / `tomllib` problem, pick the trimmed toolchain set, write `purr doctor` and a pinned-layout builder script (`sdk/build-kit.py`) | `purr new app` and `purr build` work from a bundle folder on this machine |
| 2 | Keys and signing: published test key, `purr sign`, development-mode trust in a kit VM image | a built app is signed and verifies |
| 3 | The emulator in the kit: relocate QEMU, bundle the emulator app and the VM image, `purr emulator` | window opens from the bundle with nothing else installed |
| 4 | `purr run` for apps: put a `.cat` on the VM and run it | `new -> build -> sign -> run` shows the app's output |
| 5 | Drivers: driver template, `purr build` for drivers, run in the emulator against a board file with the device modelled | a sample driver loads in the VM |
| 6 | Flavors: `purr flavor` (keys, board, recovery manifest, network backend), build and boot in the emulator | a custom flavor boots in the VM |
| 7 | Docs, versioning, the release script, `purr package`, checks, and the other host platforms | a downloadable, versioned kit |

## Open questions (need an owner decision)

1. **Flavors need the OS source.** Building your own flavor of the whole OS needs the kernel, coreos and
   bootloader code, which is much larger than the kit and needs ESP-IDF. Options: (a) the kit ships prebuilt
   OS components plus the tools to repackage and re-sign them with your keys and config (no ESP-IDF); (b) the
   kit ships the OS source as a separate download and `purr flavor build` drives ESP-IDF; (c) both. This
   decides how big phase 6 is. Recommendation: (a) first, (b) later.
2. **Licence and publishing.** What licence the kit ships under, where it is hosted, and how the published
   test key is announced.
3. **Python.** Bundle a standalone Python (about 30-40 MB per host), or make the tool pure Python 3.9+
   compatible and require a system Python? Recommendation: bundle.
4. **Host platforms for the first release**: macOS Intel only, or also macOS arm64, Linux and Windows.
5. **App ABI.** The SDK can only offer what the runtime has (`console_print`). Do we ship now on the minimal
   ABI and version it, or wait for the catcall dispatcher and mini-library?

## Status

| # | Item | State (2026-10-29, after the overnight build) |
|---|---|---|
| 0 | Plan written, scope and delivery decided | done |
| 1 | Driver framework: bus ABI 6 (UART), driver classes, named-value config, class registry | done, host-tested (all C host tests pass, 2026-10-29) |
| 2 | Reference drivers: GPS (NMEA), LoRa (SX126x), LTE modem (AT), Wi-Fi (ESP-AT), Bluetooth (HCI H4), trackball | written; **41+ host tests pass** against a Python bus (`sdk/tests/test_drivers_host.py`); built as modules (`out/drivers/*.cat`, unsigned); **not run on a board** |
| 3 | `purrsdk` library + `purr` CLI: inspect (pure-Python signature check), keys, new, build, sign, release, serve, publish, flash, brand, board, config, doctor | done, 72 tests |
| 4 | PURR Studio (Metro web app, local server): drop-an-image inspector, projects, keys, boards (pin map), brand (live boot-screen preview), release, server, configure (settings, apps, trust block), flash, doctor, docs | done; looked at in headless Chrome; the drag-and-drop gesture itself was not exercised (no way to drag in a headless browser), the upload route behind it is tested |
| 5 | Flavors: `brand.toml` -> boot package (names, wordmark, colours) and the system's visible names/first accent | boot package rebuilt with a flavor and checked in the binary; the shell, loader and KittenOS use `PURR_BRAND_*` (compile-checked in all three profiles; **not run**, default values are the stock strings) |
| 6 | Kit builder (`sdk/build-kit.py`): bundled Python 3.12 + cryptography + esptool, trimmed xtensa toolchain, headers, purrstrap, prebuilt parts, manifest | done (0.1.0 was the first kit; the current kit version is 1.1.0, see the 2026-11-06 inventory below); first kit at `~/Desktop/PURR-SDK/purr-sdk-0.1.0-macos-x86_64` (about 330 MB) works with the system Python; bundled Python 3.12 verified on this Mac after the stall cleared; the 74 SDK tests pass under it |
| 7 | Firmware consumers: `gps`, `radio`, `modem` shell commands; the T-Deck Plus board lists its GPS and radio | built in all three profiles; **not flashed** |
| 8 | Emulator in the kit (Showtime Part A, 2026-11-06) | the kit builder bundles a relocated QEMU, the window, the headless runner and board files (`emulator/`, +39 MB, kit 364 MB); `purr emulator` and `purr run` drive it; the kit built end to end and `purr doctor` finds it. **Run end to end only as far as the Developer Portal's server page**: the Find servers tap hit an emulator panic (see showtime1.md). No VM image ships in the kit yet |
| 9 | Phase D of plan6 (app lifecycle in the SDK) | not started |

## Session log

- 2026-10-26: scope set (whole developer kit, self-contained download); surveyed what exists (above);
  plan written. Nothing built yet.
- 2026-10-28/29 (overnight, owner away): built items 1-8 above. Commits: driver classes and bus ABI 6; GPS and LoRa drivers; `sdk/` (library, CLI, Studio, templates, docs, kit builder); branding;
  AT modem, ESP-AT Wi-Fi and HCI drivers; trackball driver; firmware commands. Things worth knowing:
  - **macOS stopped starting any newly built program** from about 22:48 (processes sat in the "U" state, even tiny C programs). Cause, found next morning: a "debug other apps" authorization prompt was waiting for
    an answer (probably from force-killing lldb/debugserver earlier). Answering it cleared everything. Meanwhile the drivers were tested by loading them as shared libraries from Python
    (`sdk/tests/driverhost.py`), which found real problems: a two-digit GPS year read as 2094, a LoRa probe that could not tell an absent chip from a present one, modules that needed memcpy.
    The C host tests then ran too; two wrong expectations in `test_drv_gnss.c` (my arithmetic) were fixed.
  - `purrstrap`'s module build now passes `-fno-tree-loop-distribute-patterns` (new modules only; nothing already signed changed).
  - The T-Deck Plus GPS is on GPIO 43/44, which are also UART0's default console pins. UART1 moved onto them takes over the pins; the USB serial port keeps carrying the logs (it is the console's second output).
  - The radio's reset is left unset: LilyGO wires it to GPIO 17, the touch controller's reset line.
  - Not decided by anyone: the kit licence (`LICENSE-TODO`), and whether the kit's bundled Python should be verified on a second Mac before it is handed out.

## Absorbs plan6 phase D (owner, 2026-10-28)
Plan6 phase D (SDK side of the app runtime) is a phase of this kit now. It includes the lifecycle rule: unload apps that are not
displayed, freeze those that stay open. See plan6 for the runtime design.

### Background cap (owner, 2026-10-28)
At most 5 apps stay resident in the background at once: 3 user apps (frozen when not shown, see above) and 2 service apps. A service is the
small daemon half of an app (the Meshtastic radio loop is the model); it has no screen, stays running, and on real hardware runs on a
30-60 s alarm that wakes the device out of light sleep (plan10: `wake-alarm` permission, 5 s floor, wake window, three-overrun cut-off).
Over the cap, the oldest frozen user app is unloaded; a new service is refused with a message when both service slots are taken.
Open: whether a service is a second entry in the same package (manifest `[service]`) or its own package; the cap numbers as Kconfig values.

### Decided (owner, 2026-10-28)
- A service is a second entry in the same package (manifest `[service]` section): one install, one signature, one update.
- The background cap is computed at boot from the PSRAM size, not fixed. 8 MB: 3 user apps + 2 services. 4 MB: 2 user + 1 service.
  2 MB: 1 user + 1 service. Other sizes interpolate (a table in firmware, one row per size class); a Kconfig override can lower it.

### App lifecycle, decided (owner, 2026-10-28)
- **Leaving the screen:** the UI half is unloaded. An app that is mid file transfer, holds an open connection, or is talking to hardware does not stay
  frozen as a whole: its UI is closed and a small **companion service** (the `[service]` entry in the same package) carries on, finishes its turn
  and closes cleanly. Frozen apps (anything that must keep its memory) still count against the user slots (3 / 2 / 1 by PSRAM).
- **Services:** no UI, about 64 KB, CPU wake window only, no screen wake lock. A service may post a **notification** (messaging apps such as Meshtastic);
  the notification wakes the screen. That goes through the permissions manager (`notify` permission). Permissions are asked at first launch; "just
  once" and "don't allow" ask again every time (current behaviour, keep). Three wake-window overruns in a row switch the service off and tell the user.
- **Over the cap:** the oldest frozen/unloaded-candidate app is closed and the shell shows a short notice ("Closed Notes to free memory"). If the app has
  a companion service still running, the notice says so ("Closed Meshtastic; its service is still running"). Before closing, the app gets a
  `PURR_APPEV_SAVE` event (save now); apps may also autosave.

## Boot menu key mapping (owner, 2026-10-28)
The bootloader's menu opens when Space is held at power-on. The key is meant to be a setting the owner can map to any key, and the SDK should expose that mapping (so a
keyboard layout or a custom board can choose its own). Stored with the boot configuration; the bootloader reads it before the boot package loads. Not built: the quieter
bootloader redesign (menu only when needed, Fast startup, 20 s fall-through, "PURR OS!" logo) is waiting on the owner's approval of the preview.

## Owner answers before the overnight start (2026-10-28)
- **Flavors:** both, source later. The first kit repackages and re-signs prebuilt OS parts with the developer's keys and settings (no ESP-IDF); building from source is a separate, later download.
- **Python:** bundle a standalone Python (about 30-40 MB), so the kit needs nothing installed.
- **Hosts:** this Mac only for the first kit. The folder layout stays host-neutral (`purr-sdk-<version>-<host>/`), so Linux and Windows kits can follow.
- **Emulator:** I may run it while the owner is away, for the kit's smoke tests only: one short run at a time, stopped when done (see memory no-emulator-runs: the owner does not want it run otherwise).
- Defaults I chose (change on request): kit files carry a placeholder licence notice (`LICENSE-TODO`) until the owner picks one; the kit is built into `~/Desktop/PURR-SDK/` and the repo keeps only its sources under `sdk/`.

## Overnight build (owner away, 2026-10-28): scope as the owner set it
- Independent drivers for **LTE, Wi-Fi, Bluetooth, GPS, LoRa** (driver classes, templates, reference drivers, host tests).
- The server part: `purr serve` (dev server and repository tooling) inside the kit.
- A self-contained **Python UI app (PURR Studio)**, Metro design language, friendly voice, drag-and-drop of a pre-built image to verify it and see what to do next, and many tools
  for creating and configuring every part of the OS.
- The emulator is NOT part of this job (the owner works on it separately as a fork of the ESP32 emulator): leave a hook only.
- The end goal: a 100 % supported T-Deck Plus built through the SDK, GPS and LoRa included. Inventory and status: `sdk/DESIGN.md`.
- Design details and order of work: `sdk/DESIGN.md`. Nothing is released, flashed or put on the dev server tonight.

- **Branding (owner, last request):** a flavor's names, wordmark and colours are data (`brand.toml`), applied to the boot package, loader, KittenOS and shell; Studio gets a Brand tool with a live preview. Design in `sdk/DESIGN.md`.

- 2026-10-29: `purr repo` (init, add, build, release, endorse, verify) and the repository tool in Studio; Repositories/SPEC.md. See plan8.


## App lifecycle: frozen apps, eviction, service slots (2026-10-31, built; host-tested, compile-checked, NOT run on a device)
The rule from "App lifecycle, decided" above, in code:
- **Frozen.** An app that leaves the screen and may not run in the background (not background-ok, or over the service cap) goes SUSPENDED and its task is frozen. The runtime
  never suspends a task from outside (it could be inside littlefs or waiting on the UI task, holding their locks). `host_freeze` queues a "freeze" message behind whatever the app is
  doing; the task parks itself on a semaphore when it reaches it. `deliver()` thaws first, so RESUME, DESTROY and events always reach a running task; teardown thaws too.
  Freezing drops its screen and CPU wake locks and cancels its alarms (`on_frozen` in `purr_catrt_power.c`).
- **Caps.** `cfg.max_frozen` / `cfg.max_services`, set at boot from the PSRAM size by `purr_rt_caps_for_psram` (8 MB class 3 + 2, 4 MB 2 + 1, smaller 1 + 1). `/etc/apps.conf`
  `general:max_frozen` and `general:max_services` can lower them, never raise them. Over `max_frozen`, the app unused longest is closed (persistent and pinned apps are skipped, the app just
  brought to the front never is) after an `evicted>>id,name` event; it saved its state when it left the screen. A new daemon over `max_services` is refused (`PURR_RT_E_SERVICES`,
  `refused>>name,service-slots`); a background-ok app that cannot get a slot is frozen instead.
- **Notice.** The runtime's event sink keeps a one-line notice ("Closed Notes to free memory", "X cannot run in the background: no free slot"); the shell's clock timer takes it and
  shows it on the status strip (`purr_catrt_take_notice`). The runtime task never waits on the UI.
- Tests: `test_runtime.c` (273 checks): freeze before no delivery, thaw before RESUME and DESTROY, eviction order, protected apps, service cap and fallback, PSRAM table, config clamp.
- Not done: the companion-service half (a `[service]` entry in the package: a UI app's service carries on when its UI is closed) and the `PURR_APPEV_SAVE` autosave nudge before eviction. The
  "unload instead of freeze" case (an app with nothing to keep) is not distinguished: every non-service app is frozen, then evicted when the cap is hit. The device checks still to make: park
  and thaw a real app (Notes, Files) several times, with a timer running and with a permission prompt up.

## Game packages (2026-11-01; tool built and tested, nothing runs on a device yet)
Emulators and games are PURR application packages (a signed `.cat`, image type APP, installed and updated like any app), so they can be added to any device and updated one at a time.
- `purrstrap games package|inspect|target` (`purrstrap/scripts/games.py`, tests in `purrstrap/tests/test_games.py`). A manifest with `kind = "game"` and a `[game]` section (systems, extensions, needs: buttons, audio, minimum display) is wrapped as a PGAM payload (JSON metadata + the application image) with the app subtype flag `0x10` (APPF_GAME_IMAGE), so nothing mistakes it for a relocatable module. Format described at the top of `games.py`.
- `payload = "image"` (a complete ESP-IDF application image, built for one board) works in the tool. `payload = "module"` (portable across devices, built on the game interfaces) is not built.
- `purrstrap games target` writes a Retro-Go target (`config.h`, `sdkconfig`, `env.py`) from a board file's new `[game]` section (button map, menu GPIO, screen MADCTL; the display, SPI, SD, audio, battery and power pins are read from the existing sections), so a new device is a board file, and registers it in Retro-Go's `config.h` plus one small `rg_input.c` patch. Checked: the generated T-Deck Plus target has the same pins, storage, audio, screen and battery settings as the hand-written one (a test), and its launcher builds to within 16 bytes of the hand-written build.
- First set of signed packages for the T-Deck Plus: a launcher and four emulator applications (NES/PC Engine/Game & Watch/Lynx/Master System/Game Gear/ColecoVision, Mega Drive, MSX, DOOM), 0.67 to 1.06 MB each.
- **Not built, needed before any of it runs on a device:** loading an image package (flash slots for app images, a bootloader start-and-return, the trust rule, the Store installing them), and the `game` app kind with the game surface, audio and input interfaces for the portable module payload.

## Continued by Showtime Plan 1 (2026-11-05)
The SDK is brought up to spec with the standalone emulator inside it in Part A of [showtime1.md](showtime1.md) (owner-approved, waiting for the owner's keyword).

## Inventory, 2026-11-06 (Showtime Part A, step 1: checked, not remembered)
| Claim | Checked |
|---|---|
| SDK tests | 111 pass (was 74/96; two were stale: the driver `Device` struct's `defer` byte, the board profile's keyboard devices; both fixed) |
| purrstrap tests | 128 pass, 4 skipped |
| C host tests (`coreos/test/host`) | all pass (34 programs) |
| Kit version | 1.1.0 in `purrsdk/__init__.py`; a 1.1.0 kit was built into scratch only (not placed on the Desktop) |
| Emulator in the kit | built and relocated; QEMU runs from a copy with its original library folder hidden; one 75 s headless boot of the secure VM image checked |
| `purr run` | works up to the Portal's server page on the 1.0.27 Android image; the rest (find, trust, install, launch) is written as steps and was done by hand, not scripted end to end |
| Published test key, and a VM image that trusts it (problem 6 above) | **not delivered.** A kit VM image needs a trust block signed with the boot key, so the owner has to make it (passphrase); until then `purr run` works with an image you supply and an app signed with a key that image trusts |
| Flavors, drivers on a board, Studio drag-and-drop | as in the table above: not run on a device / not exercised |

## Launch pass, 2026-11-08 (owner: update the SDK for themes and the new architecture, document, package, push, Windows)
- **SDK 1.2.0.** Already supported in the code: theme and shell items in repositories (`repo.py`), `purr new theme`, `purr ui pack/check`, any `/` in an entry's `url`. Done now: the themes guide no longer says the device side is unfinished (it exists since OS 1.0.29; the theme install from the Store was run on a device); the keys and repositories guides describe the five-key set (ids 1 to 5), one key = one repository, the device limits, subfolders and the hub; the kit builder has a **Windows branch** (Python build and wheel tags, `Lib\site-packages`, `.cmd` launchers, no emulator) that is **written blind and NOT run on Windows**; `emulator.find()` answers "none" on Windows. Tests: SDK 182 pass, purrstrap 156 pass (4 skipped), C host tests all pass.
- **Documentation.** `docs/` chapters 03, 06, 07, 08, 14, 16, 17 updated (key rotation, releases 1.0.30 to 1.0.35, the hub and `hubsign`, the Store's self-update, driver put-back, opening a running app) and the new chapter 22 (Windows). 32,308 words, 1,016 links, 0 broken. `CLAUDE.md` (git-ignored, local) had its stale PSRAM-stack rule corrected to match chapter 06.
- **Pushed.** `origin/PURR2.0` moved `b752debe..67256e4f` (107 commits) after scans of the tree and the commits for passphrases, private keys and files over 20 MB (none). The Windows PC clones that branch (`docs/22-building-on-windows.md`).
- **Open:** a real Windows run of every step in chapter 22; the emulator for Windows; the front README quote slot; a 1.2.0 kit build on the Mac (not rebuilt this pass; `python3 sdk/build-kit.py`); the plan status tables in plan8 are stale against the logs.

### Studio's run button (owner, 2026-11-08; wired and tested against a fake emulator, not run against the real one)
- **What was missing:** the CLI (`purr run`, `purr emulator`) already drove the emulator (`purrsdk/emulator.py`), but Studio's run page was a placeholder ("the emulator is on its way") and its tile was greyed out.
- **Done:** Studio routes `emulator` (status and why not), `emulator/run` (a job: build the project, or take a built `.cat`, then `run_app`), `emulator/open`, `emulator/stop` and `emulator/shot` (a picture as a data URL); the run page (app, build board, emulator board, key, window or headless, pictures shown on the page); a **run in the emulator** button on an app project's build tab; the tile is live. `sdk/tests/test_studio_emulator.py` (7 tests with the fake emulator and a mocked `run_app`) and the whole SDK suite (196) pass.
- **Not done:** a real run. On this Mac the emulator checkout has no built `esp32-emulator` or `headless_tap` (only an old `headless`), and no patched QEMU binary was found. The kit needs them in `emulator/` (or `PURR_EMULATOR_DIR`) plus a VM image at `images/vm-flash.bin` (or `PURR_VM_IMAGE`). A run uses port 47801, so a dev server on that port must be stopped first.

### The Windows kit was about 900 MB (owner, 2026-11-08)
`bundle_toolchain()` in `sdk/build-kit.py` trimmed the compiler by matching folder names with `/`; on Windows the folders are joined with `\`, so nothing matched and the full toolchain was copied (and `cc1plus.exe` kept). Fixed by normalising the separator and dropping `cc1plus.exe`; the Mac kit's toolchain is unchanged (220 MB) and the SDK suite passes (196). Not run on Windows; the new size is unmeasured. On the Mac the kit builds cleanly (365 MB with the emulator; doctor all ok), but by default it takes its images from the newest `PURR-OS-release-*` folder on the Desktop (1.0.28) and has no `images/vm-flash.bin`, so the Run button reports it cannot run until one is supplied.

### The image maker (owner, 2026-11-08: "Studio must do everything start to finish, no terminal"; built and checked on the computer, not flashed)
- **Why:** the owner found Studio only produced a source file to move into a folder and build in a terminal. The new design (a four-step road: device, parts, build, deliver; the terminal an optional drawer) was drafted as an interactive canvas, approved, and the image maker is the first piece of it.
- **Done:** `sdk/purrsdk/image.py` assembles one whole flash image from the five signed parts (bootloader payload, partition table, boot package, and the kittenos, kernel and loader slot images with their trailers) with no shell script, compiler or ESP-IDF. Offsets come from the board's partition table (`PurrOS/partitions/<board>.csv`, now also copied into the kit). The table bytes equal ESP-IDF's own output for the T-Deck Plus and the Waveshare board (golden files in `sdk/tests/data/`). Parts are checked first (a PURR container, payload hash, fits its slot) and the image is checked after (the table read back). Added `purr image` (with `--plan`), Studio routes `image/boards|folders|plan|build`, a **device image** page and tile, `sdk/docs/16-device-image.md`, `sdk/tests/test_image.py` (9 tests). Run on the real 1.1 set: the image passes `purr inspect` (layout, hashes, signatures).
- **Not done:** flashing such an image to a device; a trust block of the user's own (a stock bootloader only accepts one signed by a compiled-in boot key, so without one the device uses its defaults); the file system (`root`) is left erased (apps and drivers arrive by the setup wizard or the dev server, an in-image LittleFS is a later step); the rest of the redesign (the step-by-step shell, the in-page editor, the terminal drawer, the flash progress bar).

### The UI maker and SquareLine Studio import (owner, 2026-11-08: "creating UIs with a predefined file that adapts", then "support SquareLine Studio themes: export, drop in, adapt"; built and tested on synthetic exports, not on a real one)
- **Done:** `sdk/purrsdk/uimaker.py`. `ui.toml` (name, shell, board, licence, a `[look]`, `[adapt]` scale and wallpaper count, and `[pictures]` overrides) is turned into a complete theme (`theme.conf` + `pack.bin`) for the Android or Windows style shell: every required picture drawn at the size the shell wants by a small anti-aliased glyph renderer (no other tools), anything of yours winning and resized to the slot (`resize`), then checked with the existing `ui.check_theme_folder` (names, sizes, CRC). `import_squareline()` takes an export folder, a project folder or a zip (unsafe zip paths refused): project `assets/*.png` first (lossless), then `ui_img_*_png.c` arrays (LVGL 8 with its per-depth `#if` blocks, and LVGL 9; 16-bit colour with or without alpha; 32-bit refused plainly), written as PNGs in `imported/` with a slot guessed by name. Added `purr ui new|import|make`, theme projects with a `ui.toml` build through `purr build`/Studio's build tab, Studio routes `ui/starter|upload|projects|new|project|save|map|preview|make`, a **make a UI** page and tile (editor, live preview of the drawn pictures, a menu per imported picture to choose its slot, make), `sdk/docs/17-making-a-ui.md`, 38 new tests (SDK suite 251). The contact sheet of all 64 generated pictures was looked at (readable; the handset, camera and browser glyphs are rough).
- **Not done / not verified:** a real SquareLine export (the importer follows the layouts SquareLine writes, from memory of them: if a real one fails, the file is the test case); SquareLine's colour themes (`ui_theme_variables`) are not read, so the accent is set in `ui.toml`; no layout or screen import (a theme is pictures and colours); the drawn art is placeholder; a theme on a device has not been installed from this output; `scale` other than 1.0 makes pictures today's shells would not expect.

### The new Studio: main menu, build a UI, element library, icon packs (owner, 2026-11-08: "build it to the mockup"; built and looked at in headless Chrome, not yet used on a device)
- **Done:** `sdk/studio/web/menu.js` (the main menu whose big tile is the last thing done, from `purrsdk/activity.py`; build-a-UI start screen) and `builder.js` (the builder on the device's real screen with palette click and drag, drag on the screen, arrow-key nudge, inspector, layers, undo and redo, screens as tabs, autosave; the element library; the icon pack page; the it-is-ready page), styled in `studio.css`. The engine: `uibuilder.py` compiles `[[element]]` layouts to the device's `screen "name" { ... }` file with a Python copy of the device's parser to check it, `uimaker.py` handles `[icons]`, icon-pack import (folder, zip, pack.bin, SquareLine), per-slot pictures, export, and a result summary; routes for all of it. Screens rendered headlessly (home, build a ui, builder, icon pack, ready) and compared with the mockup. SDK suite 283 tests.
- **Not done:** the **build a system** screens of the mockup (device, parts, build, deliver in one road with drivers, signing and image) as a new page: the menu's "device image" still opens the earlier image page, and keys, release, flash, server, boards and the rest still open their earlier pages (restyled by the same CSS, not redrawn); the terminal drawer; drag handles to resize on the screen (size is edited in the inspector); a firmware change that wires taps, and a layout engine beyond the 16-widget config; icons on the stage are Studio's drawn glyphs, not yet your pack's own pictures.

### Build a system: device, parts, build, deliver (owner, 2026-11-08: "build those next"; built, run on real data through Studio's API, screens rendered headlessly; not flashed)
- **Done:** `sdk/purrsdk/system.py` (a system project saved in `<workspace>/systems/<name>/system.toml`; the drivers catalog from a drivers.manifest filtered by board, the board's own entry winning over `any`; the build road with per-step reporting: apps, ui, drivers, parts, image, delivery folder), routes `systems`, `system/new|save|build|address`, `studio/web/system.js` (the four tabs, drivers and apps as switches, key and password, the live checklist, flash with a progress bar, serve over the air, emulator) styled in `studio.css`; the main menu's "device image" opens it. Real run: the 1.1 set from the dev server folder plus the hub's 8 drivers gave a 16 MB image (passes `purr inspect`) and a delivery folder with manifests, parts, system modules and drivers. 19 tests (SDK suite 302).
- **Not done:** building an app project was not exercised end to end here (the tests use no apps; the app step calls `projects.build`, which needs the kit's compiler and a key); flashing and serving were not run against a device; re-signing the system parts with your own key (they arrive signed); a LittleFS image with the apps and drivers inside the flash image (they reach the device from the delivery folder through a dev server or the setup wizard); the old image, release, server, flash and keys pages are still the earlier ones.

### Test the built image in a virtual device, from the deliver page (owner, 2026-11-08; run for real on the 1.1 image with the kit's emulator)
- **Done:** `emulator.test_image()` boots a built flash image headless (on a copy), polls the serial log, takes pictures while the screen is on, and returns checks (bootloader, boot package verified and its key, system started, no crash or boot loop, screen not black, the furthest stage reached) with the log tail; stages are read from the log lines of a real boot (the UART and USB copies of the log are folded into one). Routes `system/testable` and `system/test` (a job with live `@@test` lines; pictures through `emulator/shot`); a **test it automatically** button and a live checklist with the screenshots and a verdict on the deliver page; the mockup (screen 6) updated. Run through Studio's API on the real `lunar-deck` image with the kit's emulator: 6 of 6 checks ok in 30 s; the image reached the recovery loader starting the network (a blank device's expected stop), the screen was drawn (6% lit), the boot package 0.3.1 verified with key 1. Fake-runner tests for each verdict (good boot, crash, boot loop, unverified boot package, nothing printed, black screen, stuck, image untouched) and for the routes: 16 new tests in `test_vmtest.py` (the SDK suite is 326; the route class also re-runs the Studio base tests).
- **Not done:** the test does not drive the UI (no taps), so it cannot prove the home screen or an app works on a device that has a file system; a blank image stops at recovery by design, so a test of the home screen needs an image with a populated file system (a LittleFS image) or the `purr run` flow; the Waveshare e-paper board is not emulated; `PURR_EMULATOR_DIR` must point at a built emulator (a checkout's has none built yet).

### Compile from source in build-a-system (owner, 2026-11-09: "compile those bits instead of just serving pre-compiled ones")
- **Done:** a system has `parts_from` = ready | source (and source address, branch, shell). In source mode the build road starts with `purrsdk/source.py`: **pull** the newest source into `<workspace>/source/tree` (git partial clone of PurrOS, UI, purrstrap, bootloader, bootpkg, about 6 MB; a GitHub tarball without git; nothing is fetched when the commit is unchanged; the build folders survive a newer pull), **find the compiler** (ESP-IDF 5.3.5; an install button does it once with git), **compile** the kernel (full), the recovery loader (minimal) and KittenOS (recovery) through `purrstrap coreos build --shell`, build the boot package, **package** the five parts and **sign** them with the user's key (version `src-<commit>`). The image maker and the delivery folder then use that folder. The Android Froyo pictures are packed into the kernel from the pulled `UI/android-assets` (shell android, the default). purrstrap got `coreos build|package --shell {w10m,android}` (own build folder `-android`), `PURR_REPO_ROOT` (build another checkout) and `find_idf` for `~/esp/esp-idf-v5.3.5`. Studio: a "where the system comes from" box on the device step (address, branch, shell, what was pulled, compiler status, check for newer, install the compiler), seven extra checklist steps, the key password also asked for source builds. Routes `source/check`, `source/install-compiler`. 15 new tests in `test_source.py` (real git pulls from a local repository, tar safety, the order and environment of every command, signing, the road with a stand-in compiler) and 2 in purrstrap's `test_coreos.py`; SDK suite 341 OK.
- **Verified for real (scratch workspace, throwaway key):** pulled commit cb316af5, compiled all three profiles with the Android shell with ESP-IDF 5.3.5 (about seven minutes, first time), packaged and signed five parts, `image.plan` accepted them (versions src-cb316af and boot package 0.3.1), built a 16 MB image, and the virtual-device test booted it: bootloader and system started, no crash, screen lit, reached the recovery loader. One warning: the boot package's check line did not show in the log of that boot.
- **Not done (superseded below, 2026-11-09 later):** the system modules and drivers were not compiled and the user's key was not in the compiled-in list; Windows (EIM-installed ESP-IDF is found, the PowerShell wrapper is purrstrap's existing one, untested here); apps are still compiled from the user's own projects (an app list that pulls newer app source and recompiles is the next step: the Apps/ folder of the pulled tree is not in the sparse set yet); the page was not rendered in a browser after the change; flashing and a real device are untested.

### Compile everything, and whose keys the image trusts (owner, 2026-11-09: "everything compiled ... treat it as if they don't trust our code"; "keep our keys included, with an option to delete them inside the SDK")
- **Done:** in source mode the road also compiles the 8 system modules (`Modules/test|coreos|appmanager|network|netinstall`, all `modules build --kind driver` as the published ones are), the drivers (matched to `Modules/drivers/<stem>_module.c`; one without source is left out and named, never replaced by a ready-made one) and the `Apps/` of the pulled source (`src:<name>` in the apps list), and signs them with the developer key; the delivery folder gets a generated `drivers.manifest` and the compiled modules. **Trust:** `source.apply_trust` rewrites the pulled copy of `PurrOS/components/coreos/keys/purr_default_keys.c` (read by the bootloader, the kernel and the boot package) through `keys export-public`: PURR's five keys kept (default, toggle "Keep PURR's keys") plus the user's boot and developer public keys, or only the user's. PURR's list is kept aside (`.ours`) so the toggle can change either way. The system holds `boot_key`, `boot_key_id`, `keep_ours`; `key`/`key_id` is the developer key; the check refuses missing keys, equal ids, ids over 31 and PURR's ids 1-5 while PURR's are kept. Two passwords (boot, developer). Studio: a "whose keys the image trusts" box on the device step, 16 checklist steps in source mode. 12 new tests (27 in `test_source.py`).
- **Also baked-in binaries and the version rule (found by real runs):** `PurrOS/main/commands.c` holds 14 signed binaries as byte arrays (system modules, display/touch/keyboard/battery/backlight drivers, the debug module) and `purr_builtin_apps.c` the Store; with PURR's developer key out none verified and the display never started. `source.rebake()` compiles each again (name and kind taken from the binary that was there), signs it with the developer key, rewrites the arrays (the originals are kept as `commands.c.orig`) and regenerates `purr_builtin_apps.c` through `tools/release/gen_builtin_apps.py` (`tools/release` joined the sparse set). The device also rejected every part as `bad-version`: it reads `major[.minor[.patch]]` with an optional `-`/`+` suffix, not `src-<commit>`. The system now has a numeric `version` (default 1.1.0, checked by `version_problem`) and parts carry `1.1.0+<commit letters>` (12 characters at most). 22 more tests (36 in `test_source.py`).
- **Verified for real (scratch workspace, throwaway keys, PURR's keys taken out, commit 23e7492):** all steps pass (14 baked binaries and the Store compiled, firmware, 8 modules, 8 drivers, image 16 MB, delivery folder). Only ids 6 and 7 are in the compiled list; the kernel and a module verify with the user's keys and fail with PURR's boot and developer keys. In the virtual device: the bootloader verified the boot package "signed by key 7", the kernel slot verified (`ok`, no `bad-version`), the system started, no crash, the screen was drawn and it reached the recovery loader (a blank device's expected stop). Two earlier boots of the same road failed (display did not come up: first the baked-in binaries, then the version string): see `sdk/NOTES-compile-from-source.md`.
- **Not done:** the trust block (`purrcfg`) is still blank; an OTA from PURR to an image built with the toggle off is refused by design (and accepted with it on: not tested on hardware); source apps and own-app projects were not compiled in this run (none chosen; the app path is covered by fake-runner tests only); GitHub `main` lacks `sdkconfig.shell.android` until PURR2.0 is merged, so the default source fails there with a clear message; Windows untested; devices untested.

### SDK 2.0, apps through the road, delivery check, test set (owner, 2026-11-09)
- **Done:** kit version 2.0.0. Apps through the source road for real (13 apps of the pulled `Apps/` plus an own project, all signed with the developer key and published into `purr/v1`); `system.check_delivery()` as the last build step (manifests and the app index: 36 files); `_why()` so a failed git command shows its `fatal:` line; both toggle settings booted in the virtual device with no rejection lines; `sdk/TEST-PLAN-2.0.md` (19 tests with the Mac bench result for each, to be repeated by hand on Windows); `sdk/NOTES-compile-from-source.md` kept up to date. 38 tests in `test_source.py`.
- **Not done:** an app running on a device or the emulator (needs a VM-flavor image and a populated file system), a real OTA with the toggle on or off, Windows, hardware flashing, the Studio keys page clicked by hand.

### Documentation and repository pass before the merge to main (owner, 2026-11-09)
- **Done:** `purr system list|new|show|set|build|test` and `purr source check|pull|compiler|install-compiler` (the compile-from-source road was Studio-only; now scriptable, which the Windows run needs), 6 tests in `test_cli_system.py`; a warning for a workspace path long enough to hit Windows' 260-character limit; docs brought up to date: `sdk/docs/00-start.md` rewritten (main menu, build a system, compile from source, chapter index), `06-keys.md` (own boot and developer keys, ids 6 to 31 while PURR's are kept, the keep/remove setting), `10-cli.md`, `12-emulator.md`, `16-device-image.md`, `01-studio.md`, `13-first-hour.md` (2.0.0), `sdk/DESIGN.md` (update note), `docs/17-sdk.md` (version, two roads, test counts, commands), `docs/22-building-on-windows.md` (the source road on Windows, short workspace); "flash map v2 not yet run on a device" corrected in seven places (README, docs/02, docs/19, docs/runbook, sdk docs 03, 04, 09: it ran in the owner's hardware pass on release 1.1); four broken links fixed (the findings file moved to `archive/documentation/`, `UI/SPEC.md` plan links); a tracked `.DS_Store` removed. Checked and clean: 1250 relative links, secrets scan of every tracked file and of the commit messages (no passphrase, no private key), no stray tracked build files, 110 Python files compile, 6 JavaScript files parse, shell scripts parse, C host tests ALL PASSED, SDK suite 371 OK, purrstrap 158 OK with the kit's Python.
- **Left as it was (not mine, noted):** `CatReleases/DP1/` holds about 60 MB of old release binaries in git; `archive/` holds vendor example certificates and keys from Espressif's components (a secret scanner will flag them: they are upstream's test fixtures); `plan11.md` exists by the owner's explicit override of the plan10 limit (it says so at the top); `CLAUDE.md` is ignored by git (`.gitignore` line 75), so its pointer to the test plan and notes lives only on this machine.

### Release 1.1 packaging: official folders, JasparOTA, blank images (owner, 2026-11-09)
- **Decision (owner):** the public release is named **Jaspar** (replacing JumpingJaguar1 as the public name) with **JasparOTA** for the OTA files; a copy of 1.1 is also uploaded to JumpingJaguar1 and JumpingJaguar2, which is what the firmware's compiled-in addresses read, so no `moved.txt` and no rebuild.
- **Done (nothing uploaded):** `out/release-1.1/` holds `jj-folders/JumpingJaguar1` (20 files), `JumpingJaguar2` (27 files), `JasparOTA` (47 files, flat; served over HTTP and checked as a device sees it: 43 files, 0 problems) and two blank 16 MB images (T-Deck, T-Deck Plus) marked TEST (no signed trust block); both boot to the recovery loader in the emulator. `image.find_parts` reads `recovery.manifest` (hash-named files) with a test.
- **Open:** the signed trust block for the release copies of the images (boot key passphrase), the upload, re-signing the key-1 and key-2 files with keys 3 and 4 before those old keys are revoked, a Store (JumpingJaguar3) release, a 1.1 Waveshare set.

## The PURR companion app (Android first; owner, 2026-12-14; DESIGN ONLY)
**Ask:** a separate app, not part of the SDK kit, that walks a person through the SDK, helps set up a new device, and when the phone has USB OTG flashes the device directly. The OS stays free to change inside; a new ESP-IDF is "a new update the app pulls". Full design and the contract it relies on: plan1.md, "1.2 design" D4, D6, D7.
- **What it does:** (1) walkthrough: what PURR OS is, the kit, keys, what a board file is; (2) a board wizard that writes `boards/<id>.toml` and checks it with the same rules and test vectors as `purrsdk/boards.py`, in plain words; (3) pulls `release.json` from the repository and shows what a release changes; (4) flashes over USB OTG: bootloader 0x0, partition table 0xA000 and the images, with verification; (5) after the flash, the first-boot and "Find hardware" steps.
- **Flashing over OTG (to prove with a prototype, nothing measured yet):** the ESP32-S3 boards enumerate as a USB CDC serial device through the chip's USB-Serial/JTAG; the app speaks the ROM loader's protocol (SLIP framing, SYNC, SPI_ATTACH, FLASH_BEGIN / FLASH_DEFL_DATA / FLASH_END, SPI_FLASH_MD5 to verify) itself, using a USB-serial library for the transport, and enters download mode with the DTR/RTS reset sequence. The phone must supply host mode; a T-Deck has its own battery. A 16 MB image over a phone is minutes, not seconds. Boards without native USB (CYD, some others) need a USB-UART adapter and may not work; the app says so up front.
- **Building:** the phone cannot run ESP-IDF. For a stock board the app flashes the PURR-signed release. For a custom board the app produces the board file and hands the build to the desktop kit (Studio) or a build service, then flashes the resulting image; the app never holds a signing key or passphrase.
- **Security:** the app verifies sha256 and the signature of every manifest against bundled public keys, refuses a bad image, never weakens a locked device (it flashes only what the device's trust state allows; a dev-locked device keeps its lock), and flashing a bootloader is the one thing it asks twice.
- **Technology (to decide):** Kotlin Multiplatform for a shared core (schema checks, release parsing, the ROM-loader protocol) with Android UI first and a desktop or iOS front end later; the alternative is Android-native only. The core is tested against the `spec/` vectors.

**Decided (owner, 2026-12-14):** Kotlin Multiplatform core; custom boards are built **on the phone** (the full SDK and build support inside the app, no PC): natively if possible, else in a Linux ARM64 container; the image is flashed over USB OTG or served as an OTA from the SDK's dev server on the phone. Open questions and the prototype plan are in plan1.md, D16. The SDK rebuild is a later step.
**Decided (owner, 2026-12-14):** distributed outside the Play Store, somewhat Google compliant; an embedded Termux-like environment (or a proot style container) inside the app is accepted for building. Details and the constraints (foreground service, executables as native libraries, storage warning) are in plan1.md, D16.


## PURR Studio on an emulated device (owner, 2026-12-25): design and mock-up approved, step 1 next

Replaces the web Studio of step 4 (`sdk/studio`), which stays until this one works. The command-line tools stay as they are; Studio is a front end to them.

**Owner's requirements:** an emulated device with a tall screen (720x1280; a wide desktop one later) running the 4.4 look on the newest 1.3 release candidate; a Studio app built
into that OS; a helper in the OS and one on the host (Linux first, then macOS and Windows) that drive the command-line toolkit (pull source, build system images and apps);
its own update channel; no browser app; keys in a folder in the SDK, the passphrase asked at build time and not remembered; on real devices a developer session (developer
mode only, each computer approved once on the device, shown, revocable: apps, files, logs, restart, screen, typing). The Android app later works the same way.

Mock-up, approved as drawn: `~/p-private/mockups-waiting/studio.png` (five Studio screens and the T-Deck's approval prompt).

1. **A flavor, not a fork:** a build profile and board of the same source (`CONFIG_PURR_STUDIO`), so new features arrive by rebuilding. Update channel `studio`; the Studio
   device follows only that one. It runs first-party code only (no downloaded apps), because the signing passphrase is typed into it.
2. **Emulator** (ESP32-Emulator): board `purr-studio`, ESP32-S3, 16 MB flash with its own flash map, 8 MB PSRAM, touch, keyboard, SD, wired Ethernet. The screen is
   Espressif's virtual framebuffer (`hw/display/esp_rgb.c`, already in the patched QEMU): its 800x600 limit is raised and its picture sent to the emulator window.
3. **OS:** the Holo shell in portrait at 2x (the widgets' fixed pixel sizes become dp; larger Roboto; the xhdpi 4.4.4 art), the Studio app, and a helper service that
   speaks to the host helper over the PURR link (paired once with the six-digit code, encrypted).
4. **Host helper** (`purrstrap studio`): listens on this computer only, answers only the paired Studio device, and runs a fixed list of actions with checked arguments,
   never a shell: source status and fast-forward pull, build image, build app, sign, publish, install on a device over its developer session, job output, cancel.
   Keys stay in `signing_keys/`; Studio is told names and ids only. A passphrase crosses the encrypted link, goes to one signing command in its environment, and is
   never written, logged or kept.
5. **Developer session** on real devices, off by default, never on a dev-locked device, "DEV" in the status bar.

**Risks to settle first:** (a) the emulator's known crash when the computer is busy, and Studio builds while it runs: build at low priority with a core left free, and
close it with the emulator's own session; (b) drawing 720x1280 in emulation may be slow: measure first, fall back to drawing 360x640 shown at twice the size.

**Order:** (1) the emulator screen, booting today's OS at 720x1280, speed measured; (2) host helper and its protocol, tested without screens; (3) portrait 2x Holo and the
Studio app; (4) the developer session on the T-Deck; (5) macOS and Windows helpers.

**Step 1, the OS half (2026-12-25):** done, in a test image with throwaway keys in the emulator window. Board `studio` (PurrOS/components/kernel/boards/studio.c,
sdkconfig.board.studio, partitions/studio.csv: the T-Deck Plus's layout for now) and driver `rgbfb` (Modules/drivers/rgbfb_module.c: one whole frame in the screen's
video memory, no waiting). It boots to the Holo shell at 720x1280; 50 full redraws of the home screen took 20 ms each (the emulator's clock), so no scaled fallback
is needed. The draw buffers are an eighth of the screen on screens this big.

**Step 1, the emulator half (2026-12-25, the emulator session; its report, not re-checked from here):** the picture shows in the window at 720x1280, scaled to the
desktop, touch works on both axes, the same 20 ms a redraw; board file boards/purr-studio.toml. Not committed yet in ESP32-Emulator.

**Step 2, the host helper (2026-12-25):** done. `purrstrap studio` (tools/studio/, purrstrap/scripts/studio.py; protocol and safety rules in Studio/SPEC.md) listens on
this computer only, answers only a Studio paired with six digits, and does a fixed list: pull, build system or app, sign, publish to the dev server, cancel. Tested on
the computer with a stand-in Studio and throwaway keys (tools/studio/test_studio.py). Nothing on the OS side talks to it yet: step 3's helper service must send its
link beacons to 10.0.2.2:47810 itself. Installing on a real device waits for step 4.

**Step 3, portrait Holo and the app (2026-12-25):** done, in a test image with throwaway keys in the emulator. The screen is 540x960 (the same 9:16 at 1.5 pixels
a dp: at 720x1280, 1.8 times the pixels, the owner saw it was sluggish to use); a full redraw of the home screen takes 23 ms of the emulator's clock. The widgets'
fixed pixel sizes are dp now, with larger Roboto and the 4.4.4 art at this size. The app is PurrOS/main/studio/ (Studio/SPEC.md). Seen working in the
emulator: pairing with six digits, the connection, building surfdemo, signing it with the developer key and publishing to a test folder, a build's progress
and Cancel. Not yet: a system build from the app, on a device, and the studio update channel.

**The machine command (2026-12-25):** `purrstrap studio vm` (Studio/SPEC.md, "The machine") builds the Studio's image (with the owner's keys, or throwaway ones The real machine is hardened (the owner, 2026-12-25): a locked trust block with signatures enforced, and a system built with stack and heap canaries and a watchpoint at the end of each stack; a `--test-keys` machine is a developer's (developer mode, so it can sign itself in). Its start no longer flashes white.
for a test machine) and runs it with its helper; a rebuild keeps the account and pairing. The system's boot screen is scaled to the panel there
(PurrOS/main/recovery_screen.c; before, it was a 320x240 picture in the top-left corner).

**Every part of a system (owner, 2026-12-25: "studio should be able to build anything in the select few needed to build the OS"):** System image offers the kernel
(with what its board's kernel carries, built and signed first), Broken Kitty, KittenOS, the drivers with the system modules, the boot menu and the bootloader
(built only). Studio/SPEC.md, "The parts of a system". The Meshtastic app had no build script and the Apps page could not build it: tools/meshtastic/build.sh.
The SDK's list gives the Waveshare no driver (sdk/purrsdk/drivers.py) while its image script packs the audio one; the Studio follows the image script.
Host-tested; with throwaway keys every part a board has was built through the helper (T-Deck Plus, Heltec V3, Waveshare 1.54), and the firmware images published.
The builds found the Waveshare's KittenOS broken since the card slot (main.c called code only the full build has; fixed) and that the Heltec has no Broken Kitty or
KittenOS to build (the Studio greys them). **Not done:** the new screens on the emulated device, and nothing here was flashed.
