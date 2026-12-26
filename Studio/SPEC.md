# PURR Studio: the host helper and its protocol (version 1)

The plan and the reasons are in plan5.md ("PURR Studio on an emulated device"). Built: the host side (tools/studio/) and the Studio app in the OS (PurrOS/main/studio/).

## The machine (`purrstrap studio vm`)

    purrstrap studio vm                 runs the Studio's machine with its helper; builds it first if there is none
    purrstrap studio vm --build         builds the system again; the machine keeps its account, files and pairing
    purrstrap studio vm --fresh         a new machine
    purrstrap studio vm --test-keys     a separate test machine: throwaway keys, a ready account, nothing real used

Run it from an ESP-IDF shell when it has to build. A build (tools/studio/studio_vm.py) makes the drivers (signed with the developer key), the system (signed with the
boot key) and the bootloader, and on a new machine the trust block too; setup then runs on the first start. It asks for the two passphrases (or takes
PURRSTRAP_KEY_PASSWORD), checks the keys against the source's trust list before asking, hands a passphrase only to the program that signs and keeps none.

The machine is `~/.local/share/purr-studio/real/flash.bin` (a test machine: under `test/`); what a build makes is under `~/.cache/purr-studio/`. While the window is
open the helper runs in the same program and, until the Studio is paired, offers pairing in that terminal. If a helper already runs on port 47810, only the window opens.

The emulator is the ESP32-Emulator folder (`--emulator`, `PURR_EMULATOR`, else ~/Projects/ESP32-Emulator), built with `cargo build --release`; its board file is
tools/studio/purr-studio.toml. The link driver is built as out/link/proximity-studio.cat, which only a Studio system carries, so another board's driver there is left
alone. A test machine is built from a copy of the source whose trust list holds its throwaway keys: the repository is not changed, and its passphrase,
`throwaway-studio-test`, opens nothing else.

**The machine is hardened.** Its trust block enforces signatures and locks the device (`DEV_LOCKED`): developer mode is ignored, a failed or unsigned image does not
start, app permissions last one session and the auditor acts on its own. The built-in modules (signed with the developer key) load. The system is built with stack canaries, heap canaries, a watchpoint at the end of each task's
stack, internal RAM either writable or executable, and no debugger stub from the serial console (PurrOS/sdkconfig.board.studio). The real machine is started without
`PURR_QEMU_USER_OPTS` and `ESP32_QEMU_ARGS` from the shell, either of which could open a port into it. A test machine has the same system build but is a developer's
machine, not locked: it is in developer mode so that it signs itself in (the system refuses that otherwise), and it takes those two settings, for tools. The built-in
modules are signed with the real developer key, which a test machine does not trust, so developer mode is also what lets them load there. The lock is in the trust block,
so it reaches a machine when the machine is made: `--fresh` for an older one.

## Who connects to whom

The Studio device dials the computer it runs on: under QEMU's user network that is `10.0.2.2`, which arrives at the computer's `127.0.0.1`. The helper listens there only,
port **47810**: UDP for pairing (the PURR link), TCP for the session. Nothing needs forwarding into the virtual machine.

    purrstrap studio pair       once: shows six digits, to compare with the Studio's
    purrstrap studio serve      answers the paired Studio until stopped
    purrstrap studio devices | forget --name NAME

`serve` takes `--dir` (the dev server folder publishing goes to, default rel/devrepo) and `--keys` (default signing_keys/new, else signing_keys).

The emulator's network does not carry broadcasts both ways, so the Studio board's system also sends the link's beacons to the gateway's port 47810
(PurrOS/components/kernel/src/purr_link_bus.c).

## The session

A secure stream as the remote display's (RemoteDisplay/SPEC.md): `PRS1`, the link's HELLO1 (152 bytes), the reply (144 bytes), then records of `u16 length` + sealed bytes.
A sealed message is `u8 type, u8 flags, u16 seq, u32 length, payload`; the payload is one JSON object. Flag 1 (MORE) means the object goes on in the next record (3000
bytes of it per record). At most 16 KB from the Studio and 256 KB from the helper.

| type | from | object |
| --- | --- | --- |
| 1 HELLO | Studio | `{"proto": 1}`, the first message |
| 2 WELCOME | helper | `{"proto": 1, "host": "linux", "name": "the computer's name"}` |
| 3 REQUEST | Studio | `{"id": n, "action": "...", "args": {...}}` |
| 4 REPLY | helper | `{"id": n, "ok": true, "data": {...}}` or `{"id": n, "ok": false, "error": "why"}` |
| 5 OUTPUT | helper | `{"job": j, "lines": [...], "skipped": k}`: the running job's output; `skipped` lines were lost (only the newest 2000 are kept) |
| 6 DONE | helper | `{"job": j, "title", "state": "done", "failed" or "cancelled", "rc", "tail": [], "artifact": {...}}` |
| 7 PING, 8 PONG | either | the Studio pings every 20 s; after 90 s of silence the helper hangs up |

One Studio at a time: a new session replaces the old one. A job goes on if the session drops; `status` then shows it with its last lines.

## Actions

