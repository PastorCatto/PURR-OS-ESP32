# Third-party material

## windows-10-mobile-lvgl

The Windows 10 Mobile style shell (`PurrOS/main/purr_w10m.c`, plan7.md) is modelled on, and uses
the unchanged artwork of, **windows-10-mobile-lvgl** by Felix Biego,
<https://github.com/fbiego/windows-10-mobile-lvgl>, under the MIT licence:

> MIT License
>
> Copyright (c) 2024 Felix Biego
>
> Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
> associated documentation files (the "Software"), to deal in the Software without restriction,
> including without limitation the rights to use, copy, modify, merge, publish, distribute,
> sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or
> substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT
> NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
> NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
> DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

The images in that project (icons, tile art, wallpapers, and the Windows and Lumia imagery among
them) are packed into the picture pack (a raw `ui_assets` partition up to 1.0.28, a file in LittleFS from 1.0.29) unchanged for now (`purrstrap uiassets
import-lvgl`). Some of that imagery is not Felix Biego's to license (the Windows logo and Lumia art
are Microsoft's), so **it is placeholder art only and must be replaced before anything is
shipped**. The packaging is built so the replacement is a drop-in: a new pack.

## Fonts (Roboto, Noto Emoji)

Two fonts are stored for the "fonts from files" work (showtime1.md Part D, `docs/21-fonts.md`). They are subsets (about 85 KB each for Roboto Regular and Bold, 192 KB for the emoji) and live in [`UI/fonts/`](UI/fonts/). They are **not built into the kernel**; the loader that would read them from files is designed, not built. Each folder holds the licence text and a `SOURCE.txt` with the upstream address, version, SHA-256 of the original and the exact subset command.

- **Roboto** 3.016 (Regular and Bold, Latin, Greek, Cyrillic, Vietnamese subset), copyright 2011 The Roboto Project Authors, <https://github.com/googlefonts/roboto-3-classic>, **SIL Open Font License 1.1**. The UI text font. Folder: [`UI/fonts/roboto/`](UI/fonts/roboto/SOURCE.txt).
- **Noto Emoji** 3.002 (monochrome outline emoji, core set of 414 code points), copyright 2013 Google LLC, from the Google Fonts repository, <https://github.com/google/fonts/tree/main/ofl/notoemoji>, **SIL Open Font License 1.1**. The emoji font, tinted by the text colour. Folder: [`UI/fonts/noto-emoji/`](UI/fonts/noto-emoji/SOURCE.txt).

Both are modified versions (subset, hinting removed; Noto Emoji fixed to its regular weight) under section 2 of the OFL; neither declares a Reserved Font Name, so the names are kept. A colour emoji set is only studied so far: [`UI/fonts/COLOUR-EMOJI.md`](UI/fonts/COLOUR-EMOJI.md).

## LVGL

LVGL (MIT) is used as a managed component, version 9.2.x, <https://lvgl.io>.

## Android Open Source Project (Android 2.2 "Froyo" icons)

