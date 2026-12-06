# ESP32 WS154

ESP-IDF components and a PlatformIO/Arduino library for the Waveshare ESP32-S3-ePaper-1.54 V2: a fast SSD1681
e-paper driver with partial and four-level grayscale updates, the display scheduler and frame planner built on it,
the board's pin map, ES8311 game audio, and the power helpers (light-sleep idle wait, USB plug detection, battery
latch). Written for InkBoy, usable on its own.

## Components

| Component | Public headers | Purpose |
| --- | --- | --- |
| `ssd1681_fast` | `ssd1681_fast.h`, `ssd1681_gray_waveform.h` | Panel driver: SPI transport, fixed waveforms, whitelisted command set. |
| `epd_fast` | `fast_display.h`, `epd_present.h`, `game_view.h`, `gray_plan.h`, `gray_plan_parallel.h`, `gray_config.h`, `gray_adaptive.h`, `gray_profile.h`, `gray_default_profile.h`, `display_mode.h`, `drive_counters.h` | Display task and scheduler with three modes (fast dithered, fast grayscale, and the panel's stock partial refresh with a periodic cleaning full refresh), grayscale planner (serial and two-core), game viewports, panel presenter. |
| `ws154_pins` | `ws154_pins.h` | Named GPIOs: panel, buttons, battery latch, codec rail, I2S, I2C, USB, SD. |
| `game_audio` | `game_audio.h` | Mono signed 16-bit output through the ES8311 at 31.25 kHz clocked from the crystal. Bundles esp_codec_dev 1.3.4 (Apache-2.0). |
| `ws154_power` | `ws154_power.h`, `usb_detect.h` | Battery latch, ext0 wake and deep-sleep holds, `ws154_idle_wait` light-sleep sequencing, USB D+ plug detection. |

`epd_fast` requires `ssd1681_fast`; `game_audio` and `ws154_power` require `ws154_pins`. `ssd1681_fast` needs only
ESP-IDF. A NULL driver config uses the Waveshare board wiring (power 6, busy 8, rst 9, dc 10, cs 11, clk 12,
mosi 13, SPI2); pass an `ssd1681_config_t` for any other board.

## Use from ESP-IDF (5.5 or newer, built against 6.1)

Add the repository as a submodule and point the project at its components directory before `project()`:

```cmake
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components/esp32-ws154/components")
```

Then `REQUIRES epd_fast game_audio ws154_power` as needed. Each component also carries an `idf_component.yml`.

sdkconfig settings:

- `CONFIG_SSD1681_EXPERIMENTAL_INTERRUPT_FRAME_TX=y` (Kconfig, default off): long plane transfers sleep on the SPI
  interrupt instead of polling. InkBoy enables it.
- `CONFIG_FREERTOS_HZ=1000` is what InkBoy runs with. The grayscale history lives in PSRAM
  (`CONFIG_SPIRAM=y`); without it enabling the grayscale history fails with `ESP_ERR_NO_MEM`.
- `CONFIG_PM_ENABLE=y`, `CONFIG_PM_DFS_INIT_AUTO=y` and `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`: DFS and automatic
  light sleep in `ws154_idle_wait`. InkBoy also sets `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=n`.
- `CONFIG_GAME_AUDIO_I2S_LOCK_SWAP` (Kconfig under "Game audio", default on, needs PM_ENABLE): lets DFS drop
  below 80 MHz while crystal-clocked I2S plays. It uses the private `i2s_private.h` and is checked on
  ESP-IDF 5.5.1 to 5.5.x and 6.1.x only; turn it off on other versions.

## Use from PlatformIO (Arduino or ESP-IDF framework)

```ini
lib_deps =
  esp32-ws154=symlink://components/esp32-ws154
build_flags =
  -DCONFIG_SSD1681_EXPERIMENTAL_INTERRUPT_FRAME_TX=1  ; optional, as above
```

`library.json` compiles every component's sources and adds their include dirs. The Kconfig options are not set,
so the audio lock swap is off unless the build defines it. The Arduino core's prebuilt SDK is built without
`CONFIG_PM_ENABLE`, so DFS and automatic light sleep need the SDK libraries rebuilt (pioarduino hybrid compile with
`custom_sdkconfig`, which builds them from the `framework-espidf` package, 5.5.1 at the time of writing). The
headers carry `extern "C"` guards. Arduino core 3.3.5 (pioarduino, ESP-IDF 5.5) compiles and links, with and
without the interrupt option.

For the audio lock swap on such a build add `-DCONFIG_GAME_AUDIO_I2S_LOCK_SWAP=1` (PM must be enabled in the
rebuilt SDK, otherwise the file compiles to a no-op). `game_audio_i2s_pm.c` includes the private `i2s_private.h`,
which lives in the `framework-espidf` package, not in the Arduino SDK headers. `tools/pio_extra.py`, run by
PlatformIO for this library, adds `<framework-espidf>/components/esp_driver_i2s` to the include path when
that define is present. Without it, add the path yourself:

```ini
build_flags =
  -DCONFIG_GAME_AUDIO_I2S_LOCK_SWAP=1
  -I${platformio.packages_dir}/framework-espidf/components/esp_driver_i2s
```

A consumer that needs only some components sets `custom_ws154_components` in its environment, for example
`custom_ws154_components = game_audio ws154_pins`, and only those directories under `components/` are compiled.
PlatformIO links every object of a library, so this is how two copies of a symbol (an older display driver
next to `ssd1681_fast`) are kept apart. Unset, everything is built.

The IDF that built the SDK libraries must be the one whose `i2s_private.h` is compiled; the file refuses versions
outside 5.5.1 to 5.5.x and 6.1.x.

`game_audio` takes the I2C master bus of its configured port when one exists (Arduino `Wire` owns port 0) and
never deletes a bus it did not create. Set `rail = -1` when the application keeps the codec supply on itself.
`game_audio_es8311_playback_regs` lists the low-power playback register writes, for another codec owner to apply.

## Host tests and safety check

```sh
sh check-host.sh
```

Needs only `cc` and `python3`: it compiles the real component sources against the fakes in `tests/host_fakes`
(SPI-level SSD1681 model, FreeRTOS, GPIO, audio hardware) and runs `tools/check_safety.py`.

The safety rule: the driver never sends command 0x30 or any other path that programs the controller's
one-time-programmable memory, and no code in the module touches eFuses. `tools/check_safety.py` fails
if the command set, the single raw-command path, or the LUT upload changes. Pass `--config sdkconfig` to also
audit an ESP-IDF build configuration (no secure boot or flash encryption, only the reviewed
`SSD1681_*` option) and `--scan DIR` to extend the 0x30 and SPI-bypass scan to your own sources.

## License

MIT (`LICENSE`). The panel's two waveform register tables are Waveshare's and the bundled ES8311 driver is
Apache-2.0; see `THIRD_PARTY_NOTICES.md` and `components/game_audio/vendor/`.
