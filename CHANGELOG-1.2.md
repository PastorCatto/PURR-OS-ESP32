# Changes from 1.1 to 1.2

Written 2026-12-20 from the commits since the 1.1 release (`4f0c367c`, 2026-11-09). Branch PURR2.0.
Status of each item: "built" means it compiles and links, "VM" means it ran in the emulator, "device" means it ran on a board.

## User interface
- **New built-in shell for the T-Deck Plus: 4.4-style (Holo).** Home with five icons across, search bar and hotseat, app drawer, notification shade with quick settings, lock screen (no navigation bar), Recents switcher with a details button. Device and VM.
- **PURR tweaks (Settings):** navigation bar bottom or side, UI scale 1x to 3x in quarter steps, home columns, clock left/centre/right, battery percentage, transparency (off by default, with a warning that it is buggy). VM.
- **Art:** official Android 4.4.4 icons (Apache 2.0; sources and sha256 in `UI/holo-assets/MANIFEST.toml`, notice in `THIRD_PARTY.md`).
- **App icons:** an app can name a generic icon (`[display] icon`) or carry its own 48x48 picture in its package (`icon_image`); one lookup serves every shell. No app in `Apps/` has been rebuilt yet.
- **iPod Video** was the built-in for a while and is kept as an option (to become a Store theme pack); the iPod, Wheel, Type and Android shells stay in the tree.
- **Shared UI code** (theme, Settings, Developer Portal, permission prompt, task manager) no longer carries W10M file names. Shell isolation violations: 33 to 3.
- **Form screens:** the Network page and a system key registry; Messages draws chat bubbles by link.

## Speed and memory
- **Verify cache:** one signature check 1,160 ms to 276 ms; restart to shell about 48 s to 15 s. Off on DEV_LOCKED devices. `verifycache` admin command. Device.
- **RAM:** IRAM, heap and curve trims plus the Store, proximity and e-paper buffers moved out of fast RAM: free fast RAM about 18 KB to 55-60 KB (test build, device). `tools/ram_budget.py` and `spec/ram_budget.toml` check every board.
- **Kernel:** removed eight unused mbedtls curves (P-256, P-384, P-521 and Curve25519 stay). **HTTPS is untested.**

## Security
- **`mic` permission**, separate from `audio`, never implied.
- **Hardened (= DEV_LOCKED) grants:** powerful permissions last for the session only; the mic is asked on every use and never saved.
- **Pointer-range rule** for every catcall that takes memory from an app; CLI admin gate; `approllback <app>`.
- **Test console** (USB, full access) only in test builds; packaging refuses it without `--test-build`, the release tool flags it.

## Boards and boot
- Bootloader 0.5.1 (warm restart), 1.0.0 in the 1.2 pack. Boot packages 0.3.1.
- One board file per board drives build options and capabilities.
- Waveshare: e-paper home in four shades, fast display driver fixed. Heltec V3: node setup channel, full profile links.
- Loader and KittenOS builds work again. Only the W5500 driver is baked in; the rest load from the drivers partition.
- Proximity link and remote display (pairing, encrypted stream); Mini PDA desktop (MiniWin, MIT).

## Fixes
- The task list no longer asks the heap for stack sizes (it could abort the device).
- Store title bar uses the shell's bar instead of the Froyo one.
- Messages window blank in the new shell (VM only).

## Not in 1.2 / known
- Task Manager crash (`lv_indev` memory corruption) is not fixed (`plan7.md`).
- Waveshare audio and mic, audio player, video, Messages rebuild, Doom, SD testing: not done.
- Loader, KittenOS, Waveshare and Heltec images have not run on a device.
