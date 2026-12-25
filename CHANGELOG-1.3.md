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

- Meshtastic sends and receives from the start; **Listen only** is in its Settings (0.2.7 and 0.2.8 started in Listen only).

## Added and fixed on the evening of 2026-12-23 (host-tested; compiled unless said, not run on a device)
- **SD card:** a permission of its own (`sd-card`) for apps that see and change `/sd`, administrators only; `sd format erase` formats the card.
- **Store:** an item that needs a newer PURR OS is no longer offered.
- **New apps** appear on the Holo home screen without a restart; the Store's background service is no longer shown as an app.
- **Auditor:** repeated permission checks are one entry with a count, so they can no longer push the microphone and grant records out; apps' file calls are recorded.
- **Doom:** the "no game data" screen says how to leave it, and closes after 15 seconds instead of 30.

## The mesh node and the e-paper board, night of 2026-12-23
- A Heltec V3 node is built from source by one script; its pairing driver is the small one and says it is a Heltec. Without it a build carries no driver (it carried the full one, which does not fit).
- The PRG and BOOT buttons answer a pairing question without also typing into the shell. The Waveshare asks it on the e-paper screen, and its home has Wi-Fi and Pair pages.
- Security: no pairing prompt takes a "yes" from a press that began before it could be read (T-Deck dialog, node button, e-paper; on e-paper never once the screen has failed).
- Security: the T-Deck asks to pair only once it is unlocked (the question waits, with a notification); the e-paper board lets a new device in only while somebody is signed in.
- The Waveshare starts pairing after a sign-in typed over USB serial too (it did only after automatic sign-in).
- A node opens pairing for a new device with the shell command `pair`. On every board that time ends once one device has been paired.
- purrlink: `node NAME` (a node's command line over the link); `setup` and `wifi` wait until the device has been heard.

## The remote process, night of 2026-12-23 (host-tested; compiled; the screen, pairing, setup and shell paths run in the emulator; not run on a device)
- **Your computer as a PURR device:** `tools/purrlink` pairs with a device (six digits on both), shows its screen in your browser with touch and keyboard, opens its command line, sets up new nodes and hands over Wi-Fi.
- **Remote screen:** keyboard input from the client; a **second screen** mode (clock, date, battery, notifications) instead of a mirror; a very quick remote tap is no longer lost.
- **Nodes app** (new): nearby and paired devices, pairing, setting up a new node (name, administrator account, Wi-Fi, Meshtastic; other devices then show that name), a paired node's command line, and a tools menu for it (Status, Wi-Fi, Security; on a device with a screen: System, Storage, Apps, Network, Accounts).
- **Send an app to your device:** open Settings, Connectivity, **Receive an app**, then `purrlink send` from a paired computer. The device checks the signature itself (unsigned apps are refused), shows the name, version and signer, and installs only when you say so.
- **Send an app to another device:** Settings, Connectivity, **Send an app**, then choose a paired device and one of your apps. The other device asks its person before it installs. A computer can take one with `purrlink receive`.
- **Command line over the radio link:** with `remote.shell` on, a paired computer or device can sign in to a T-Deck's command line without a network. Same rules as over Wi-Fi; a sign-in ends with its connection, when the shell is switched off, or after 10 minutes unused.
- **Safer remote sign-in:** a wrong password now makes the next try wait longer (1, 2, 4 … 60 s), and reconnecting no longer resets it.
- **Safer device links:** one paired device can no longer pose as another, and a forged or replayed connection request no longer drops a working connection.
- **Screen sharing only to paired devices:** the remote display used to serve any device on your Wi-Fi while nothing was paired. It now serves paired devices only.
- **You stay in charge of your screen:** you are told when a paired device starts viewing it; a viewer cannot approve pairing, installing a sent app, trusting a repository or server, changing accounts or weakening security; and Forget now cuts a viewer off at once.
- **A paired device cannot wear out the flash:** it can hand over eight networks at once and then one every ten seconds, a network saved the same way already is not written again, and a new name from it is saved at most once a minute.
- **Link reliability:** messages between current devices are acknowledged and sent again until received, so setup and command lines survive radio loss; the network side of the link is retried if there was no network when it started.
- **Security:** pairing checked the other side's public key before using the device's own long-term key with it (it did not).
- **Emulator:** the proximity link now runs there (the emulator is a peer), including replies through a forwarded port.
- Small: list rows keep their second line to one line with dots, so it no longer runs over the title; app rows in Settings stop before their buttons, and an error now appears under the button you pressed (it went under whichever button was drawn last).

## Fixed and added overnight (2026-12-22/23; host-tested and compiled unless said, not run on a device)
- **Updates from Settings finish by themselves again:** when the system asks for a reinstall, Broken Kitty restores at once instead of waiting at its menu.
- **Broken Kitty updates over the air:** a system update now brings the newer (or rebuilt) loader too, written by KittenOS in the second stage.
- **Crashes:** opening apps while Meshtastic runs in the background (the loader did not give an app room for its variables); a likely cause of a rare screen panic on the Recents page.
- **Permissions:** apps now need `network` to download and `location` for position; the kernel refuses what was not allowed, and Settings has a switch for each. Turning a switch off means the app asks again.
- **Security fixes:** an app could make itself privileged; app file access reached other users' files and secrets; message export could overwrite the permissions file.
- **Display and power:** frames are sent by their own task while the next one is drawn; 240 MHz while drawing, 80 MHz idle; Settings lists the apps that keep the device awake.
- **Settings:** themes under Shells and themes, a Licences page, storage and Developer options in About; the sign-in screen names the build.
- **Store:** a withdrawn version is never offered and an installed copy of it is flagged; after an OS update the built-in Store replaces an older copy.

## The security database, 2026-12-24 (host-tested, screens checked in the PC renderer; not built as firmware or run on a device)
- A list of apps that must not run, by name and version or by the hash of their code, built into the kernel and updated over Wi-Fi as a signed image (boot or system key). Blocked apps cannot be installed or opened; a running one is closed. It can only block and report.
- `secdb` in the terminal (administrators) shows which copy is in use, checks for a newer one and turns the daily check on or off. The daily check is off by default; a later release turns it on.
- `purrstrap secdb check|hash|package`, and `dev recovery --secdb` to publish.
- The Security screen lists blocked apps under To check, has a Protection section (the database's date, the update switch, Check for updates) and a page for each blocked app with Remove.
- Setup now asks "Allow remote sign-in" on the account page (off unless you switch it on). Until now nothing could turn the remote administrator on.

## Not started or not finished
Waveshare audio and mic (bus ABI 9, catcalls `audio` 1.0 and `mic` 1.0 are decided), the SD card and Doom on the device, the Messages overhaul, the window server, UI packages, the Auditor, the no-PSRAM tiers. See plan1.md, D18 to D25.
