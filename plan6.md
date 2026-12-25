# plan6: the app runtime, API v2, and a Hyprland-style control surface

**Source of truth for this work.** Re-read after any context compaction. Update the Status table and
the Session log as work happens. Started 2026-10-26. It feeds plan5 (the developer kit): the kit can only
offer what the runtime has, and today the app ABI is a stub (`on_create`, `on_destroy`, one `console_print`).

## Goal

Build the real app system that `AppRuntime/SPEC.md` (v0.3) describes, and give it a control surface in the
spirit of Hyprland: **text configuration, rules, binds, dispatchers, queries and an event stream.**

- Extend the app API: the full lifecycle (create, resume, pause, save-state, low-memory, event, destroy) and
  a `catcall_get` dispatcher with real catcalls (console, app, sched, storage, system, an event bus).
- Build the manager: instances and states, foreground and background, switching, admission, the
  out-of-memory killer, teardown, unresponsive detection.
- Control it the Hyprland way, so a person at a shell, a config file, or a privileged app can do the same things.

## What "Hyprland style" means here (owner to confirm)

Hyprland is configured by a plain text file of `keyword = a, b, c` lines, controlled by **dispatchers**
(`hyprctl dispatch <name> <args>`), inspected by **queries** (`hyprctl clients`, `activewindow`, `-j` for JSON)
and observed through an **event stream** of `name>>data` lines. The mapping:

| Hyprland | PURR |
|---|---|
| `hyprland.conf` | `/etc/apps.conf` (system) and the user's `~/.config/apps.conf` |
| `general:option = value` | `general:max_apps = 8`, `general:reserve_kb = 64`, ... |
| `windowrule = float, class:^(foo)$` | `rule = background, name:sync*` / `rule = persistent, class:daemon` |
| `bind = SUPER, Q, killactive` | `bind = SUPER, Q, close active` |
| `exec-once = app` | `exec-once = launcher` (started once at boot, in order) |
| `hyprctl dispatch focuswindow x` | `purrctl dispatch focus <app>` |
| `hyprctl clients` / `activewindow` | `purrctl apps` / `purrctl activeapp` (both take `-j`) |
| socket2 events `openwindow>>...` | `purrctl events`, one line each: `openapp>>3,notes` |

"Create, destroy, and a bunch of other jazz" is the lifecycle plus the dispatchers. If the owner meant
something else by "Hyprland style" (for example the tiling layout of windows), say so: layout belongs to the
`ui` catcall and is not part of this plan.

## App API v2 (`purr_app_abi.h`, `PURR_APP_ABI_VERSION` 2)

The entry point still returns a table. v1 apps (two callbacks, one print function) keep loading: the runtime
sees `abi_version == 1` and adapts.

```
purr_app_table_t {            (v2)
    abi_version,
    on_create(env, state, len)   first start; state saved from the last run, or NULL
    on_resume()                  came to the foreground
    on_pause()                   left the foreground
    on_save_state(buf, cap)      optional; returns the length written
    on_low_memory(level)         1 = low, 2 = critical: free what you can
    on_event(ev)                 bus events the app subscribed to, timers, posted events
    on_destroy(reason)           user closed / update / killed for memory / unresponsive / shutdown
}
purr_app_env_t { env_version, console_print (kept for v1), catcall_get(name, min_version) }
```

Catcalls handed out by `catcall_get` (each a versioned table; an app that asks for one it was not granted, or
the board lacks, gets NULL):

