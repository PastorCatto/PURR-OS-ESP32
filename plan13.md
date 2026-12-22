# plan13: the OOBE and Settings overhaul (proposal, 2026-12-21)

Owner's direction (2026-12-21): the OOBE gets a new flow in the Holo look; Settings is regrouped and its options redone, with the options left from before 1.0 removed and a whole Theme area added. **Nothing below is built.** These are the mock-ups and the lists to agree on first (UI changes are drawn before they are coded). Screens are 320 x 240; the T-Deck has no touch-only flow: every page works with the keyboard (W, A, S, D, Enter, Backspace) and the trackball.

## What is there today (read from the source)

- **OOBE** (`purr_oobe.c`, 1198 lines, pages shared with the host preview). Part 1 ran in the loader; the loader is now Broken Kitty (text UI), so part 1's LVGL pages are only used by the old wizard loader. Part 2 is KittenOS's first run: colour, legal and credits, account, date and time, done, with the install running in the background.
- **Settings** (`purr_ui_settings.c`, 2699 lines): nine pages (System, Devices, Network, Personalization, Apps, Accounts, Time and Language, Privacy and security, About) shown under **three section tables**: the Windows 10 Mobile one, the Froyo one, and the Holo one (Holo = the Froyo table plus "PURR tweaks"). The names are phone-era ("About phone", "Location & security", "Sound & display" with no sound page).
- The **theme controls are scattered**: Theme (dark or light), Colours, Wallpaper and Effects sit on Personalization / Appearance; the navigation bar, scale, home screen, status bar and transparency are on "PURR tweaks"; installed themes can be removed from a third place.
- The built-in shell is Holo; Froyo, the iPod shells and Type are installable shells and still need their own section tables, so those tables stay for them. The overhaul replaces the **Holo table and its pages**.

## The OOBE, new flow (Holo look)

One question per page, a progress strip across the top, Back always works, the install runs behind it from the first page.

```
 ┌──────────────────────────────┐   1 of 8      Welcome         language, then Next
 │ ● ○ ○ ○ ○ ○ ○ ○              │               Network         wired is detected; Wi-Fi list otherwise; "Use a dev server" only with developer mode
 │                              │               Installing      what is being fetched, by name (KittenOS, PURR OS, the boot screens)
 │      Welcome to PURR OS      │               Legal           the text the install job fetched; "I agree"
 │                              │               Account         name, password, "sign in automatically"
 │  Language   [ English     ▾ ]│               Look            dark or light, accent colour (the same controls as Settings > Theme)
 │                              │               Date and time   zone, automatic or manual, 12 or 24 hour
 │                    [ Next ▸ ]│               Done            waits for the install, then starts
 └──────────────────────────────┘
```

```
 ┌──────────────────────────────┐   Look page (page 6): a live preview of the choice
 │ ● ● ● ● ● ● ○ ○              │
 │  Choose your look            │
 │  ┌────────────┐              │
 │  │ preview of │  ( ) Dark    │
 │  │ the home   │  (●) Light   │
 │  │ screen     │              │
 │  └────────────┘  Accent      │
 │                  ■ ■ ■ ■ ■ ■ │
 │  [ ◂ Back ]        [ Next ▸ ]│
 └──────────────────────────────┘
```

## Settings, new tree (Holo)

Owner (2026-12-21): the group is called **Personalization** (not "Display and theme"); the Theme area lives inside it.

Eight groups instead of nine, named for a device and not a phone (the same names the Windows-era table used where they fit). Search stays.

| Group | Holds | Comes from |
|---|---|---|
| **Network** | Wi-Fi (status, list, saved), wired, the dev server (developer mode only) | Network |
| **Personalization** | see the Theme area below | Sound and display, Personalization, PURR tweaks |
| **Apps** | installed apps, install an app, permissions | Applications |
| **Accounts** | users, passwords, sign-in | Accounts and sync |
| **Date and language** | time zone, automatic time, 24-hour clock, language | Date and time |
| **Security** | boot policy, enforce signatures, privacy, the hardening state (read-only: a hardened device shows it, and only a reflash changes it) | Location and security |
| **Updates** | system update, channel (stable, or beta when developer mode is on), reinstall | the System update block in About |
| **About** | the version with the build id on a beta, security state, storage, the licences; "Developer options" appears here only with developer mode on | About phone |

```
 ┌──────────────────────────────┐   Personalization  (the Theme area)
 │ Personalization              │
 │ ──────────────────────────── │   Appearance   dark or light, accent colour, wallpaper, transparency effects
 │  Appearance                  │   Layout       navigation bar (bottom or side), home screen columns and alignment,
 │  Layout                      │                status bar (battery percentage), scale
 │  Shells and themes           │   Shells and   the built-in shell, installed shells (Froyo, iPod, Type), installed
 │  Brightness and sleep        │   themes       themes with Remove, "Get more" (the Store)
 │  Rotation                    │   Brightness   brightness, screen timeout, rotation
 └──────────────────────────────┘
```

## Options to remove or move: **you decide each one**

I cannot tell from the code which options are "from before 1.0"; these are the ones that look like leftovers of the phone and Windows 10 Mobile era or of hardware this device does not have. Say remove, keep or move for each.

| Option (page) | Why it is a candidate |
|---|---|
| "Show this screen on a PURR OS Mini" (System) | the Mini remote display; one switch for one accessory |
| "Add hardware and updates" (Devices) | Windows-era wording; hardware add and update now live under Updates |
| "Nearby devices" / "Pair a new device" (Devices) | the proximity link; keep only if it still works |
| "Network adapters", "Memory", "Startup" (Devices) | status read-outs; could join About |
| "Allow auto-connect on any network" (Network) | a security-relevant default worth a second look |
| The three section tables | the Windows 10 Mobile table has no shell that uses it now; Froyo and iPod shells still do |
| "PURR tweaks" as its own group | folds into Display and theme |
| "About phone", "Location & security", "Wireless & networks" | phone wording on a device that is not a phone |

## Order of work (each step host-tested and compiled before the next)

1. The Holo section table and the page headings in the new names (no behaviour change).
2. The Personalization group: move the existing Theme, Colours, Wallpaper, Effects and PURR tweaks controls into it.
3. Updates group: the system update block and the channel switch out of About.
4. Remove the options you mark as removed.
5. The OOBE: new page list and the Look page; the shared theme controls reused from step 2.
6. A preview render of every page (`tools/lvgl_host`) for you to check before it goes on the device.

## Where the OOBE and the device read their files (owner, 2026-12-21)

The OOBE's second stage and the device's updates read the command modules and kernel modules from the repository's `OTA/channels/<channel>/recovery/` folder, on the **PURR2.0** branch, so a device pointed at main sees nothing until the merge. The channel follows the build: a **beta build** (`CONFIG_PURR_BETA_BUILD`) reads `beta` while developer mode is on (it can switch to stable in Settings), and every other build reads `stable`. The modules are published into the same folder as the system image (`purrstrap dev ota --channel <c> --modules <folder>`), so they are updated together with it. It is behind `CONFIG_PURR_OTA_FROM_REPO` (default off) because the folder is empty until 1.3 is out: turning it on today would send every device to a 404. **At the merge to main:** change the branch in `CONFIG_PURR_OTA_BASE`, or move devices without a reflash with a signed move file (`purr_move.h`).
