# purrlink: your computer as a PURR device

`purrlink.py` lets a Linux (or other POSIX) computer join the PURR proximity link and use a device over the network:
its screen in a browser, as a mirror or as a second screen, its command line, and the setup of a new node.

It runs the same link and display C code the devices run, built into a small library the first time
(needs `gcc` and Python 3, nothing else). The computer and the device must be on the same network.

## Quick start

On the device, turn on what you want to use:

| To use | On the device |
|---|---|
| the screen (`screen`) | Settings, Connectivity, **Show this screen on a PURR OS Mini** (or `settings set remote.display on`) |
| the command line (`shell` over the network, `node` over the link) | `settings set remote.shell on` (and pair first) |
| pairing (`pair`) | Settings, Connectivity, **Pair a new device** (it asks only while accepting). E-paper board: **Pair** on its home, BOOT to open. A node: `pair 120` in its shell, then PRG to say yes |

Then, on the computer:

```
python3 tools/purrlink/purrlink.py nearby              # what is on the network
python3 tools/purrlink/purrlink.py pair "PURR ab12"    # six digits show on both screens: check they match
python3 tools/purrlink/purrlink.py screen "PURR ab12"  # prints a link to open in your browser
```

## Commands

| Command | What it does |
|---|---|
| `nearby [--seconds N]` | Devices heard on the network, over the link or serving their screen |
| `paired`, `forget NAME` | The paired devices; drop one |
| `pair NAME [--yes]` | Pair with a device; `--yes` skips the question (for tests only) |
| `wait [--seconds N]` | Wait for a device to ask to pair (you start it on the device) |
| `screen NAME\|IP` | The device's screen in your browser, with touch and keys |
| `screen ... --extend [--size 480x320]` | A second screen (clock and notifications) instead of a mirror |
| `screen ... --gpu` | The same second screen, sent as a description and drawn here: far less data than pixels |
| `screen ... --shot a.png [--tap X,Y]` | Save one picture and exit; `--tap` presses there first (repeatable) |
| `shell NAME\|IP [--user NAME]` | The device's command line (asks for the account password) |
| `admin NAME [--user NAME] [--size WxH]` | Sign in as the device's administrator. Whoever is at the device is warned for 30 seconds (only one of its administrators can cancel), then gets signed out; you get a desktop with a terminal, files and Meshtastic admin in your browser. Ending it restarts the device. A device accepts this only if remote sign-in is on (Settings, Security), and it is off by default; first-boot setup does not offer it yet, so no device accepts it today |
| `setup NAME` | Set up a new node that asks for it: name, account, Wi-Fi |
| `wifi NAME SSID` | Hand a Wi-Fi network to a paired device |
| `send NAME FILE.cat` | Hand a signed app to a paired device (first: Settings, Connectivity, **Receive an app** there). The device checks the signature itself, refuses unsigned packages, and asks before installing |
| `receive [--out DIR]` | Take an app a paired device sends (there: Settings, Connectivity, **Send an app**) and save its package in DIR (the current folder). Nothing is installed or run; an existing file is not overwritten. |
| `update NAME KERNEL.cat LOADER.cat [--user NAME]` | Give a node (the Heltec V3) a new system over the link. The two files are one `purros.bin`, packaged as `kernel` and as `loader` and each signed with the boot key. The node tries it and keeps it only when an administrator signs in again, which this command does by itself; otherwise it goes back (plan9.md, **Node updates**) |
| `node NAME [--user NAME]` | A paired device's command line over the encrypted link. A node: sign in as one of its administrators. A device with a screen: first `settings set remote.shell on` there; unlocked, the account signed in there |

Options before the command: `--peer IP[:PORT]` also looks at an address a broadcast cannot reach (another
subnet, the emulator), `--only-peers` announces only to those, `--link-port N` picks the UDP port (0: any),
`--state DIR` picks where the key and paired devices are kept.

## Security

- Pairing compares six digits on both ends, like Bluetooth. Say no if they differ.
- A device serves its screen only to paired computers, over the encrypted stream, so pair first. `--plain` is
  for testing: only a device in the emulator with nothing paired accepts it.
- The computer's key is kept in `~/.config/purrlink` (folder mode 0700, key file 0600). Delete the folder to
  forget everything.
- The browser viewer listens on `127.0.0.1` only, needs the random token in the link it prints (a new one
  each run), checks the Host header and sends a strict content policy.

## Ports

| Port | Use |
|---|---|
| UDP 47804 | the link (beacons, pairing, messages) |
| TCP 47803 | the screen and command line stream |
| UDP 47802 | finding devices that serve their screen |
| TCP 8787 | the browser viewer, on this computer only (`screen --port`) |

## Emulator

The emulator has no radio, so it is reached through forwarded ports. Start it with

```
PURR_QEMU_USER_OPTS=",hostfwd=tcp:127.0.0.1:47813-10.0.2.15:47803,hostfwd=udp:127.0.0.1:47814-10.0.2.15:47804"
```

then use `--peer 127.0.0.1:47814 --only-peers` for the link and `screen 127.0.0.1:47813` for the screen.

## Tests

`python3 tools/purrlink/test_purrlink.py` pairs two copies of the library on this computer and checks pairing,
sessions, Wi-Fi sharing, reconnecting and forgetting.