| Catcall | Calls |
|---|---|
| `console` | `write`, `print`, `read_line` (foreground only) |
| `app` | `info`, `close_self`, `request_focus`, `post(name, data)`, `subscribe(prefix)`, `unsubscribe` |
| `sched` | `uptime_ms`, `sleep_ms`, `timer_start(ms, repeat)`, `timer_cancel` (timers arrive as events; four per app; at most one tick of a timer waits in the queue, so a slow app cannot crowd out its own button presses; a fired one-shot's place can be taken again) |
| `storage` | open, read, write, seek, close, mkdir, remove, list, stat, rooted at the app's own folder |
| `system` | uptime, free heap, largest free block, battery, time |
| `event` | `emit`, `subscribe` (the bus behind the text event stream) |
| `ctl` | `dispatch(line, out, cap)`, `query(line, out, cap)` (privileged apps only) |

## The manager (`purr_runtime.c`, in CoreOS, host-testable)

Pure logic over a host interface (load, unload, deliver, now, free memory, log, state storage). Nothing in it
touches FreeRTOS, so it is tested on the PC with fakes (`AppRuntime/SPEC.md` section 13) and then wired to the
device. On the device each instance gets a task and a queue, and `deliver` posts to the queue and waits for the
callback to return, with a timeout (a stuck app is marked unresponsive and force-stopped).

- **States:** starting, foreground, background, suspended, stopping, stopped (`AppRuntime/SPEC.md` section 4).
- **Admission:** memory needed plus the reserve must fit; otherwise stop the least important apps, retry, and
  fail without touching the foreground app.
- **OOM killer:** `low` sends `on_low_memory`; `critical` kills victims (suspended, then background, least
  recently used first, largest first among equals; never system, `persistent`, or the foreground app),
  with hysteresis and a minimum interval between kills.
- **Teardown:** mark stopping, deliver `on_destroy`, wait out in-flight catcalls (timeout, then force), release
  timers, handles and the memory block, remove from the registry, emit `closeapp`.
- **Saved state:** opt-in; saved whenever an app leaves the foreground, capped (4 KB), handed to `on_create`.

## The control surface

**Dispatchers:** `open <app> [args]` (alias `exec`), `close <ref>`, `kill <ref>`, `focus <ref>`, `cycle`,
`foreground`/`background`/`suspend`/`resume <ref>`, `pin`/`unpin <ref>`, `post <ref> <event> [data]`.
`<ref>` is an id, a name, `active`, `next` or `prev`.

**Queries:** `apps`, `activeapp`, `memory`, `rules`, `binds`, `version`; add `-j` for JSON.

**Events** (`name>>data`): `openapp>>id,name`, `closeapp>>id,name,reason`, `focus>>id,name`,
`state>>id,name,from,to`, `lowmemory>>level`, `killed>>id,name,reason`, `unresponsive>>id,name`,
`config>>reloaded`, plus whatever apps `emit` on the bus. Subscribers are registered sinks (the shell, the
system log, apps through the `event` catcall).

**Config** (`/etc/apps.conf`): `general:*` options, `rule = effect[ arg], matcher`, `bind = MODS, key,
dispatcher[, args]`, `exec-once = app`. Rule effects: `background`, `persistent`, `suspend`, `memory <kb>`,
`focus`, `nofocus`. Matchers: `name:<glob>`, `class:<daemon|command-line|ui>`. Reloadable at run time; a bad
line is reported, never fatal.

**`purrctl`** is the shell command (`purrctl dispatch ...`, `purrctl apps`, `purrctl events`, `purrctl reload`).

## UI model: apps do not know which UI they are on (owner decision, 2026-10-26)

Apps are written against an abstract surface and the `ui` catcall (`UI/SPEC.md`: widgets plus a canvas,
events through the app's normal queue), never against LVGL or a particular shell. The **Android shell** (the
card stack that was the first backend is removed, 2026-11-12) is the primary backend, and the
text console is a second one, so an app written once runs on either.

The way the two meet the manager: **a UI is just a client of the control surface.** A shell subscribes
to the event stream (`openapp`, `closeapp`, `focus`, `state`, `killed`) to create, reorder and remove cards,
and a gesture calls a dispatcher (swipe to dismiss = `close`, tap a card = `focus`, minimize = `background`).
The text shell does the same through `purrctl`. So the manager never imports a UI, and a new UI needs no
manager change. Each running app is a card whose title and icon come from its manifest and whose content area
is the app's own surface.

**How it is tested (by me, in the emulator):**
1. Host tests for the manager (fakes), run with `components/coreos/test/host/run.py`.
2. The text console on the VM image: `purrctl ...` typed through the emulated keyboard, output read from the
   serial log. This is the easy path to automate and is the first thing checked on the device.
3. The card stack: drive it with injected touch (the headless runner gets a `HEADLESS_TOUCH` script) and read
   the screenshot. No change of UI is needed; the text path covers logic and the card path covers the look.

## Phases

| # | Phase | Result |
|---|---|---|
| A | `purr_app_abi.h` v2 (tables, reasons, event types) and the manager core: instances, states, launch, close, focus, admission, saved state | host tests pass |
| B | Rules, binds, config parser, dispatchers, queries, event stream, OOM killer, unresponsive detection | host tests pass |
| C | Device runtime: a task and queue per app, the catcall implementations, console routing, `purrctl`, boot-time `exec-once` | a sample app runs, switches and gets killed in the VM |
| D | SDK side: v2 template(s), a header-only helper layer (`purr_app.h`) over the catcalls, `apps build` checks the v2 ABI, spec updates (`AppRuntime`, `Catcalls`, `AppSDK`) | `purr new app` produces a v2 app |
| E | Permissions hooks (which catcalls a class gets), then the `ui` catcall (own plan) | later |

## Status

| # | Item | State |
|---|---|---|
| A | ABI v2: `purr_app_abi.h` additions (reasons, events, `purr_app_table2_t`, env `catcall_get`), `purr_catcalls.h` (console, app, sched, storage, system, event, ctl); manager core in `purr_runtime.c` | done; host tests pass |
| B | rules, binds, config parser, dispatchers, queries (`-j` JSON), event stream, OOM killer with hysteresis and kill interval, unresponsive reporting, `exec-once` | done; `test_runtime.c` 206 checks pass, full CoreOS host suite passes |
| C | device runtime (`main/purr_catrt.c`: a task and queue per app, manager task, console/app/sched/system/event catcalls), platform glue and `purrctl` in `commands.c`, boot self-test (`purr_rt_selftest.c`, `Apps/rtdemo/`) | working in the emulator: 39 of 40 self-test steps pass (the 40th is a script ordering mistake); signed apps run, unsigned and tampered apps are refused; saved state, timers, events, config reload, binds and admission checked; `purrctl` typed at the shell not yet tried; `storage` and `ctl` catcalls not built |
| D | SDK side | todo |

## Open questions

- Whether "Hyprland style" is the control and config model above, or also window layout (see above).
- The key a `bind` uses as `SUPER` on a T-Deck (it has Alt, Sym and Mic keys, no Super).
- Importance classes beyond `persistent`; whether an app may declare itself more important.
- Which catcalls a background app may use (permissions chunk).
- State versioning for apps that update to a build that cannot read the old state.

## Session log

- 2026-10-26 (even later): `exec-boot` (essential apps, at boot) and `exec-once` (everything else, after the
  first login: `purr_catrt_user_logged_in()` from `purr_session_started()` in main.c) added and host-tested;
  default `/etc/apps.conf` documents both.

- 2026-10-26 (later still): phase C works on the device in the emulator (see Status). Owner asked that apps
  never run unsigned: enforced by `purr_image_verify` (key, role, hash and signature, in every secure mode),
  surfaced as `PURR_RT_E_UNTRUSTED`, a `refused>>name,untrusted` event and a clear dispatcher message, with
  host and VM tests. Owner plans to switch UIs and shared a Windows 10 Mobile LVGL shell: see plan7.md. The card
  stack integration planned above is therefore on hold; the runtime's event/dispatcher seam is what a new shell uses.

- 2026-10-26 (later): phases A and B written and tested on the host. New files: `coreos/include/purr_runtime.h`,
  `coreos/src/purr_runtime.c` (added to the coreos CMake list), `coreos/include/purr_catcalls.h`,
  `coreos/test/host/test_runtime.c`. Owner decided apps are UI-agnostic with the card stack as the primary backend
  (see the UI model section). Owner is demoing the emulator, so no emulator work until told; phase C needs it.

- 2026-10-26: owner asked to extend the app API first and build the full system, "Hyprland style". Read
  `AppRuntime/SPEC.md` and `Catcalls/SPEC.md` (most of the design is already there). Wrote this plan.

### Merged into plan5 (owner, 2026-10-28)
The app runtime is part of the developer kit, so plan6's remaining work (phase D, the SDK side) is tracked at the bottom of plan5 and
plan6 stays as the design reference. Added to the runtime: background lifecycle. An app that is not shown is unloaded, or frozen
(tasks suspended, memory kept) when it must stay open; a frozen app only runs for its alarm window (plan10).

### Background cap (owner, 2026-10-28)
See plan5: 5 resident background apps total, 3 user and 2 service (daemon) apps; services wake on a 30-60 s plan10 alarm on hardware.

## The game surface: decisions (owner, 2026-11-01; designed, nothing built)
For emulators and games as portable modules (plan5, "Game packages"). Decided with the owner:
- **New app kind `game`.** While one is in front the shell stops drawing (LVGL goes idle) and the game owns the display and the buttons. Holding the **menu key** always returns to the OS (task view); a short press belongs to the game.
- **Pixel path: the game scales and converts, the OS pushes pixels.** A `game` catcall with `acquire` (panel size, RGB565), `lcd_write(x, y, w, h, pixels)` as an asynchronous DMA push, `wait_done`, `frame_end(target_fps)` and a microsecond timer (no vsync pin on the T-Deck: timer-paced). Matches the shape of Retro-Go's display layer so the port is mostly mapping calls.
- **Buttons:** the game reads a button bitmask; the OS maps hardware to buttons from the board file's `[game.keys]` table (the one the target generator reads).
- **Everything as modules:** no hybrid for now. Module code runs from PSRAM through the instruction cache, so CPU-heavy cores may be slower than Retro-Go's internal-RAM builds; accept it first, find the hot spots later (an option then: a small "pinned code" region copied to internal RAM).
- **Game admission (owner, 2026-11-03):** the 1.0.15 demo would not open with about 24 KB of internal RAM free: every app needs its 10 KB task plus the 24 KB system reserve (34 KB). A game owns the screen and pauses the shell, so no job task (Device Manager, Store) can start while it runs: its reserve is 8 KB (`game_internal_reserve_kb`, `cfg.game_internal_reserve`), so it needs about 18 KB. Host test added. Not run on the device. Measured by the owner on 2026-11-03 (idle, on the home screen): 50 KB internal RAM free without developer mode, 42 KB with it (8 KB less; cause not found; the job tasks in `purr_w10m_devportal.c` and `purr_catrt_devices.c` are deleted when they finish, so they are not it). The larger question stays open: why only 24-31 KB of internal RAM is free at idle (about 80 KB at boot); to find out, read the free figure after each app opens.
- **Screen stays on in a game (owner found it, 2026-11-03):** the 1.0.15 demo "hard locked" when a key was pressed: the screen-off timeout had turned the backlight off, a game's raw keys do not count as activity and the shell is paused so nothing woke it. `purr_catrt_game.c` now takes a `PURR_WAKE_SCREEN` lock for the game's slot in `take()` and drops it in `release()`. Not built or run yet. If the screen is off for another reason (the owner pressed sleep), a game cannot wake it by keys; the menu key (GPIO 0) is a separate path and still works.
- **Still to design:** the `audio` catcall (and an I2S output driver class, which does not exist), a thread interface (Retro-Go uses two or three tasks), SD access for ROMs and saves (the `files` catcall reaches `/home` only), the libc shim table, and bigger memory budgets for modules.
- **Order:** (1) the `game` kind with screen, buttons and timing, and a demo module; (2) audio; (3) threads, files and the libc shim; (4) a PURR backend for Retro-Go's `rg_system/rg_display/rg_input/rg_audio/rg_storage`; (5) the cores, lightest first.
- **Finding for phase 1 (input):** the keyboard driver (`kbd-i2c`) reports characters, one per press, with no release and no "held" state. A game needs which buttons are held, which on the T-Deck means putting the keyboard controller into its raw mode (write 0x03, then read a 5-byte bitmap of pressed keys, as Retro-Go's T-Deck target does) for as long as a game is in front, and back to character mode on leaving: a new operation on the keyboard driver (or a raw read in the kernel), not just a mapping table. The display driver's `blit` is synchronous (returns when the data is sent), so the first `lcd_write` is a plain blit; asynchronous DMA with double buffering is an optimisation after it works.

### Phase 1 built (1.0.15; run in the VM, not on a device)
- `PURR_APP_KIND_GAME` (3); the `game` catcall (`purr_catrt_game.c`, `purr_cc_game_t` in `purr_catcalls.h`): `lcd_write`, `buttons`, `ticks_us`, `quit`, panel size. Ownership follows the app's place in the runtime: when a game is brought to the front the shell stops drawing (`purr_ui_service_pause`) and the keyboard goes into raw mode; when it leaves the front or stops, both come back and the shell repaints everything. `lcd_write` and `buttons` refuse for anything but the owner, so a frozen or background game cannot draw over the shell.
- Leaving a game: an `esp_timer` watchdog independent of the game watches the menu button (GPIO 0 on the T-Deck Plus, shared with the trackball click): held for a second, the game goes back to the start screen (`purr_catrt_home`), so a hung game can always be left. Touch is not served while a game is in front (LVGL is paused), so the swipe does not work there; the menu key does.
- Raw keys: a new driver `kbd-raw` (`Modules/drivers/kbd_raw_module.c`, a board device `kbdraw`, published to the dev server's driver list): control through `read()` (0xB1 mode, 0xB2 raw read). The T-Deck Plus key table (bit number -> button) is a C table in `purr_catrt_game.c` taken from the board file's `[game.keys]` (to be generated). **Unconfirmed on a unit:** the command 0x04 that returns the keyboard to characters (0x03 for raw is Retro-Go's); if it does not, a restart brings the characters back.
- A game is frame-driven for now: one frame per sched timer event (each finished well inside a callback's 3 seconds). A loop that runs forever, as Retro-Go's cores do, needs the thread interface (phase 3).
- `Apps/gamedemo/`: a bouncing square, a row of button lights and a frame-time bar. In the VM: the game took the screen, the shell stayed off, and when the app closed the shell came back fully repainted. The buttons and the menu key could not be tried there (the emulated keyboard has no raw mode); they need the real device.

## 1.2 scope: more catcalls and permissions, apps with their own UI, games (owner, 2026-11-26; planned, nothing built except the `link` catcall)

**Why it is the big one.** The iPod Video themes (plan7.md) are the push for 1.2, and with them the app runtime opens up. The full hardening suite comes later, not in this round: new permissions are added with the same prompt-and-gate machinery as today (`purr_perm.c`), and the hardening pass reviews them afterwards.
- **Already in (committed 2026-11-26):** the `link` catcall and the `link` permission (nearby, pair, send, receive on the proximity link; `purr_catrt_link.c`), for the Nodes app. `PURR_PERM_COUNT` is 11.
- **Apps bring their own UI.** Today an app draws through the `ui` catcall (our widgets inside the shell's windows). 1.2 adds a way for an app to draw its own screen (its own layout, fonts and pictures inside its area, or the whole screen when it asks), with input events delivered to it. Rules: it runs only when the shell is at UI ABI level 2 (`purr_shell_compat_mode()` is false); the frame (status bar, the back corner and double Backspace, the lock) stays the shell's, so an app can never trap the user; the permission is asked at install.
- **Games.** An app that draws its own UI also needs a frame loop and direct input (keys, touch, later the Playtime pad), plus audio. The catcalls to add, in order: a frame timer with a fixed step, a pixel or sprite surface with a blit, a key/touch state query, sound. A game is an ordinary signed app; the first ones are chosen after the catcalls exist.
- **More permissions.** New ones are needed for the own-UI surface, audio, and game input; each is a row in `purr_perm.c` with its text, and the SDK learns them the way it learned `link`.
- **Version.** All of this is the 1.2 release; the loader and kernel-loader numbers stay the owner's to name (memory: loader/KittenOS version).

## 1.2: apps as daemons with a UI description, and one copy for every device (owner's brief, 2026-11-27; first slice built)

**The owner's idea.** The three UIs (iPod Video, Server Tools, Mini) should not all show an app in one unified look, and an app should not draw at all when it can serve data: **Messages is a daemon that provides rows and pictures, plus a config file that says how each UI should paint it**; the shell talks to the daemon and paints. That same package then moves between a headless node and a device with a screen: the only difference is the config file. It needs an **app ABI bump**. And the **big push: one copy of every app** that downloads and runs on any device (a low-end one too, as long as it is small enough), instead of a T-Deck Plus copy, a Waveshare copy and so on.

**The model (ABI v3, `purr_app_abi.h`).**
- An app of ABI 3 has the whole v2 table and adds: **views** (`on_view_count`, `on_view_row`: named lists of records, a record is `field=value` lines, no pointers, so it can cross a link to a screen on another device), **actions** (`on_action`: send, mark read), **pictures** (`on_image`, not used yet) and **descriptions** (`ui_descs`: one per UI profile). The env gains `view_changed(view)`. Every callback runs on the app's own task (the runtime queues it there: `purr_catrt_view_count/row/action`), so an app may use its catcalls inside one. An app below v3 is unchanged and keeps drawing with `ui`; the loader takes 1, 2 and 3.
- A **description** is the app's `ui/` folder: `views.toml` (what the daemon serves: fields and args of each view, the actions) and one `<profile>.toml` per UI profile (`default`, `ipod`, `ipod-mini`, ...): screens (`kind` list, detail or compose) with the roles every UI knows (title, row title, sub, badge, value, icon, tap, back, hint, send) as templates (`{name}`), navigation as `open:<screen>?<args>` or `action:<id>`. The build checks everything it can: templates may use only fields the view gives, taps may open only screens that exist and run only declared actions, a `home` screen must exist. A shell with no file for its profile takes `default`.
- **Built (host-tested):** the compiler (`purrstrap/lib/uidesc.py`, `scripts/uidesc.py` check/build, 11 tests; `apps build` and `tools/vm/publish_apps.sh` compile an app's `ui/` and carry it inside the app as `ui_blobs.c`), the binary format and its bounds-checked reader (`purr_uidesc.{c,h}`, `test_uidesc` 32 checks against a blob the compiler wrote), the ABI and the runtime side (`purr_catrt.c`: v3 accepted, calls on the app's task, `purr_catrt_ui_desc`), **the iPod Video shell painting an app from its description** (list, detail, compose; rows from the app, taps navigate or run actions, the app's `view_changed` refreshes the screen), the demo app `Apps/viewdemo` (a daemon with two views, an action and descriptions for `default` and `ipod`), and the descriptions of Messages written (`Apps/messages/ui/`) and checked.
- **Seen working in the emulator (2026-11-27):** the demo app, a v3 daemon that draws nothing, listed in Apps (DEV mark: it is unsigned), opened, its home painted by the iPod shell from the `ipod` description (four rows with the glossy letter pictures, the time at the right), a tap opening the `detail` screen with `id=1` (name, sub, when, owner from the app's `item` view). It needs the VM-flavour kernel (`out/vmipod`: `cmake -B out/vmipod -DIDF_TARGET=esp32s3 -DSDKCONFIG=<abs>/out/vmipod.sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.board.tdeck_plus;sdkconfig.profile.full;sdkconfig.flavor.vm"`), because only that flavour finds developer mode in the emulator (the bootloader hand-off is missing there) and so loads an unsigned app; the image is `tools/vm/mkimage_dbg.sh` with `DEV_MODE=1` and a root from `make_root.py` carrying the app as `/home/admin/apps/viewdemo/package.cat` and `/etc/system.conf` = `dev.unsigned_apps=1`. The compose screen and the `view_changed` refresh were not exercised.
- **Messages converted (2026-11-27, 0.3.0, seen in the emulator):** `Apps/messages/messages.c` is now a v3 daemon (5.7 KB against the old 970-line drawing app, which is kept as `Apps/messages/legacy/messages_v2.c`): it serves `threads`, `messages` (a thread, marked read when opened), `message` (one in full) and `people` (the nodes a service has heard) and does `send` and `mark_read`; its descriptions (`ui/default.toml`, `ui/ipod.toml`) are painted by the iPod shell: threads with the unread count and time, a thread, one message, "New message" listing people, a compose screen. Seen: the permission question for `messaging` appears over the painted screen and, once answered, the Echo bot thread shows with its unread count; a conversation opens with its messages and a Write row; a message was sent from the compose screen and the action reached the daemon (it answered "That service is not running" only because the test had closed the Echo service). Needed on the way: the description language gained `links` (rows after the list: "New message", "Write"); a daemon cannot ask a permission while it is in the background, so the shell brings a view-serving app to the front when it opens it and the app retries its `subscribe` at the first view call; the shell takes the keyboard back for every page. **Not done:** pictures, emoji and attachments (the old pages), contacts, storage/export pages (they come back as description screens when the language can say them), the Mini and Server Tools painting Messages, and **the signed package for a device**: the kernel embeds `out/link/messages.cat` signed with the developer key (id 4); the old v2 one was moved to `out/link/messages.cat.v2-signed`, so a kernel built now carries no Messages until the new `out/apps/messages.cat` is signed with key 4 (the owner types its passphrase).
- **Left over from the first slice:** pictures (`on_image`, avatars); the Server Tools and the Mini painting descriptions (the Mini would ask over the link: the records are plain text for that reason); a profile per shell announced by the shell (the iPod shell asks for `ipod` now); sub rows and badges in the iPod renderer; a headless node serving views to a T-Deck over the link end to end.

**Views across the link (built 2026-11-28; seen in the emulator for Server Tools, not on hardware):**
- **The protocol** (`Modules/vdisplay/purr_rdview.{h,c}`, `test_rdview` 33 checks): a binary request/reply pair on the shell's terminal channel, only after the remote shell login (so the client is paired and signed in; the host decides who may ask). Ops: `APPS`, `DESC(app, profile)` (a description longer than one frame comes in ordered chunks, falling back to `default`), `COUNT`, `ROW`, `ACT`, `HELLO(profile)`. The server (`purr_rdv_serve`) takes a table of callbacks; the client calls (`purr_rdv_*`) use the same link table as `purr_rdclient`. Chunks are 192 bytes, a reply up to 6 KB; every wrong frame, size or order is refused.
- **The host** (`PurrOS/main/purr_rdview_host.c`): backed by `purr_catrt` (only apps that are RUNNING and serve views are offered; starting one for a client is a later step); `purr_rd_host.c` hands a request frame to it after a login, for the Mini over TCP.
- **Server Tools paints a node's app** (`purr_ipod.c`): a new **Apps** row on the node's home lists the apps it serves; opening one fetches its `ipod` description once and then paints it exactly like a local app; the four places that differ are `ap_v_count/row/action/desc` (local runtime or the session), the screen asks again every five seconds because a remote app cannot send change notices yet. The pretend node of a VM (`purr_demo_node.c`, generated by `tools/vm/gen_demo_node.py` from the viewdemo description) serves a pretend app so this can be tried without a radio: seen: Apps → demo → the painted list (four rows with pictures) → a detail screen (owner PURR-DEMO). Found on the way: `out/apps/ui-viewdemo` was compiled before the description format gained `links`; rebuild it (`purrstrap uidesc build`) whenever the format changes.
- **The Mini paints them too** (`PurrOSMini/main/mini_apps.c`, built into the Mini firmware, 0xd3610 bytes of 0x1a0000; seen in the host renderer with the pretend node, not on the CYD): Server Tools' **Apps** entry asks the host (`purr_rdv_apps`) and lists what it serves (the plain `apps` command is the fallback when it serves none); an app's description arrives once (profile `ipod-mini`, the host falls back to `default`) and its screens are painted with the Mini's own screens: a list is the new `mini_ui_list` (title and one value at the right: the badge, else the value), a detail is the text view, a compose screen is the keyboard, links come first, taps open screens (a stack six deep) or run actions. The link adapter (`mini_link_rdc_init` in `mini_link.c`) puts the client on the encrypted TCP stream (the receive peeks first, so nothing-waiting costs no wait) or on a node's radio session. The Mini's sub line is not shown (no room). Requests must fit 128 bytes (the Mini's send limit).
- **Finished 2026-11-28 (same day):** (1) **starting an app for a client**: the apps list now also carries the installed apps that are not running, marked `?name`; `OPEN` makes the host start one (`open <name>`, wait up to two seconds for it to serve views); an app that draws its own screen is closed again at once and the client is told `-3` ("it draws its own screen: open it on that device"); both Server Tools and the Mini do it. (2) **Change notices**: a per-app counter in the app runtime (`purr_catrt_view_gen`, moved by `env->view_changed`) and a `GEN` op; a remote painter asks for it every three seconds and fetches the rows again only when it moved (a push would need a second writer on the encrypted stream, so it is a poll of a counter). (3) **Pictures**: `IMAGE` (an app's `on_image`, RGB565 up to 32 x 32, in frames), a row icon of the form `@id` in a description means a picture, fetched into a PSRAM cache (16 pictures) when the list is fetched and shown instead of the letter tile; seen in the emulator over the pretend node (four round pictures in the demo list); the Mini has no icon column, so it shows no pictures. (4) **The loadable iPod shell** builds with `purr_rdview.c`, `purr_rdclient.c`, `purr_rdterm.c` and `purr_uidesc.c` in its source list (`purrstrap shells build --board tdeck_plus --source PurrOS/main/purr_ipod.c,PurrOS/main/shell_modules/purr_ipod_module.c,Modules/proximity/purr_rsetup.c,Modules/proximity/purr_px_setup.c,Modules/vdisplay/purr_rdview.c,Modules/vdisplay/purr_rdterm.c,Modules/vdisplay/purr_rdclient.c,PurrOS/components/coreos/src/purr_uidesc.c --kernel-build out/debfull ...`); six names were appended to the shell export list (`purr_catrt_view_image`, `heap_caps_malloc`, three FreeRTOS mutex functions); the pretend node's hook is now a pointer the built-in glue sets.
- **The node serves views too, without an app runtime (2026-11-28; the Heltec V3 kernel builds with it, 4% of its partition left; seen in the emulator on the T-Deck's pretend node, not on a node):** `PurrOS/main/purr_node_views.c` is one native app, "node", whose pages are the device's own data: **Status**, **Services** (Meshtastic with a switch, remote shell, Wi-Fi), **Logs** (the last 24 console lines: a small ring fed by a hook on `esp_log_set_vprintf`, installed by a constructor so it catches the boot), **Accounts**, **Updates** (the versions, and "Check for updates" asking the server). Its description is `PurrOS/main/nodeview/ui` compiled into `purr_node_views_ui.c` (`tools/release/gen_node_views_ui.py`; the format changed once already: run it again when it does). `purr_node_term.c` serves request frames from the administrator who signed in (the same gate as the shell); on a T-Deck the same file is compiled and the VM's pretend node serves its REAL pages next to the demo app. Server Tools' rows Services, Logs, Accounts and Updates open those pages (they were "not on the node yet" notices); the Mini's node menu has a Pages entry. This closes the Server Tools gap in the old list. A node with an app runtime would add apps next to "node".
- **Not done:** apps on a headless node (no app runtime there); the Waveshare 1.54 build was not tried here (its build folder was configured on Windows).

**Colours: a free colour and one per app (built 2026-11-28, seen in the emulator).** The theme has a 21st accent, "Custom", whose colour is the user's own (`purr_theme_set_custom`, saved as `custom=RRGGBB` in the theme file; `settings set theme.accent #RRGGBB` does the same). The iPod shell's Colours page has a **Custom colour** page (a palette: eight hues in three tones and a row of greys; tap one: the whole system follows) and, under **Per app**, a page per app with the same palette and "Use the system accent": the choice is kept as `ui.appcolour.<app>` and used while that app's described screens are up (the status strip, rows, buttons); "Reset all colours" clears them too. An app can also ask for a colour itself: a screen of its description may say `accent = "Teal"` (one of the twenty named accents; `purrstrap` stores it as index + 1 in the screen record's flags byte, no format change; the user's choice for the app wins over it). Window apps that draw with the shared screens (the v2 ones) keep the system accent: they would need the theme to carry an accent per sheet. The Mini's blue stays fixed (it has no setting yet).

**One copy for every device (built).** `purrstrap modules build --board any` (and `apps build`, whose default board is now `any`) builds an app **once**: the ESP32-S3 toolchain (the chip of every board that has the app runtime today: T-Deck, Waveshare, Heltec, Playtime), and the header says chip any, which the loader and the repository tooling already understood (`PURR_CHIP_ANY`, `chip: any` in the index). Drivers and system modules stay board specific (`--board any` refuses them; tested). `tools/vm/publish_apps.sh` builds `any`. Still to do: a classic ESP32 (the CYD's chip) check of the code (no board with an app runtime has one today; the portable subset is to be proven by running an `any` app on both), `[requires]` in the manifest (the screen, the RAM, the catcalls) so a low-end device can tell at once that an app does not fit instead of failing at load, and the Store listing one item, not one per board.

## 1.2: the `settings` catcall: an app asks for a page of Settings (owner, 2026-11-27)
**The idea (owner):** an app that needs the user to change something (the Wi-Fi network, the colours) should be able to ask for that Settings page directly, and the OS shows it either in the UI that is running or in a separate app.
- **Built (`purr_cc_settings_t` in `purr_catcalls.h`, `purr_catrt_settings.c`; seen through the shell's own Wi-Fi row in the emulator):** `settings->open("wifi")` (also "network", "display", "system", "devices", "battery", "colours", "personalization", "apps", "accounts", "time", "security", "developer", "about") opens Settings **on that page, over the app**, on the UI task; **Back from that page returns to the app** (it leaves Settings, it does not walk up to the main page). An unknown page is refused (`PURR_SETTINGS_BAD`). **No permission** (the app changes nothing: the user does, in the OS's screen), but **only the app in front may ask** (`PURR_SETTINGS_BACKGROUND`): a background app cannot pop a screen over the user. The home screen's Wi-Fi row uses the same call (`w10m_settings_open_page`), so it lands on the Network page instead of the Settings front page.
- **Single settings (built 2026-11-28, compiled, not seen):** `settings->open("wifi:<network name>")` opens the Wi-Fi page with that network chosen and its password form ready; only the Wi-Fi page takes an argument today. **Not built:** the **separate app** way (a shell where Settings is an app of its own would answer the same call by opening that app on the page: the call is the same, the shell decides), a result back to the app (it learns the user came back through the app's normal resume), and an app actually calling it (no shipped app does yet).

## Why apps are headless: the ground for VirtualGPU stage 2 (owner, 2026-11-27)
**The goal (owner):** lay the apps out headless, so that when the second stage of the VirtualGPU framework comes (plan1.md "VirtualGPU modes": 1 Mirror, built; 2 Extend; 3 Secondary GPU, the client is the GPU and the host is the CPU) the ground is already there.
**How the pieces map (what exists, what each mode still needs):**
- **An app that serves** (ABI 3: views, actions, pictures, descriptions) never draws, so it can run on one device and be painted on another. This is the CPU half of mode 3.
- **The records are plain text** (`field=value` lines, no pointers) and the description is a small checked binary: both are made to cross a link. The description language says what a screen is (list, detail, compose), not how it looks, so each client paints it in its own profile (iPod Video, Mini, Server Tools).
- **A headless node** (no screen: the Heltec) can host such an app and serve it to a T-Deck or a Mini; the same package runs on both, which is the "one copy for every device" rule.
- **Still to build for stage 2:**
  1. a **transport for views and actions** over the proximity link (the link has an RPC channel, `PURR_CC_LINK_CH_RPC`; the view calls are small and synchronous, so a request and answer pair per call, with a record cache on the client);
  2. the **client side**: a renderer that asks for a description and paints it (the iPod shell does it for a local app already; the Mini and Server Tools do not), and **tells the host which profile it is** (the VirtualGPU HELLO has room for a mode);
  3. **change notices** across the link (`view_changed`) so a client redraws when the host's data changed;
  4. **pictures** (`on_image`) as RGB565 blocks, for avatars and icons;
  5. **input back**: a tap is already an `open:` or `action:` of the description, so the client sends only the screen it opened and the action it ran, never raw touches;
  6. **who may do what**: the permissions are the HOST's (the app asks its own OS), the client can run only actions the description declares, and a client must be paired and in a session first.
- **Mode 2 (Extend)** is different: the host's own apps keep drawing on a second display, so it needs the display side of the framework more than this work.

## 1.2: full-screen apps and games, and Doom as the first one (owner, 2026-11-27)
**The owner's brief:** apps and games must be able to draw the whole display themselves, with very little more than a thin wrapper (Doom draws straight to the display); a game that is moved to a second display switches automatically to a full buffer; the ESP32 Doom is to be the first game, to show how full-screen content and custom UIs are handled, so that native apps and user apps stay compatible with the system.
**Built (2026-11-27; host-tested, and seen in the emulator on the T-Deck VM):**
- **`game` catcall version 2** (`purr_cc_game_t`, appended: a version 1 game is unchanged): `surface(w, h)` gives the game a frame buffer (RGB565, in PSRAM, up to 800 x 600, one per game, kept until the game is destroyed so an engine may keep its pointer across a pause), `present(x, y, w, h)` shows the part that changed, `display()` says whether the picture is on this panel (0) or a second display (1).
- **Placement is the OS's business** (`purr_surface.{c,h}`, `test_surface` 138,582 checks): a picture that fits is centred; one up to twice the panel is averaged down by two (Doom's 640 x 400 becomes 320 x 200, centred on a 320 x 240 panel); a larger one is cropped. Only the changed rectangle is copied, in blocks the scratch buffer holds; nothing is ever written outside the display. The first frame blacks out the bars the shell left around a smaller picture (the shell strip goes with them), so the game owns the whole panel.
- **A second display (built 2026-12-24; host-tested placement, not run on hardware):** `purr_catrt_game_set_remote(blit, width, height, left)`: while one is set, `present()` draws there instead of on the panel, placed the same way for that display's size (centred, halved, cropped), the first frame whole and then what changed; the panel goes black and keeps the buttons; `lcd_write()` stays on the panel. The VirtualGPU Extend session sets it while the setting `remote.game` is on (RemoteDisplay/SPEC.md 7b); a game needs no change (`display()` says 1). Not built: moving one app's window there, and a way to choose it on screen (mock-ups wait for the owner).
- `Apps/surfdemo` (a 320 x 200 animated frame drawn into the surface, the shape of a Doom port) seen in the emulator: surface granted, 200 rows centred, black bars, animating. The older `gamedemo` (rectangles through `lcd_write`) still works.
**What Doom needs (not built; nothing of it has been tried):**
1. an ESP32 Doom port (the engine, its game data (a WAD), a way to read the WAD from flash or the SD card through the `files`/`storage` catcalls) built as ONE app package with `--board any`; the engine's frame buffer is replaced by `gm->surface()` and its "finished a frame" call by `gm->present()`; the licence of the engine and of the WAD has to be checked first (the shareware WAD is free to distribute; the engine's licence is the GPL: plan on the package carrying its licence text and source offer);
2. **size**: the app loader takes one 64 KB page of code (`PURR_APP_LOAD_MAX_PAGES 1`): an engine is several hundred KB, so games need a page budget of their own, as the shells got (`PURR_SHELL_LOAD_MAX_PAGES`);
3. **audio** (a sound catcall: not built) and **keys** (the `buttons()` map exists for the T-Deck; WASD-style keys through the key map are the shell's, not the game's);
4. the PSRAM the engine needs next to the surface (a 640 x 400 buffer is 500 KB).

### Doom built (2026-12-23; played on the PC with the app's own code, NOT run on a device)
- **The app** (`Apps/doom`, `tools/doom/build.sh`): doomgeneric's engine (GPL-2.0-or-later, `CHANGES.md`), PURR's platform layer (`purr_doom.c`) and a small C library (`purr_libc.c`, apps get none). One `--board any` package, 320 KB, 9 of 16 pages. Game data: shareware `doom1.wad` in `/sd/purr/doom/` (not in the repository). Sound effects mixed at 11025 Hz; no music. Saves in the app's folder. Controls (T-Deck): E S D F move and turn, L fire, Space use, Enter select, Backspace menu, Shift strafe, O run, P next weapon, mic map.
- **What the OS gained:** `game` version 3, `memory()` (one PSRAM block up to 5 MB, data only, freed with the game); a game budget of 16 pages (`PURR_IMGF_APP_GAME`, set from the manifest's `kind = "game"`), a 32 KB stack; the `files` catcall reaches the SD card and reads from an offset; a game's own files may be 256 KB (others 16 KB); an app reads its own folder `/sd/purr/<app>/` without a permission; a permission prompt takes the screen back from a game and returns it after the answer (the manager also re-checks who has the screen every second, so a game whose pause timed out cannot keep it); speaker driver `i2s-amp` (MAX98357A, T-Deck and T-Deck Plus).
- **PC test** (`tools/doom/render.sh WAD`): the app's code on a fake PURR with a simulated clock: title, menus, E1M1, walking, firing, leaving and returning, saving, loading, the map, quitting; also with 4 MB of memory, with no game file and with a damaged one.
- **Open:** run it on the T-Deck (speed, the card's read times, sound level); music; the Store does not yet offer the game data (copy it to the card).

## Contacts converted to a v3 daemon (2026-11-27, 0.2.0; built, partly seen in the emulator)
`Apps/contacts/contacts.c` serves `people` (with a `filter` argument) and `person` and does `add`, `rename`, `fav`, `remove`, `message` (opens the conversation in Messages) and `addr_<service>` for Meshtastic, Reticulum, MeshCore and Echo (an empty text removes the address); its descriptions are `ui/default.toml` and `ui/ipod.toml` (the people list with a "New contact" row, a card with rows for Message, Favourite, Rename, the four addresses and Delete, and compose screens for a name or an address). The old drawing version is `Apps/contacts/legacy/contacts_v2.c`. **Seen in the emulator:** Contacts opens from Apps, its permission question appears, the list and "New contact" screen are painted, and a typed name reached the daemon (`app action add` answered "Added"). **Not seen:** the list showing the new person, the card (the emulator started crashing at boot repeatedly before those steps; it crashes now and then in the ESP32 I2C interrupt, and its guest reboots itself).
**Fixed on the way (shell):** (1) after an action the shell cleared its busy flag after calling Back, and Back refuses while busy, so a sent message or an added contact never went back; (2) every screen of an app is the same function, so the page history did not push one app screen on top of another and Back from a compose screen jumped out of the app: the history now keeps each app screen's name and arguments (`ap_save`/`ap_restore`; **this fix is built but not yet seen**); (3) up to 8 "links" rows (a card has 7). **Fixed in the app:** a service name was returned from a local variable (a real bug the compiler caught).
**Requirements block (built 2026-11-27; host-tested, not yet shown in the Store UI):** a manifest `[requires]` table (`screen = "none"|"optional"|"required"`, `min_w`, `min_h`, `ram_kb`, `psram_kb`, `input = ["touch","keys"]`) travels with `purrstrap dev publish --manifest Apps/<app>/manifest.toml` (`publish_apps.sh` passes it) into the index as `requires`; `purr_repo.c` parses it into `purr_repo_app_t` and `purr_repo_fits()` says whether a device (`purr_repo_device_t`: screen, touch/keys, RAM, PSRAM, SD) can run the app and why not. A daemon with a description is `optional` (headless or painted), a full-screen game is `required`. The index already lists **one entry per app** (chip `any`, no per-board copies), so that part needed no change. **The Store uses it (built 2026-11-28, kernel compiles, not run on a device):** `purr_store.c` builds a device profile (screen from LVGL, keypad, internal RAM, PSRAM, SD) and gives an item that does not fit the new state `PURR_STORE_UNFIT` with the reason in `perms` (the catcall struct did not grow, so the Store app already embedded still works and merely shows Install); `install_item` refuses an unfit app before downloading ("Doom needs a screen"); the Store app (`Apps/store/store.c`) shows the reason instead of the tier in the list and no Install button in the detail. The embedded Store blob (`purr_builtin_apps.c`) was regenerated 2026-11-29 (store 1.0.2, built with `purrstrap modules build`, then `gen_builtin_apps.py`): built-in apps carry no signature of their own, so no key was needed.

**Still to do from the list:** Files (a list app with actions that touch files), the Mini and Server Tools painting descriptions; the Doom port is last (owner).

## Maps (owner, 2026-12-22: "a low polygon 3d map", by Wi-Fi and SD card; built 2026-12-23, tested on the PC, NOT run on a device)
- **Data:** OpenStreetMap (ODbL, the app shows the credit). Google's maps may not be converted or kept, so they are not used. `tools/maps/maps.py build --bbox S W N E` makes tiles for the card; `maps.py serve` answers the device over Wi-Fi and makes each missing tile when first asked (through an Overpass server: it is told the rectangle, nothing else).
- **Tiles** (`Apps/maps/map_draw.h`): zoom 15 with buildings and their heights, zoom 12 for the far view; roads by class, water (including sea from the coastline), parks, rail, place and street names. About 17 KB a zoom-15 tile for lower Manhattan.
- **The app** (`Apps/maps`, `tools/maps/build.sh`, 24 KB): full screen, tilted 3D or straight down, pan, turn, zoom from 100 m to 6.5 km. Tiles come from `/sd/purr/maps/`, else from the server (asked once, "network"), and are kept on the card. The server address is typed with the game buttons.
- **What the OS gained:** the `net` catcall (`purr_cc_net_t`, `purr_catrt_net.c`); `files` version 2 with `write()`; an app may write its own card folder.
- **PC test:** `tools/maps/render.sh TILES` runs the app's code on a fake PURR with memory checkers, takes screenshots and draws 600 damaged tiles.
- **Find me (2026-12-23):** L reads the GPS (only then, behind the "location" permission, through the new `location` catcall), shows a dot with its direction when moving and keeps the view on it until the map is moved. Tested on the PC.
- **Open:** run on the T-Deck (drawing speed); search; the tile server is plain HTTP on the local network, so its tiles are not signed.

## Files converted to a v3 daemon (2026-11-27, 1.2.0; built, host-checked, NOT seen running)
`Apps/files/files.c` serves `places` (Home, and System files for an administrator), `dir` (a folder's entries, folders first then by name, up to 20 shown), `item` (one entry) and `text` (the first 16 lines of a file) and does `mkdir`, `rename`, `copy`, `paste`, `remove`. Screens (`ui/default.toml`, `ui/ipod.toml`): the places, a folder (rows, "New folder", "Paste here"), an entry (Open or View, Copy, Rename, Delete), a text viewer, a Delete confirmation, and typing screens. The old drawing version is `Apps/files/legacy/files_v2.c`.
- **New in the description language:** a **tap may be a field of the row** (`tap = "{go}"`: the app says where each row goes, "open:dir?..." for a folder and "open:item?..." for a file, so one row template serves both) and so may a link (`"Open|{open}"`); the compiler checks that the field exists. A detail screen's links can use the fields of its one record (the shell gives them the first record).
- **Limits:** a path is cut at 90 characters and a path with `&` in it cannot be opened (the arguments of a screen are `name=value&name=value`); 20 entries are shown per folder (no paging yet); deleting leaves you on the confirmation screen (Back twice).
- **Not seen:** the emulator crashed at boot in loops during the checks, so Files was built and its descriptions compiled and checked, but never seen on a screen. The Contacts run before it did complete in the emulator: Contacts, "New contact", back on Contacts (the history fix works), and a contact card.
- **The host test for descriptions** now uses its own sample (`test/host/uidesc_sample/`), not an app's files, so it no longer breaks when an app's description changes.
- **Files and the SD card (built 2026-12-24 to the approved sheet; checked with PC renders, not on a device):** the places are Home, SD card (free space, once the app has been granted `sd-card`, asked when the card is opened) and System files. The files catcall is version 3: `card()` says whether there is a card without asking for anything. The card's own folder is a screen titled "SD card". Settings, Hardware has the SD card block (name and size, free space, Eject, "Format card..." and its confirmation page, administrators only); an ejected card stays unmounted until it is used again or taken out, and a format makes every other caller see no card instead of waiting.
- **Description additions (2026-12-24):** `row_icon = "none"` makes a list without pictures or row rules; a link whose label starts with `+` is a button under the rows; a detail screen leaves out a field that a link names as its whole target (the app's own wiring); a tap or link that is one whole field is used as the app composed it, and in any other the values have `&` removed. A system without these shows the rows and links as before.

## Every app provides elements, the shell paints them: the UI overhaul (owner, 2026-12-13; DESIGN ONLY, nothing built)
**The ask:** all apps, Settings included, describe their screens as UI elements and the running shell draws them in its own look (iPod today, Type, Froyo, e-paper later), so no screen looks foreign. Seen in the VM the same day: the Wi-Fi row opens Settings on the Network page, but the sheet keeps the W10M chrome (its own title and back arrow under the iPod strip that still says "PURR OS", Montserrat titles, small-caps group labels, a blue button) and has no Wi-Fi on/off switch at all.

**What exists:** the v1 description (`purr_uidesc.h`, compiled by `purrstrap/lib/uidesc.py`): screens of kind list, detail, compose, chat; rows from an app view; taps `open:` / `action:`; links. It already adapts (Messages, Contacts, Files in the iPod look). What it lacks is the form half: a switch, a choice, a slider, a text field among other rows, a button, a progress bar, sections, a status line. That is exactly what Settings, the Store, the Developer Portal and the wizards are made of, and why they are separate LVGL code (`purr_w10m_settings.c` 2,554 lines, `purr_w10m_widgets.c`) instead of descriptions.

**Design (to be approved with mock-ups first):**
1. **Description v2**, reader accepts v1 and v2: a new screen kind `form` whose body is an ordered list of **elements**: `section` (title), `info` (label, value), `link` (label, value, open:/action:), `toggle` (label, bound key), `choice` (label, bound key, options), `slider` (label, key, min, max, step), `field` (label, key, secret flag, max length), `button` (label, action, style normal/primary/danger), `progress` (key), `status` (a line the app updates), `list` (rows from a view, as today). An element's value is a **binding**: a key served by the app (`get`/`set` on its view) or by the system (the existing settings keys such as `theme.look`, `net.wifi.enabled`). Templates (`{field}`) stay.
2. **The shell owns the look.** Each shell maps each element to its own widget: the iPod shell to grouped rows (switch at the right, a choice opens a pick page, a slider is a row with a bar, a field opens the text page), the W10M shell to its current widgets, Froyo to its list rows, the e-paper shell to plain rows. Motion (page slide, row glide) comes from the shell, never from the app.
3. **Settings becomes descriptions plus providers.** Each page is a `form` screen; the providers (Wi-Fi scan and connect, accounts, time, security, updates) stay native C behind the `settings` catcall and a bound-key table, so the logic is not rewritten, only the drawing. `purr_w10m_settings.c` shrinks to providers; the iPod build stops carrying the W10M sheet code (flash saving is a guess, to be measured: the T-Deck kernel slot is at 97.3 %).
4. **The old imperative `ui` catcall** (`win_title`, `button`, `row`, ...) stays for sideloaded v1 apps and is mapped onto the same elements where it can; new apps use descriptions only.
5. **Order:** (a) mock-ups of three pages (Network, Settings main, a toggle page) in the iPod look at 320 x 240; (b) v2 format, compiler, reader, `test_uidesc` host tests; (c) the iPod shell paints `form`; (d) pilot: the Network page (Wi-Fi switch, Scan, list of networks, password field); (e) the rest of Settings; (f) Store and Developer Portal; (g) wizards (OOBE, setup); (h) the sideloaded apps (Notes, Calculator, Clock, Terminal, Music, Images) converted one by one; (i) the same for the other shells (Type, Froyo, Click Wheel, e-paper), each its own file.
6. **Rules kept:** shells never merged (each maps the elements in its own files); locked devices never weakened (the element bindings go through the same permission checks as the catcalls today); apps stay freestanding modules.

**Apps that draw their own screens (owner, 2026-12-13): three tiers, one app may use all of them.**
- **Tier 1, elements (above):** the shell paints. For settings-like and list-like screens.
- **Tier 2, a canvas region inside a shell screen (new, to design):** a `canvas` element (also usable as a whole `canvas` screen) gives the app a rectangle of the display (RGB565, or 1-bit on e-paper) while the shell keeps the title strip, the back corner, the lock and the motion. For a clock face, a chart, a drawing pad, a puzzle board, a game in a window. The app asks `surface(w, h)` for the size the screen gives it, draws, then `present(rect)` (the same shape as the `game` catcall v2, so one drawing path serves both); input arrives as events (touch down/move/up in canvas coordinates, keys, trackball); the shell caps the frame rate and stops delivering while the screen is off or the app is not in front. A form can sit above and below the canvas (a score line, buttons).
- **Tier 3, the full surface (built: `game` catcall v2, `purr_surface.c`):** the app owns the whole panel (Doom, emulators); holding the menu key returns to the OS. Unchanged.
- **Staying compatible with the look:** an app that draws itself must still match, so a `theme` catcall (read-only) gives it the tokens the shell uses: accent, ink, paper, line and dim colours, the row and text sizes, and the font handles for text it draws through a `text(x, y, str, size, colour)` call (the shell's own bitmap fonts; an app need not carry a font). A shell without a token gives a sane default. Permissions as for the other catcalls; a locked device is never weakened.
- **E-paper:** a canvas is 1-bit with an update-rate hint (`slow` for a board that changes on a tap, `fast` for the 30 fps driver); the shell decides when to refresh.
- **Order:** the canvas comes after the `form` pilot: (1) `canvas` element, `surface/present` and input events in the iPod shell, with the existing `surfdemo` as the first user; (2) the `theme` catcall; (3) a small app that uses both a form and a canvas (a clock, or a calculator with a drawn display); (4) the other shells.

**Decided (owner, 2026-12-13): this is 1.2.** The 1.2 images built on 2026-12-13 (and the T-Deck full flash of that day) are therefore not final: the overhaul changes the kernel. The small fixes already built (battery, page slide, row glide, press tint, empty-list text) ride along. **Risk to watch:** the T-Deck Plus kernel slot has about 2.7 % room (2,168,224 of 2,228,224 bytes); the overhaul must pay for itself in flash (the W10M settings sheet code leaves the iPod build) or the loader and KittenOS images (98.1 % and 89.3 %) are squeezed too; measure the saving on the pilot page before converting the rest. The Waveshare, Heltec and the other shells are unaffected until their own files are written. Next: mock-ups, then the format.

**Step (b) built (2026-12-14, mock-ups approved with iOS 6 style switches):** description version 2. `purrstrap/lib/uidesc.py`: screen kind `form` with `[[screen.<id>.element]]` tables (types section, info, link, toggle, choice, slider, field, button, progress, status, list), bound keys declared as `[key.<name>]` in views.toml (a key starting `sys.` is served by the system and not declared), every mistake named; a description without a form screen is still written as version 1, byte for byte. `purr_uidesc.h/.c`: reader accepts v1 and v2 (header 24, record 34, 16 byte element records, bounds-checked), `purr_uid_elem`, `purr_uid_piece(s)` for `a|b|c` lists. Tests: `test_uidesc` (64 checks, v1 and v2 fixtures from `uidesc_sample` and `uidesc_form`) and `purrstrap/tests/test_uidesc.py` (19). Not built into the firmware yet. Next: (c) the iPod shell paints `form`.

## UI rewrite: audit (owner, 2026-12-14: "re-do the full UI stack", one new core, iPod shell first; DESIGN ONLY)
**Ask:** the UI grew by fixes on top of fixes and is now a tangle. Decided so far: one new core, the iPod shell is the first (and for 1.2 the only) shell ported; process is audit, design, build. Open: what may be replaced (talked through with the owner).

**What the stack is today (numbers from `wc`/`git log`, 2026-12-14):**
- About 31,000 lines of UI code in `PurrOS/main/` (shells, shared sheets, ui catcall, Store, OOBE, hw setup). `purr_ipod.c` alone is 3,960 lines with 41 file-scope state variables and 371 statics; it was touched by 23 commits (58 across it, the W10M settings and `purr_lvgl.c` since October).
- Three ways to put a screen up, each with its own look code: (1) description-driven screens (`purr_uidesc`, only Messages/Contacts/Files use it); (2) the imperative `ui` catcall (`purr_catrt_ui.c`, 1,184 lines) for sideloaded apps; (3) built-in W10M sheets (`purr_w10m_settings.c` 2,554 lines, `purr_w10m_widgets.c`, the Store 1,888, the Developer Portal 794, OOBE 1,198, hw setup 903). The iPod shell reaches into (3) through `purr_theme_wheel_look()` (44 call sites), so one screen can carry two looks (seen on the Wi-Fi page).
- Shells are not clean plug-ins: the Android shell is built in as the fallback, other shells are loadable modules, and the "skin" switch (`purr_theme_set_skin`) is a global the shared screens read. Shared code (Settings, portal, task manager, prompts) is wrapped by `purr_shell.c` with `_droid` renamed copies.
- The look (colours, row heights, motion) is hard-coded inside `purr_ipod.c`, not a theme the other layers can read.

**Why it tangled (cause, not blame):** the look lives in the shell file, the content lives in screens that predate the shell, and each new need (the iPod look, the click wheel, Acorn style, the form pages) was added as one more branch in an existing file instead of a layer.

**Proposed layers for the new core (to be approved):** (1) *theme*: tokens only (colours, metrics, fonts, motion), no widgets; (2) *toolkit*: a handful of widgets (row, switch, slider, field, button, header, page stack with slide and glide) written once against the theme, no app knowledge; (3) *screens*: the description v2 reader maps elements onto the toolkit, native providers bind keys; (4) *compat*: the old imperative `ui` catcall mapped onto the same toolkit; (5) *shell*: only the home, lock, status strip and navigation, nothing about content. One paint path, one state owner per layer, no file over about 1,000 lines.

**Decided (owner, 2026-12-14):** all apps move onto the new core, and so do the Store, the Developer Portal and the OOBE (first-run setup). Then stop building and plan. A full-scale audit of the OS was asked for; so far run: host tests (all pass), purrstrap tests (215 pass), sdk tests (run, output not read to the end). Findings so far: the repo tracks about 3 million lines of old trees (`archive/` 1.4 GB on disk, `PURR-OS-0.11/` 315 MB, `.git` 565 MB) next to about 130,000 lines of live PurrOS code; `PurrOS/main` is 72,600 lines of C, the biggest files are `commands.c` 7,304, `purr_ipod.c` 3,960, `purr_w10m.c` 2,616, `purr_w10m_settings.c` 2,554, `purr_store.c` 1,888; 144 `CONFIG_PURR` conditionals in `main`; one TODO in the whole C tree. Rest of the audit (flash slots, dead code, docs against code, security surface) is not done.

**Decided (owner, 2026-12-14, later): 1.2 ships WITH the overhaul, not at the 2026-12-13 checkpoint.** The old `archive/` and `PURR-OS-0.11/` trees stay in the repo. The owner also wants the core OS restructured ("we built it, we got the foundation, now refine everything, then continue building upwards"); that plan is in plan1.md, section "1.2 restructure". The two run as one release: the UI rewrite sits on the restructured core. Order of work and the approval gates are in plan1.md.

**Design pointer (2026-12-14):** the UI core sits inside the 1.2 restructure; layers, the element additions for the Store, Developer Portal and OOBE (wizard, text, qr/image, badge, confirm, progress with cancel) and the key registry are in plan1.md, "1.2 design" D2 and D5.



## Internal RAM audit (2026-12-19, T-Deck Plus build; measured from the link map, nothing changed yet)
Pool: about 334 KB shared D/IRAM; static use 229 KB (IRAM code 56 KB + 16 KB static IRAM, `.data` 22.5 KB, `.bss` 150 KB); 113 KB left at link time; about 57 to 61 KB free after boot on the test build; the owner's Details page showed stacks 80 KB with 34 KB never used.
**Static internal RAM by object (data+bss, bytes):** `main` as a whole 125,799 (plus 53 KB already in PSRAM). Biggest: `purr_store.c` 27,976 (function-local static buffers: four of 4,300, one of 3,008, ...), `purr_catrt_msg.c` 9,096 (`s_svc` 8,880), `commands.c` 8,940, `purr_ui_settings.c` 8,644, `purr_rdview` 8,192, `purr_px_esp.c` 6,352 (`s_rq` 6,240: the proximity queue, unused on a board with no link driver), `purr_catrt.c` 6,016, `purr_hwsetup.c` 5,368, `purr_ui_appscreen.c` 5,160, `purr_trust_os.c` 5,160 (a 4 KB buffer), `epd1in54.c` 5,016 (an e-paper driver state on a TFT board), `purr_catrt_devices.c` 4,940, `purr_catrt_storage.c` 4,480, `purr_ui_devportal.c` 4,168, `purr_drvcmds.c` 4,100. About 90 KB of the 126 KB sits in the top fifteen.
**Candidates:** move buffers that are not used by an interrupt, a DMA transfer or code that runs while flash is written to PSRAM (`EXT_RAM_BSS_ATTR`, already used in nine places); compile out the e-paper and proximity statics on boards that have neither. First slice: `purr_store.c` (28 KB), `purr_px_esp.c` (6 KB), `epd1in54.c` (5 KB) = about 39 KB, each checked for who touches the buffer. Stacks: five tasks have 12 KB stacks (`drv-back`, `drv-late`, `net-bind`, `dev-job`, the UI task); the UI task stays (3 to 5.5 KB spare, corruption history).

### First RAM slice done (2026-12-19, scratch builds; not yet run on a device)
The Store's five function-local buffers (`purr_store.c`) and the proximity request queue (`purr_px_esp.c`) are `EXT_RAM_BSS_ATTR` (bulk memory: PSRAM where the board has it, internal where it has none); the e-paper frame buffer (`epd1in54.c`, 5,016 bytes) is allocated at probe, so a board with no e-paper panel never holds it. Static D/IRAM after the slice: T-Deck Plus 195,463 (was 228,727, 33 KB freed; 146,297 left at link time), Waveshare 202,191, Heltec V3 201,807 (was 206,767; the Store buffers stay in fast RAM there until the 1.3 streaming work). `tools/ram_budget.py` reads a build's link map and checks `spec/ram_budget.toml` (a per-object limit and a per-board ceiling): all three boards pass. The `mic` permission and the permission policy are in `purr_perm` (host tests 100+ checks, whole suite passes).
