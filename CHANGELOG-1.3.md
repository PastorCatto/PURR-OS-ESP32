# Changes in 1.3 (work in progress; written 2026-12-20)

1.3 is the release of the big overhaul. The version of a build is the number it is packaged with (`purrstrap coreos package-component --version 1.3`); the test builds of this night were packaged as 1.3 and signed as TEST builds. Nothing here is released.

## In the tree and running on the T-Deck Plus (test build, 2026-12-20)
- `-Os` and the small printf are the default (about 187 KB less flash on the T-Deck Plus; free internal RAM after boot 85-117 KB against 57-61 KB). The small printf does not print `%zu` or 64-bit values; our code has none.
- One allocator front by memory class (`purr_mem`), a flash-and-RAM budget report (`tools/ram_budget.py`), a UI ABI lint (`tools/check_ui_abi.py`), an app ABI compatibility layer (`purr_compat`), and the driver planting rule (a newer driver in `/boot/drivers` is no longer overwritten by the pack).
- `commands.c` is 5,860 lines (was 7,125): the bootloader swap, the driver crash bookkeeping and the network install are their own files under `PurrOS/main/services/`.
- The test console (test builds only, never in a release) gained `memc`, `printfchk`, `indevs`, `wp`, `wpclear`, `wpindev`.

## Update channels and the version picker (2026-12-22; host-tested and compiled, not run on a device)
- The OTA folder serves three channels: **stable** (every device), **beta** and **edge** (developer mode only). Stable is empty until 1.3 is published. The unified builds now read the OTA folder (`CONFIG_PURR_OTA_FROM_REPO=y`); the virtual-device flavour does not.
- Broken Kitty asks **Which version?** after the network is up: each channel with its version, the legacy releases (`OTA/channels/legacy.list`, today 1.1), and a dev server when one was picked. An older version needs a confirmation (Cancel is the default); below the system's floor it needs developer mode first, and a hardened device refuses.
- The system modules are rebuilt from source, signed with the developer key, and carried from one generated file (`tools/release/system_modules.py`, `PurrOS/main/system_modules.inc`). A built-in module now replaces an older copy, or one signed with a retired key.

- Meshtastic 0.2.7 starts in **Listen only**: nothing is sent until you turn it off in its Settings.

## Fixed and added overnight (2026-12-22/23; host-tested and compiled unless said, not run on a device)
- **Updates from Settings finish by themselves again:** when the system asks for a reinstall, Broken Kitty restores at once instead of waiting at its menu.
- **Broken Kitty updates over the air:** a system update now brings the newer (or rebuilt) loader too, written by KittenOS in the second stage.
- **Crashes:** opening apps while Meshtastic runs in the background (the loader did not give an app room for its variables); a likely cause of a rare screen panic on the Recents page.
- **Permissions:** apps now need `network` to download and `location` for position; the kernel refuses what was not allowed, and Settings has a switch for each. Turning a switch off means the app asks again.
- **Security fixes:** an app could make itself privileged; app file access reached other users' files and secrets; message export could overwrite the permissions file.
- **Display and power:** frames are sent by their own task while the next one is drawn; 240 MHz while drawing, 80 MHz idle; Settings lists the apps that keep the device awake.
- **Settings:** themes under Shells and themes, a Licences page, storage and Developer options in About; the sign-in screen names the build.
- **Store:** a withdrawn version is never offered and an installed copy of it is flagged; after an OS update the built-in Store replaces an older copy.

## Not started or not finished
Waveshare audio and mic (bus ABI 9, catcalls `audio` 1.0 and `mic` 1.0 are decided), the SD card and Doom on the device, the Messages overhaul, the window server, UI packages, the Auditor, the no-PSRAM tiers. See plan1.md, D18 to D25.
