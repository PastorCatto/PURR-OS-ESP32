# Plan status, 2026-12-23

What each plan still has open. Read from the plans and spot-checked against the code; this audit built and ran nothing on a device. There are 12 plan files.

| Plan | Subject | State |
|---|---|---|
| 1 | Boot chain and the 1.2 restructure (D18 to D26) | Boot chain built and enforced. Restructure partly done. |
| 2 | Display performance | Good enough on the device; the rest is parked. |
| 3 | Hardening | Core done. Several designed items never built. |
| 4 | VM flavour (wired network) | Works. A few emulator tests never run. |
| 5 | Developer kit | Built. Never tried on a board. |
| 6 | App runtime | Built. SDK side not started. |
| 7 | W10M shell | Removed on your instruction, to be rebuilt later. |
| 8 | Repository and Store | Built. Hub signing is yours. |
| 9 | `ui` catcall, Files, Meshtastic, audio | Mostly built. Small items open. |
| 10 | Power | Built except light sleep in use. |
| 11 | Display link to a second board | Not started. |
| 12 | PURR OS inside an Android app | Not started. |
| 13 | Setup wizard and Settings overhaul | Built. |

## Open items

**Plan 1**
- Shells still reach into each other in 3 places (`tools/check_shell_isolation.py --report`).
- No `conformance.toml` for shells; shells and the Store are not packaged as separate downloads.
- `PurrOS/main` is still 112 flat `.c` files.
- Product name and boot animation: your call.
- No tier field in the board files for boards without PSRAM.
- Window server and its protocol: not started.
- Auditor: records permissions, grants, microphone, app starts and stops and, since today, file calls. The Security app is a mock-up only. Modules do not declare capabilities.
- `purr_compat_report()` has no reader; the driver index does not mark anything blocked.

**Plan 2** (parked by you, 2026-10-28)
- 80 MHz SPI, DMA draw buffers, video mode, tearing experiments, and the generic display-module work.

**Plan 3**
- No catcall or Settings switch for the secure status.
- Signed trust blocks can be replayed, and version floors are not signed (the second needs a hardware root of trust).
- Check-after-start, Quick check and Really fast boot: designed, not built. Fast startup stays off.
- Two policy questions (what `enforce` does with nothing bootable; the boot menu).
- Dev channel with a CI-held key: designed, not built.
- Release 1.2's power work list was never finished (see plan 10).

**Plan 4**
- eFuse burn test, network recovery from the loader slot, and the shared-bus stall in the emulator's model.

**Plan 5**
- App lifecycle in the SDK (phase D). Nothing from the kit has run on a board. The Android companion app is design only.

**Plan 6**
- SDK side of the runtime. A few open design questions (window layout, what background apps may call, state across updates).

**Plan 8**
- The hub's `hubsign.py` must write the details pages, and you sign the hub index.
- The Developer Portal has not been exercised in the VM.

**Plan 9**
- Messages compose screen with the network pill: mock-up waiting for you.
- Meshtastic: sends from today, but sending has never been tested on air.
- Audio: catcall and ES8311 driver exist; no WAV player; needs the Waveshare 1.54 on the bench.
- Open: which single app comes pre-installed, and whether the OS or the shell owns the on-screen keyboard.

**Plan 10**
- Light sleep is behind a setting that stays off until measured on a device.

**Plan 11 and 12**
- Plan 11: much of it built under `RemoteDisplay/SPEC.md` (status table in plan11, 2026-12-23); tried in the emulator, not on a device.
- Plan 12: not started.

## Next in your order
1. Proximity service: built 2026-12-23; sharing covers apps, from a computer or another device (not themes or drivers) (plan1, "Status 2026-12-23"); tried in the emulator, not on a device.
2. Heltec V3 onboarding: one script builds the node; boot, pairing, setup and its command line work in the emulator (2026-12-23, plan9). Left: the real board, node updates (cable only). Open for the owner: the name given in setup is not what other devices see (link driver interface step); admin-only commands are refused in the node's remote shell.
3. Waveshare 1.54 onboarding: e-paper Wi-Fi, Pair and question pages; a computer paired with it in the emulator (plan3). Left: the owner's decision on how a two-button board signs in, then first-run setup, the board.
