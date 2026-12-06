# Where this comes from

This folder is **esp32-ws154 by kuslota**, a display and board library for the Waveshare ESP32-S3-ePaper-1.54 V2 that was written for the InkBoy project. The authors' names, copyright lines and licence stay exactly as they wrote them: see `LICENSE` (MIT, Copyright (c) 2026 kuslota), the SPDX headers in the source files and `THIRD_PARTY_NOTICES.md`. PURR OS did not write this driver and takes no credit for it.

| | |
|---|---|
| Library | esp32-ws154 (components `ssd1681_fast`, `epd_fast`, `ws154_pins`, `ws154_power`) |
| Author | kuslota, https://github.com/kuslota |
| Upstream | https://github.com/kuslota/esp32-ws154 |
| Project it belongs to | InkBoy, https://github.com/kuslota/InkBoy (MIT) |
| Taken at | commit `48f3219b8b07af6f147858bc3b3ebe8c7856e54e`, 2026-12-03 |
| Licence | MIT (library); the two SSD1681 waveform tables in `ssd1681_fast/ssd1681_vendor_tables.h` come from Waveshare's e-Paper library under the permission notice in `THIRD_PARTY_NOTICES.md`, which must travel with any copy |
| Idea it builds on | PaperBoy by Wenting Zhang (Zephray), https://gitlab.com/zephray/paperboy (per-pixel driving; no PaperBoy code is here) |

## What is not here
`components/game_audio` (an ES8311 audio driver that bundles Apache-2.0 esp_codec_dev) and its host test are left out: PURR OS does not use them. Nothing else was removed.

## How PURR changes it
Every change PURR OS makes to these files is listed in `PURR-PATCHES.md` and made in its own commit, so `git diff` against the commit above always shows exactly what is ours. The first commit in this folder is upstream byte for byte.

## Warning from the authors
Their fast display modes drive the panel with custom waveforms. In their words: *use at your own risk; custom waveforms and high refresh rates may cause permanent image retention or panel damage; long-term panel life has not been validated; software checks do not guarantee panel safety.* PURR OS passes this warning on wherever the fast mode is chosen.