| action | arguments (`[]` optional) | what runs |
| --- | --- | --- |
| `status` | | branch and commit, boards, apps, key names with ids and roles, the keys folder's name, built files, the current job |
| `source.pull` | | `git pull --ff-only` |
| `system.build` | `board`, [`part`], [`profile`], [`flavor`], [`version`], [`key`, `password`] | one part of a system (below); gives a `system` file |
| `app.build` | `app`, [`board`] | the app's `tools/<app>/build.sh`, else `uidesc build` (if it has a ui folder) and `modules build`; gives an `app` file |
| `app.sign` | `artifact`, `key`, `password` | `purrstrap keys sign`; gives a signed `app` file |
| `app.publish` | `artifact` | `purrstrap dev publish` to the dev server folder |
| `system.publish` | `artifact`, `version`, [`key`, `password`] | `purrstrap dev ota`: signs what was not signed as it was built, and publishes to the dev server folder |
| `job.cancel` | `job` | stops the job and what it started |

A job's REPLY is `{"job": j, "title": "..."}`; one job runs at a time ("busy" otherwise). Jobs run at low priority and leave one processor core free.

### The parts of a system

| `part` | what is built | signed with | published as |
| --- | --- | --- | --- |
| `kernel` | what the board's kernel carries (T-Deck: the pairing and radio drivers and Meshtastic; Heltec and Waveshare: the pairing driver), into out/link/, then `coreos build` (full) | developer key (carried), boot key (kernel) | the kernel |
| `loader` | Broken Kitty: `coreos build` (minimal) | boot key | the loader |
| `kittenos` | `coreos build` (recovery) | boot key | KittenOS |
| `drivers` | the `drivers` partition (tools/release/make_drivers_partition.py; the Waveshare's one driver as its image script builds it) and the system modules | developer key, as built | the drivers, with the modules |
| `bootmenu` | `bootpkg build`, on the boards that have a boot menu; it keeps its own version | boot key | the boot package |
| `bootloader` | the ESP-IDF bootloader, in bootloader/build_<board> | not signed here | never: over-the-air bootloader update is off, flash it over USB |

The Heltec has no `loader`, `kittenos` or `bootmenu`: its image carries none of them. Only `kernel` and `drivers` take a `key` at build time, and it must be a developer key; `kernel`, `loader`, `kittenos` and `bootmenu` take the boot key when they are
published. A `system.build` without `part` builds the firmware image of `profile` alone.

A built file is known by its number (`artifact`), with its name, board, size, SHA-256 and the commit it was built from. **The Studio never sends or receives a path:**
output lines too have this computer's folder names cut out (the repository, dev server, keys and output folders, the home folder).

## The app (PurrOS/main/studio/, in the Studio board's system only)

`purr_studio_wire` frames the messages, `purr_studio_app` is the logic (tested on a PC against the real helper), `purr_studio` keeps the connection and pairs,
`purr_ui_studio` draws the screens of the approved mock-up (2026-12-25): home, System image, Apps, the passphrase question, Building and Done; the Boot menu and
Bootloader rows and the second passphrase question came after it. It is in the app drawer for an administrator and opens by itself after sign-in. Passphrases are
asked before every build, naming the key file: the developer key's first when the parts need both. Each is wiped from the field, and from memory once the last request
that needs it is sent or the job ends; an open question closes when the screen locks.

**The Studio runs only its own apps.** Nothing is installed on it from anywhere (every install goes through `purr_appmgr_add`, which refuses), unsigned apps are
never allowed, and it has no Store.

## Security

- Listens on this computer only. Pairing happens only while `studio pair` is waiting, or `studio vm` has its window open and the Studio is not yet paired, with the six
  digits confirmed on both sides; the helper's list of paired devices is
  its own (`~/.config/purr-studio`), not purrlink's.
- Only the actions above exist. Every name is checked against the helper's own lists, and programs get argument lists, never a shell command line.
- Keys stay in the keys folder. The Studio learns names, ids and roles. The boot key signs systems and nothing else; only a key the built system trusts is used.
- A passphrase crosses the sealed link, is put in the environment of the one signing program, and is not printed, logged or kept. Output lines are scrubbed of it.
- The virtual machine can reach anything listening on this computer's 127.0.0.1, as any local program can. The Studio device runs first-party code only.
- `source.pull` trusts the repository's configured remote: commits are not signature-checked. Signing is where you decide what you trust.

## Not here yet

Publishing to the public channels (that is a commit and a push, which stay yours), updating the Studio itself (there is no studio channel yet), publishing the
bootloader (over-the-air bootloader update is off), installing on a device over its developer session (step 4), and macOS and Windows (step 5). Publishing an app lists it in the Store; the system apps a fresh install gets are still added with `purrstrap dev recovery`.

## Tests

`python3 tools/studio/test_studio.py`: a stand-in Studio pairs over loopback and drives the helper with keys made for the test (the app build needs the Xtensa compiler).
`python3 tools/studio/test_studio_client.py`: the Studio app's logic, built for the PC, against the real helper and publishing, with made-up build outputs.
`python3 tools/studio/test_studio_vm.py`: the machine's image (a rebuild keeps the account and the trust block), the key check and the test copy of the source.