The Android style shell (`PurrOS/main/purr_android.c`, plan7.md, "Android shell build-out") draws its
launcher, dock and status-bar icons from the **Android Open Source Project**, copyright (c) The
Android Open Source Project, licensed under the **Apache License, Version 2.0**
(<https://www.apache.org/licenses/LICENSE-2.0>); the licence text and notice are in
`UI/android-assets/NOTICE`. They come from the Froyo (Android 2.2) release: the launcher and dock art
from the Launcher2, Phone, Contacts, Browser, Settings, Camera, Messaging, DeskClock and Music
repositories, and the battery, signal and Wi-Fi status icons from `frameworks/base`
(`core/res/res/drawable-mdpi`, branch `froyo-release`).

**Changes made:** each icon was resampled once, offline, to the size the shell draws it at
(`tools/ui/froyo_pack.py`) and renamed for its asset. Nothing is scaled on the device. The
resampled PNGs are in `UI/android-assets/`; `purrstrap uiassets build --alpha` packs them.

## Android Open Source Project (Android 4.4.4 icons, the 4.4-style shell)

The 4.4-style shell (plan1.md D20) uses the launcher, navigation-key, status-bar, quick-settings and home-screen icons of the Android 4.4.4 source (tag `android-4.4.4_r2`), copyright (c) The Android Open Source Project, licensed under the **Apache License, Version 2.0**; the notice is `UI/holo-assets/NOTICE` and `UI/holo-assets/MANIFEST.toml` names the source file and sha256 of every picture. `python3 tools/holo_assets.py` fetches them and `--check` compares them with the manifest. They are used unmodified. Icons for Notes, Music, Files, Store, Tools, Games, Network and Devices are the nearest official pictures in that source (the NotePad and Snake samples, the Music and Downloads apps, the Dev Tools gear, the launcher's Market bag, Settings' Wi-Fi and Bluetooth pictures); the Terminal icon is from the Apache 2.0 Android Terminal Emulator project by Jack Palevich (tag v1.0.60). The Market bag and the Terminal icon contain the Android robot, which is reproduced or modified from work created and shared by Google and used according to terms described in the Creative Commons 3.0 Attribution License. The real Google Play / Market app icon is proprietary and is not used. A maps icon has no official picture and is ours. "Android" is a trademark of Google LLC; this is not an Android product and implies no endorsement.

**Licence of the shell itself.** The Android style shell's source (`PurrOS/main/purr_android*.c` and `.h`, each marked with an SPDX line) and the original artwork made for it (the `kb_` key legends and the wallpapers) are released under the Apache License, Version 2.0, the same licence as the Android resources above, in respect of the Android Open Source Project. The rest of PURR OS is under the GNU General Public License version 3 (`LICENSE`).

Not used, on purpose: Google application artwork (Gmail, Maps, Market and the like) and any phone
maker's skin or icons, which are not under that licence. The shell's wallpapers and layout are
original.


## The emulator in the Developer Kit (QEMU, its libraries, Rust crates)

The kit's `emulator/` folder (`sdk/build-kit.py`, Showtime Plan 1 part A) carries the standalone emulator. The full notice, with versions and sources, is [`sdk/NOTICES-emulator.md`](sdk/NOTICES-emulator.md); it is copied into the kit as `emulator/NOTICES-emulator.md` next to `emulator/licenses/` (the licence texts) and `emulator/SOURCE.txt` (the source offer).

- **QEMU**, Espressif's fork (tag `esp-develop-9.2.2-20260417`, <https://github.com/espressif/qemu>), **GPL-2.0**, with our device models added (the ESP32-S3 SPI, I2C, analog master, ADC, GPIO and a socket bridge to the emulator application). Corresponding source: the base tree at that tag, plus `emulator/source/qemu-patches/` in the kit (also the `qemu/` folder of <https://github.com/PastorCatto/ESP32-Emulator>). The kit includes a written offer for the source (`emulator/SOURCE.txt`, valid three years from the kit's date). QEMU runs as a separate program; nothing in PURR OS links with it.
- **Libraries bundled with QEMU** (macOS, from MacPorts, unchanged, as separate files in `emulator/vendor/qemu/lib/` so an LGPL library can be replaced): glib 2.88.3, libgcrypt 1.12.4, libgpg-error 1.61, libiconv 1.19 and libintl (gettext 1.0) under **LGPL-2.1-or-later**; pcre2 10.48 and libslirp 4.9.1 (BSD-3-Clause); libffi 3.4.8 and pixman 0.46.0 (MIT); zlib 1.3.2 (zlib licence); zstd 1.5.7 (BSD-3-Clause, used under BSD); bzip2 1.0.8 (bzip2 licence).
- **The emulator application** (`esp32-emulator`, `headless_tap`) is **MIT OR Apache-2.0**, built with about 190 Rust crates (all MIT, Apache-2.0, BSD, ISC, Zlib, Unlicense, CC0, 0BSD or Unicode-3.0; none copyleft) and the fonts of `epaint_default_fonts` (SIL OFL 1.1, Ubuntu Font Licence 1.0, MIT). The list and the licence texts are generated at kit build time: `emulator/licenses/RUST-CRATES.txt` and `RUST-LICENSES.txt`.
- **ROM images** (`emulator/vendor/qemu/share/qemu/*.bin`) are the chip ROM images that Espressif's QEMU repository carries in its `pc-bios` folder, loaded unchanged.


## Typefaces of the Type shell (Space Grotesk, Space Mono)

The Type shell (plan7.md, "The Type shell") draws its clocks, dates, list names and small labels in two typefaces, both under the **SIL Open Font License 1.1**:

- **Space Grotesk** Bold 2.0.0, copyright 2020 The Space Grotesk Project Authors, <https://github.com/floriankarsten/space-grotesk>. Licence text: [`UI/fonts/OFL-SpaceGrotesk.txt`](UI/fonts/OFL-SpaceGrotesk.txt).
- **Space Mono** Bold, copyright 2016 The Space Mono Project Authors, <https://github.com/googlefonts/spacemono>. Licence text: [`UI/fonts/OFL-SpaceMono.txt`](UI/fonts/OFL-SpaceMono.txt).

They are in the firmware as bitmap renderings at fixed sizes (`PurrOS/main/tpfonts/`, made by `tools/ui/gen_lvgl_font.py`; how to make them again is in [`UI/fonts/README.md`](UI/fonts/README.md)). The TrueType files are not in the repository. The generated files carry the licence with them, as a note at the top of each and here; they are not sold on their own.

## Typeface of the Click Wheel shell (Source Sans 3)

