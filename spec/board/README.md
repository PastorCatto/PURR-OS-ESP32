# The board file

*Current as of the 1.2 work (2026-12-14). Schema version 1.*

One file per board, `sdk/boards/<id>.toml` (it stays there until the kit is rebuilt; the generator reads it from there). The file is the only thing a person edits to add or change a board.

## What the generator writes (`python3 tools/board/boardgen.py build sdk/boards/<id>.toml --out DIR`)

| Output | Used by |
|---|---|
| `sdkconfig.board.<id>` | the firmware build (flash size, partition table, PSRAM, fonts, shell, extra options) |
| `bootloader-sdkconfig.board.<id>` | the bootloader build (`[bootloader] partition_table_lines = true` for boards that name their table there) |
| `purr_caps.h` | C code: `PURR_CAP_<NAME>` (0 or 1), `PURR_BOARD_ID`, flash and PSRAM sizes |
| `board.cmake` | CMake: `PURR_BOARD_CAPS` and `PURR_CAP_<NAME>` |

The kernel board file (`PurrOS/components/kernel/boards/<id>.c`) and the device profile (`/etc/board.conf`) are still written by the SDK (`sdk/purrsdk/boards.py`) from the device sections. A board whose `[board]` has `device_data = "kernel"` has its pins and parts in the hand-written kernel file until they move into the toml.

## Sections the generator owns

| Section | Keys |
|---|---|
| `[board]` | `id` (lower case, equals the file name), `name`, `chip` (esp32s3, esp32), `flash_mb` (4, 8, 16, 32), `psram_mb`, `device_data = "kernel"` (optional, see above) |
| `[memory]` | `psram_mode` (oct, quad, none), `psram_speed_mhz`, `mbedtls_external`, `malloc_always_internal`, `bss_external` |
| `[flash]` | `table`: a file in `PurrOS/partitions/` |
| `[ui]` | `default_mode` (android, nav, w10m), `shell` (ipod, type, wheel, none), `fonts` (Montserrat sizes), `lvgl_clib_malloc` |
| `[capabilities]` | `list`: any of `color_lcd epaper epaper_fast touch keyboard trackball wheel_input gamepad_input node_session eth_w5500 lora gnss sd battery_gauge` |
| `[sdkconfig]` | `extra`: raw `CONFIG_NAME=value` lines for a board's own needs |

Checks: each claim needs its data (`touch` needs `[touch]`, `keyboard` needs `[keyboard]`, unless the device data is in the kernel file), `color_lcd` and `epaper` exclude each other, `epaper_fast` needs `epaper`, the partition table must exist, unknown sections and unknown capabilities are refused.

## Building with the generated files

The firmware and the bootloader take their board options from the file names in `SDKCONFIG_DEFAULTS` (see `bootloader/README.md`), so a build uses a generated fragment by giving that path in place of `sdkconfig.board.<id>`, e.g. `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;/path/to/out/board/tdeck_plus/sdkconfig.board.tdeck_plus;sdkconfig.profile.full"`. The generated firmware fragment differs from the hand-written one only by `CONFIG_IDF_TARGET` and `CONFIG_PARTITION_TABLE_CUSTOM=y` (the golden test names both).

## Adding a board

1. Copy the nearest board file in `sdk/boards/` and change `[board]`, `[memory]`, `[flash]`, `[ui]`, `[capabilities]`.
2. Add the partition table in `PurrOS/partitions/`.
3. `python3 tools/board/boardgen.py check sdk/boards/<id>.toml`, then `python3 -m unittest tools/board/test_boardgen.py` (add the board to the test's list).
4. Describe the pins, buses and parts as in `sdk/docs/03-boards.md` (or leave `device_data = "kernel"` while the kernel file is written by hand).

## Status (step 3 of plan1.md D17)

Built: the schema, the check, the three outputs, golden tests (generated options equal the hand-written `sdkconfig.board.*`; capabilities equal the Kconfig derivations). Not built yet: the generator does not yet replace the hand-written files (they stay until the build uses the generated ones), it does not write the kernel board file, partition layouts are still files rather than named layouts, and no C code tests `PURR_CAP_*` yet (step 8).
