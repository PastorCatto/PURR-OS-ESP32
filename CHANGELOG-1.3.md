# Changes in 1.3 (work in progress; written 2026-12-20)

1.3 is the release of the big overhaul. The version of a build is the number it is packaged with (`purrstrap coreos package-component --version 1.3`); the test builds of this night were packaged as 1.3 and signed as TEST builds. Nothing here is released.

## In the tree and running on the T-Deck Plus (test build, 2026-12-20)
- `-Os` and the small printf are the default (about 187 KB less flash on the T-Deck Plus; free internal RAM after boot 85-117 KB against 57-61 KB). The small printf does not print `%zu` or 64-bit values; our code has none.
- One allocator front by memory class (`purr_mem`), a flash-and-RAM budget report (`tools/ram_budget.py`), a UI ABI lint (`tools/check_ui_abi.py`), an app ABI compatibility layer (`purr_compat`), and the driver planting rule (a newer driver in `/boot/drivers` is no longer overwritten by the pack).
- `commands.c` is 5,860 lines (was 7,125): the bootloader swap, the driver crash bookkeeping and the network install are their own files under `PurrOS/main/services/`.
- The test console (test builds only, never in a release) gained `memc`, `printfchk`, `indevs`, `wp`, `wpclear`, `wpindev`.

## Not started or not finished
Waveshare audio and mic (bus ABI 9, catcalls `audio` 1.0 and `mic` 1.0 are decided), the SD card and Doom on the device, the Messages overhaul, the window server, UI packages, the Auditor, the no-PSRAM tiers. See plan1.md, D18 to D25.