The Click Wheel shell (plan7.md) sets its screens in **Source Sans 3** (Bold, Semibold, Regular), under the **SIL Open Font License 1.1**: copyright 2010-2024 Adobe (<https://github.com/adobe-fonts/source-sans>, release 3.052R, `TTF/SourceSans3-*.ttf`). Licence text: [`UI/fonts/OFL-SourceSans3.txt`](UI/fonts/OFL-SourceSans3.txt). The firmware carries fixed-size bitmap renderings (`PurrOS/main/whfonts/`, made by `tools/ui/gen_lvgl_font.py`), not a font file anyone installs; as with the Type shell's fonts, if the reserved-name rule is ever read against that, the answer is to rename them.

## micro-ecc in the proximity driver

The proximity driver module (`Modules/drivers/proximity_module.c`, plan1.md) carries a copy of **micro-ecc** (Kenneth MacKay, <https://github.com/kmackay/micro-ecc>), **BSD-2-Clause**, the same copy ESP-IDF 5.3.5 ships for the bootloader (`Modules/proximity/uecc/`, with its licence in `Modules/proximity/uecc/LICENSE.txt`). It is built for P-256 only (the other curves are switched off in `uecc/px_uecc.c`) and gives the pairing code its key agreement and signatures. A driver module is freestanding and cannot link the kernel's copy, which is why it is carried here.

## The Meshtastic app icon

The launcher icon of the Meshtastic app (`UI/android-assets/fr_meshtastic.png`) is the official Meshtastic app icon (`logo/png/play_store_icon.png` from <https://github.com/meshtastic/design>), scaled to 48 pixels with rounded corners. Meshtastic® is a registered trademark of Meshtastic LLC. Meshtastic software components are released under various licenses, see GitHub for details. No warranty is provided - use at your own risk. The use of the Meshtastic logo is subject to the project's licensing and trademark guidelines (<https://meshtastic.org/docs/legal/licensing-and-trademark/>): it implies no sponsorship or endorsement by Meshtastic, and a release that ships it needs a trademark grant from Meshtastic LLC or the community "M-Powered" logo instead (owner's decision, 2026-11-26, to use the official icon for now).

## MiniWin (the Mini PDA desktop)

The window manager of the PURR OS Mini's PDA desktop (`PurrOSMini/miniwin/MiniWin/`, plan1.md "Mini PDA desktop = MiniWin") is **MiniWin**, an embedded window manager by **John Blaiklock** (copyright 2020), under the **MIT licence** (the licence text is at the top of each of its source files). It is vendored from `archive/ui_backends_v1/modules/miniwin/MiniWin/`; only one include line in `miniwin.c` (a PURR hook, now a prototype), the hardware layer (`PurrOSMini/miniwin/hal_mini.c`) and the configuration (`PurrOSMini/miniwin/miniwin_config.h`) are PURR's. Its font renderer **mcufont** (Petteri Aimonen, copyright 2013) is also **MIT**; the licence is `PurrOSMini/miniwin/MiniWin/gl/fonts/truetype/mcufont/LICENSE`.

## Typeface of the iPod shell (Liberation Sans)
- **Liberation Sans** Bold and Regular, 2.x, digitized data copyright 2010 Google Corporation with Reserved Font Arimo, Tinos and Cousine; copyright 2012 Red Hat, Inc. with Reserved Font Name Liberation, <https://github.com/liberationfonts>. SIL Open Font License 1.1. Licence text: [`UI/fonts/OFL-LiberationSans.txt`](UI/fonts/OFL-LiberationSans.txt). Used as fixed-size bitmap renderings (`PurrOS/main/ipodfonts/`), see `UI/fonts/README.md`.

## esp32-ws154 and InkBoy (the fast e-paper driver of the Waveshare 1.54)

The Waveshare ESP32-S3-ePaper-1.54 runs the display library of **InkBoy** by **kuslota**: **esp32-ws154**, <https://github.com/kuslota/esp32-ws154> (part of InkBoy, <https://github.com/kuslota/InkBoy>), under the **MIT licence**, copyright (c) 2026 kuslota. It is vendored in `PurrOS/components/third_party/esp32-ws154/` at commit `48f3219b8b07af6f147858bc3b3ebe8c7856e54e` (2026-12-03), unchanged in its first commit, with `UPSTREAM.md` (where it comes from) and `PURR-PATCHES.md` (every change PURR OS makes, each in its own commit). Taken: `ssd1681_fast`, `epd_fast`, `ws154_pins`, `ws154_power`. Not taken: `game_audio` (it carries Apache-2.0 esp_codec_dev, which PURR OS does not use).

- **Changed by PURR OS:** patch 1 (the manifests ask for ESP-IDF 5.3 or newer instead of 5.5), patch 2 (a version guard around a per-transfer SPI clock field that ESP-IDF 5.3.5 does not have). Both are temporary and are removed at the ESP-IDF 6.1 bump (1.3).
- **Waveshare's waveform tables.** The two 159-byte SSD1681 tables in `ssd1681_vendor_tables.h` are byte-identical to `WF_Full_1IN54` and `WF_PARTIAL_1IN54_0` in Waveshare's e-Paper library, <https://github.com/waveshareteam/e-Paper>, under the permission notice in the file header; the notice is reproduced in `PurrOS/components/third_party/esp32-ws154/THIRD_PARTY_NOTICES.md` and must accompany every copy.
- **The idea it builds on:** PaperBoy by Wenting Zhang (Zephray), <https://gitlab.com/zephray/paperboy>. No PaperBoy code is in InkBoy or in PURR OS.
- **The authors' warning, passed on:** the fast display modes drive the panel with custom waveforms; use at your own risk; they may cause permanent image retention or panel damage; long-term panel life has not been validated.
