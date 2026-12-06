# PURR OS patches to esp32-ws154

Everything PURR OS changes in this folder is listed here, with the commit that makes it. Upstream's own files are otherwise untouched (see `UPSTREAM.md`).

| # | File | What and why | Commit |
|---|---|---|---|
| 1 | `components/*/idf_component.yml` | The manifests ask for ESP-IDF `>= 5.5`; ours asks for `>= 5.3` so the component manager accepts the 5.3.5 we build with. **Temporary:** goes away (upstream's line is restored) when PURR OS moves to ESP-IDF 6.1. | `esp32-ws154 patch 1` |
| 2 | `components/ssd1681_fast/ssd1681_fast.c` | ESP-IDF before 5.5 has no `spi_transaction_t.override_freq_hz` (a per-transfer SPI clock). On older ESP-IDF (a version guard, `#if ESP_IDF_VERSION >= 5.5.0`) the SPI device is removed and added again at the new clock when the transport mode changes (rare: fast transport on or off), so the planes still go out at 20 MHz as designed. **Temporary:** goes away with the 6.1 bump. | `esp32-ws154 patch 2, revised` |

Bring-up work that is not a change to these files (the PURR display backend that calls this library, the board setting, the settings keys) lives outside this folder, in `PurrOS/components/kernel/`.
