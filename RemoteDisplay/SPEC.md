# Remote display spec (draft 0.1, owner decision 2026-11-25)

A small board with a screen and no memory to spare (the CYD 2.4C, later the Heltec V3) boots a tiny image and behaves as the **screen and the touch panel of a PURR host**: a
T-Deck Plus or any stronger ESP32-S3 running PURR OS. The host draws; the client shows what it is sent and reports what is touched. Nothing of the UI runs on the client.

This is "option A" of the design talk: **pixels, not widgets**. The host sends the rectangles of its own screen that changed; the client writes them straight to its panel. It works
with any shell (Froyo, the Type shell, the Click Wheel) and needs no LVGL, no assets and no framebuffer on the client. A cache of static bitmaps and a copy-region command
(section 5) are in the protocol from the start so the traffic can be cut later without a new version.

## 1. Roles and what each needs

| | Host | Client |
|---|---|---|
| Chip | ESP32-S3 with PSRAM (T-Deck Plus first) | ESP32 (CYD 2.4C: 4 MB flash, no PSRAM), later an S3 with no PSRAM (Heltec V3) |
| Runs | a PURR shell and apps; the **remote display service** | the **client image**: boot, Wi-Fi, the link, the panel and touch drivers, the decoder, the crypto |
| Memory it must find | a copy of each changed rectangle (from LVGL's flush), a compress buffer | a receive buffer and a decode chunk of about 16 KB each; no framebuffer (the panel has its own) |
| Never | | LVGL, a file system, BLE (one radio: BLE and Wi-Fi together cost RAM and throughput) |

The first client has the **same resolution as the T-Deck's panel (320 x 240)**, so mirroring is 1:1 and a touch at (x, y) is a touch at (x, y) on the host. A client of another size gets a
host-side scale or its own layout; that is a later decision (Heltec's 128 x 64 monochrome panel cannot mirror a 320 x 240 shell).

## 2. Finding each other (two modes)

The host must stay connected to the user's Wi-Fi while it serves a client, so the default asks nothing of the host's radio.

**Mode 1, same network (default).** The client joins the same Wi-Fi as the host (its credentials are set once, over the pairing link or by the user). It finds the host with a UDP
broadcast probe on **port 47802** (the same pattern as `purr_lan_discover.c`, port 47800, which finds the dev server). The host answers with an ANNOUNCE (section 3.1). The session is TCP, **port 47803**.
Nothing extra runs on the host's radio.

**Mode 2, no shared network.** The host switches on its own access point named `PURR-RD-<id>` (the last four hex digits of its device id) and the client joins it. The S3 can run its client and access
point at once, but **both must use the same channel**: when the host is also connected to a router the access point takes the router's channel (the client just follows) and the radio's air
time is shared. With no router the access point runs alone. This mode is the one with a cost (some tens of KB of internal RAM and power; not measured): it runs only while a client is paired and asking for it.

**Proximity.** In Mode 2 the client scans for `PURR-RD-*` and joins the strongest one that it is paired with (or, unpaired, the strongest above a signal threshold). In Mode 1 the host and the
client can also announce themselves with ESP-NOW broadcasts, which work while the host is connected to a router and carry the received signal strength; the first version may use the LAN probe alone.
"Closest" is a hint: only a host the client is paired with is ever connected to without the user's say.

## 3. The session

Everything after discovery is one TCP connection (port 47803) of **messages**, each with an 8-byte header, all numbers little-endian.

```
u8  type
u8  flags      (0 for now; bit 0 = the payload is encrypted, section 4)
u16 seq        (a counter per direction, for the encryption nonce and for debugging)
u32 len        (payload bytes, at most 65536; a larger value ends the session)
```

### 3.1 Discovery (UDP 47802)

PROBE (client to broadcast): the 4 bytes `PRD1`, the client's device id (8 bytes). ANNOUNCE (host to the sender): `PRD1`, `u8` kind 1, `u16` tcp port, `u8` flags (bit 0: accepting
new pairings now), the host's device id (8 bytes) and a name (up to 24 bytes, NUL padded). A host that is not paired with the sender and is not accepting pairings stays silent.

### 3.2 Messages

| Type | Name | From | Payload |
|---|---|---|---|
| 0x01 | HELLO | client | `u8` major, `u8` minor, `u16` width, `u16` height, `u8` pixel formats (bit 0 RGB565, bit 1 MONO1), `u8` codecs (bit 0 RAW, bit 1 RLE16, bit 2 LZ4), `u16` caps (bit 0 FILL, bit 1 COPY, bit 2 CACHE, bit 3 touch, bit 4 keys), `u16` max pixels per rectangle, `u16` receive buffer bytes, 16-byte board name, 64-byte public key (P-256, x then y), then, when it asks for something other than a mirror, `u8` mode (1 extend, section 7b) |
| 0x02 | WELCOME | host | `u8` major, `u8` minor, `u8` chosen pixel format, `u8` codecs the host will use, `u16` width, `u16` height, `u16` max pixels per rectangle, `u8` frames the client may leave un-acknowledged (window), `u8` mode the host accepted (0 mirror, 1 extend; a host without modes sends 0), `u32` session id |
| 0x03 | PAIR | both | section 4.1 |
| 0x04 | AUTH | both | section 4.2 |
| 0x10 | RECT | host | `u16` x, y, w, h; `u8` codec (0 RAW, 1 RLE16, 2 LZ4); `u8` pixel format; then the data. RAW is w x h x 2 bytes (RGB565, little-endian), or MONO1: rows of ceil(w/8) bytes, most significant bit first |
| 0x11 | COPY | host | `u16` source x, y, width, height, destination x, y: move a region already on the panel (a scrolled list); the client needs no memory for it if the panel can read back, otherwise it refuses COPY in its caps |
| 0x12 | PRESENT | host | `u32` frame id: everything since the last PRESENT is one frame; the client may now show it |
| 0x13 | FILL | host | `u16` x, y, w, h, `u16` colour: a flat area (the commonest thing in a UI, and a few bytes) |
| 0x20 | INPUT | client | `u8` kind (0 touch down, 1 touch move, 2 touch up, 3 key down, 4 key up), `u8` touch id, `u16` x (or the key code), `u16` y. Keys are ASCII (8 backspace, 9 tab, 13 enter, 27 escape, 127 delete, printable characters) and 0x101 up, 0x102 down, 0x103 left, 0x104 right, 0x105 home; the host drops others, and drops all keys while it is locked |
| 0x21 | ACK | client | `u32` frame id: this frame has been drawn |
| 0x30 | PING | both | `u32` token |
| 0x31 | PONG | both | the same token |
| 0x3F | BYE | both | `u8` reason |
| 0x7F | ERROR | both | `u8` code, then text |
| 0x40 | CACHE_STORE | host | reserved (section 5) |
| 0x41 | CACHE_BLIT | host | reserved (section 5) |

**Flow control.** The host never has more than `window` frames un-acknowledged. A frame is the rectangles between two PRESENTs; the client draws each rectangle as it arrives and ACKs at PRESENT.
**The host splits every rectangle into pieces of at most `max pixels` before it compresses them**, so the client's decode chunk is the size it said. A client that is slow just ACKs late.
**Damage.** The host collects what LVGL redrew (its flush areas), merges rectangles that overlap or are close (a bounded set: when there are too many, the two that cost least to join are joined),
compresses each piece with the codec that comes out smallest (RAW if nothing helps), sends FILL for a flat area, and PRESENTs.
**Codecs.** RAW; RLE16 (a control byte: high bit set = a run of `n+1` copies of the next 2-byte pixel, clear = `n+1` literal pixels follow); LZ4 (the standard LZ4 block format, on the pixel bytes).
The decoder is told the exact pixel count it must produce, and refuses anything that overruns it.

## 4. Security

A paired display sees everything the host's screen shows and can touch it, so it is held to the host's own standard.

1. **First pairing (the client has no key for this host).** HELLO carries the client's public key. The host asks its user ("Allow *name* to use this screen?", on the host's own screen) and, if the user
   agrees, both sides run an ephemeral ECDH (P-256) and each shows the same **six digits** (a hash of both public keys and both nonces). The user compares them: this is what stops a third device from sitting between the two.
   The host then stores the client's public key and the client stores the host's. Pairing is only accepted while the host's user has asked for it (Settings, "Add a display", or a held key).
2. **Later sessions.** AUTH is a challenge and response signed with the stored keys (ECDSA P-256) over the transcript of the exchange, and a fresh ECDH gives the session key. A client the host does not know is refused with no
   screen data.
3. **Encryption.** After AUTH every message from the next one on has its payload encrypted and authenticated (AES-128-GCM; the nonce is the direction and `seq`). A message that fails the check ends the session. The header is not secret.
4. **Input.** A client can send touches and keys, nothing else: no commands, no files. While the host is **locked**, the client shows the lock screen and its input is ignored (display only) unless the host's setting "Unlock from a paired display" is on (off by default);
   the PIN applies as it does on the host's own screen.
4a. **The remote shell (owner's request, 2026-11-26; the one exception to "no commands").** A paired client may ask for a **shell-only session** (hello flag `PURR_RD_CAP_SHELLONLY`: no screen stream) and then exchange `PURR_RD_T_SHELL` messages (`Modules/vdisplay/purr_rdterm.h`: LOGIN, RESULT, LINE, OUT, DONE, CLOSE). Rules, all on the host: (a) only over the **encrypted stream of a paired device**, never the plain one; (b) the setting `remote.shell` is **off by default** and an administrator turns it on; (c) the client signs in with the **name and password of the account that is signed in on the host** (the commands run with that account's rights; no other account, no su), three wrong tries end the session and each costs more time; (d) refused while the host is **locked**; (e) every line runs on a worker task of its own and its output comes back as text only: the client drops every byte that is not printable ASCII, so a host cannot move or clear the client's screen; (f) the host logs each sign-in and each line. A client's local commands (`help clear version uptime mem wifi ip host connect exit`) change nothing and run on the client. **Over the link session** (2026-12-23): the same frames also travel on channel TERMINAL of the encrypted link session, so a paired device reaches the shell with no network (ESP-NOW). Rules (b) to (f) apply; such a sign-in also ends with its session, when `remote.shell` is switched off, and after 10 minutes unused. Over both, a wrong password makes the next try wait longer (1, 2, 4 … 60 s), and reconnecting does not reset the wait.

4b. **Some approvals stay on the device** (2026-12-24). A connected display's touch and keys cannot approve a new pairing, install an app another device sent, trust a new repository or developer server, add, remove or promote an account or set another account's password, switch on auto-connect on any network, or weaken security (developer mode, unsigned apps, signature enforcement); the device says so. Everything else, permission prompts included, can be done from the display. Each connection is told on the device's screen (a notification when a display starts viewing, or someone signs in to the command line).

4c. **A remote administrator** (owner's design, 2026-11-26 and 2026-12-24). HELLO mode 3 and then `PURR_RD_T_ADMIN` (`Modules/vdisplay/purr_rdisp.h`): the client sends the name and password of one of the device's administrators (ASK), the host answers RESULT, then STATE once a second during the warning (1, with the seconds left), 2 when the session is the administrator's (it goes on as a second screen), 0 when the local user's administrator cancelled, 3 when it ended. Rules, all on the host: (a) only over the **encrypted stream of a paired device**; (b) only if remote sign-in was allowed for this device (setting `remote.admin`, **off by default**; Settings, Security can turn it off but not on); (c) the account must be a stored administrator, never root; five wrong tries, then five minutes; (d) the device warns for **30 seconds**, and only one of its administrators, with their password, can cancel; a client silent for 15 s when the warning ends gets nothing; (e) then every app is closed, notifications are cleared, the local user is signed out and the device shows only that it is in use; the desktop (terminal, files, Meshtastic admin) is drawn on the client's screen, and `/etc/shadow` and saved Wi-Fi passwords are not shown; (f) the session ends on CLOSE or BYE, after two minutes of silence or by an administrator at the device, and **the device restarts**, asking for a sign-in even where it would sign in by itself. PC client: `purrlink admin NAME`.

5. **Revocation.** Settings lists the paired displays; removing one deletes its key on the host, closes what it has open at once, and it is refused from then on. A client forgets a host from its own pairing screen.
6. **Pairing Wi-Fi (Mode 2 only).** Before a pairing the host's access point uses a published pairing passphrase (it protects against nobody: the six digits do that); after it, the passphrase is derived from the shared secret.

## 5. The cache (reserved, not in version 1.0 hosts)

CACHE_STORE (`u16` id, size, then the bitmap) lets the host leave an icon or wallpaper on the client; CACHE_BLIT (`u16` id, `u16` x, y) draws it. The client declares how much it has in HELLO caps bit 2 and a later
field. A host never sends either until the client's caps bit is set, and a client that sees one it did not ask for answers ERROR.

## 6. The client image ("remote" profile)

A classic-ESP32 PURR image in the same signed container, signed with the same boot key (chip id esp32), that boots, shows a **searching** screen, finds a host (section 2), pairs or reconnects, and then only decodes.
It carries Wi-Fi, the panel driver (ILI9341 over SPI, DMA, the next chunk received while the last is written), the touch driver (CST816S, I2C), the decoder, the crypto and the pairing keys (NVS). The CYD's 4 MB flash holds the
bootloader (which sits at 0x1000 on a classic ESP32, the S3 boards use 0x0; the same bootloader source, built with the board file `bootloader/sdkconfig.board.cyd_24c`), a partition table **at 0xC000** (the
current bootloader is 38 KB, too big to fit under 0xA000 from 0x1000), `nvs`, `purrcfg`, and one app slot of 1.6 MB (`kernel`); the 2.25 MB behind it is free for a second slot of the same size for an
update the host can push (the client checks the signature before it switches). The table is `PurrOS/partitions/cyd_24c.csv`.

## 7. Versions and tests

`major` changes when a message is no longer understood by an old peer; `minor` adds messages and flags an old peer can ignore (a peer ignores types it does not know, after reading their length).
The wire code (header, messages, the three codecs, rectangle splitting and damage merging) is plain C shared by the host and the client: `Modules/vdisplay/purr_rdisp.c`, host-tested
(`test_rdisp.c`). The link itself needs hardware (the emulator has no Wi-Fi): the first end-to-end test is a client on a real CYD and a script on a computer that streams frames, measuring throughput and latency
before the host service is written.

**First measurement (2026-11-25, `tools/rdisp/measure.py`, the real codecs on five emulator screenshots of the Click Wheel and Froyo shells):** a whole 320 x 240 screen, 153,600 bytes raw,
comes out at **4.4 to 12.9 KB** (12 to 35 times smaller), about 3 to 9 ms on a 1.5 MB/s link. The panel's own write (SPI at 40 MHz) is about 31 ms for a full screen, so **the panel, not the link, is the limit**.
Static pictures only: no measurement yet of a live session, of small changes (a highlight moving), or of the radio under load.

**Host service built and tested in the emulator (2026-11-25).** `PurrOS/main/purr_rd_host.c`: the LVGL flush callback (`purr_lvgl.c`) copies every redrawn rectangle into a shadow of the screen in PSRAM and records the damage;
a task (stack in PSRAM) answers discovery probes on UDP 47802, accepts one display on TCP 47803, sends the changed rectangles (FILL for flat areas, else the smallest of RAW, RLE16 and LZ4), waits for ACKs (window of 3), and turns the
client's touches into a second LVGL pointer device (ignored while the host is locked). It works with any shell. It is **off on a real device until Settings, System, "Remote display" is turned on** (administrators only; the setting is
`remote.display`), and on by default inside a VM (the one runtime flag), where it is a test fixture. Tested with `tools/rdisp/test_client.py` (a stand-in for the Mini: real codecs through ctypes) against the Froyo image in the
emulator, reached through a QEMU user-network port forward (a local patch to the emulator's `qemuctl`: the environment variable `PURR_QEMU_USER_OPTS`): WELCOME, 39 frames, 103 rectangles and 21 fills (370,507 pixels in 73.7 KB, a tenth of raw), and a tap at the Apps button opened the app drawer on the host.
**Since then:** pairing, the host's pairing question and encryption came with the proximity link (section 4): a paired device gets a sealed stream. Since 2026-12-24 a real device serves only paired devices (section 4, rule 2); the plain stream remains in a virtual machine, for the test client, while nothing is paired. Still missing: a "Displays" page.

## 7b. The three display modes of the VirtualGPU (owner, 2026-11-26)

"Virtual display" is now **VirtualGPU**, one name for three modes. They are chosen by the client in its HELLO (a `mode` byte: 0 mirror, 1 extend, later 2 gpu; a host that does not know a mode answers ERROR `mode` and the client falls back to 0; a host from before modes ignores the byte and mirrors, which the client sees in WELCOME).

1. **Mirror** (built, in use): the host's own screen drawn on the client, the client's touches and keys going back. Everything in sections 3 and 4.
2. **Extend**: the client is a **second display** of the host. The host adds a second LVGL display (LVGL 9 supports several) whose flush callback is the session's frame sender; the shells draw on the first display only, so the first content of an extended display is a **companion screen** the host chooses (clock, notifications, now playing, a launcher) and, later, a window the person moves onto it. The host handles it: **Settings, Display** lists the connected extended displays, their size, which side of the host's screen they sit on, and which companion or windows show there; losing the client takes the windows back. Input from the client goes to the second display's own pointer device.
   **First version (2026-12-23, `PurrOS/main/purr_rd_extend.c`):** sizes from 160 x 120 to 800 x 480; the companion screen is a large clock (12 or 24 hour as set), the date, battery and Wi-Fi, the newest five notifications (their text hidden while the host is locked or signed out) and "Clear notifications". No side placement yet.
   **Moving an app there (2026-12-24, built to the approved mock-ups; compiled, not run on a device; `purr_ui_move.c`):** a long press on an app in Recents offers "Show on <name>"; the app keeps running there while the host goes home, one app at a time, and it comes back from the same menu (a long press on its title on the second screen), when it is opened on the host, when its first screen is left, or when the connection drops. A game draws there through its `game` surface and keeps its buttons on the host. **Settings, Connectivity, Second screens** shows the screen connected now, what it shows (companion or an app) and where it sits (saved; nothing reads it yet).
   **Games (2026-12-24, not run on hardware):** with `remote.game on` (off by default; an administrator's setting), a game that draws through its `game` surface shows on the second screen while one is connected, placed by that screen's size; the host's panel goes black and its keyboard stays the controller; touches from the second screen are ignored while the game is there; when the game ends the companion screen draws again, and when the connection drops the game is back on the panel. Buttons from the second screen are not sent to games.
3. **Secondary GPU**: the client behaves as the **GPU** and the host as the **CPU**. The host runs the apps and their logic; what it sends is **not pixels but a description of the screen** (a tree of widgets, or lists of draw commands with bitmaps cached on the client, section 5), the client rasterises it locally and sends back **events** (taps, keys), not pictures. This is the mode that fits a slow link: a transport that cannot carry frames (ESP-NOW, and LoRa to the extent of commands only) carries commands and small updates, and the apps appear rendered locally on the second device. It is also the base of the **second-screen apps** (an app chosen on the host drawn and used on another device) and of the limit of the server login on LoRa (plan1.md "Pivot"). Needs a design page of its own (the widget set, the update messages, the cache, the signing of what the client may run); **nothing of it is built**.

The Mini's VirtualGPU screen offers the three: Mirror and Extend run, Secondary GPU says "Coming soon". A computer can be the client of either (`tools/purrlink`, a browser window).

## 7c. Secondary GPU: the description protocol (first version built 2026-12-24; PC-tested, not run on hardware)

The client is the GPU, the host the CPU. The host keeps running its apps and its LVGL second display (the one Extend uses, so no shell changes); instead of its
pixels it sends **the widget tree of that display**, and later only what changed in it. The client draws it with its own renderer and sends events back (INPUT,
as in the other modes).

**A tree, not draw commands.** A changed label costs a few tens of bytes, a reconnect is "send the tree again", and the client may draw at its own resolution.
Draw commands would have to be replayed frame by frame and could not be compared with what is already there.

**A node** is: id (`u16`), parent (`u16`, 0 = the screen), place among its siblings (`u16`, the drawing order), kind (`u8`: box, label, image, bar, switch,
checkbox, slider, bitmap), rectangle (`i16` x, y, w, h, on the screen), flags (hidden, clickable, checked, scrolls), background (RGB565 + opacity), text colour, radius,
border (colour, width), font (`u8`: size in pixels, bit 7 bold), value (`u16`, bar and slider, 0 to 1000), text (`u16` length, UTF-8, at most 512 bytes), image (`u32`
content hash). Anything LVGL draws in its own way (a game surface, a map, a chart) is a bitmap node with its pixels sent as an image.

| Type | Name | From | Payload |
|---|---|---|---|
| 0x60 | SCENE | host | `u16` width, height: start over, the client drops every node |
| 0x61 | NODE | host | one node record: it is made, or replaces the node with that id |
| 0x62 | DROP | host | `u16` id: that node and what is inside it |
| 0x63 | IMAGE | host | `u32` hash, `u16` width, height, `u8` format, `u32` offset, then a piece of the pixels |
| 0x64 | NEED | client | `u32` hash: an image it was told of and does not have |
| 0x65 | COMMIT | host | `u32` frame id: draw now (ACK and the window work as for PRESENT) |

**Host.** After a refresh of the second display the host walks its tree, compares each node with what it last sent (a hash per node) and sends the NODE and DROP
records that differ, then COMMIT. Images go only when the client asks (NEED), so a slow link shows text and boxes first.

**Client.** Keeps the tree and an image cache by hash, redraws on COMMIT, limits everything: at most 512 nodes, 512 bytes of text a node, 320 x 240 pixels an
image, 512 KB of cache. `purrlink` draws it on a browser canvas.

**Built (2026-12-24):** the records (`Modules/vdisplay/purr_rdscene.{h,c}`, `test_rdscene`), the host (`purr_rd_extend_describe()` walks the second screen every
150 ms and sends only what changed; `purr_rd_host.c` accepts mode 2 with the sizes Extend takes), and `purrlink screen NAME --gpu` (its page draws the tree at
three times the size in the browser's own font, one-line labels fitted to their boxes). Checked on a PC: the real walk on real LVGL, then the page in Chrome,
matches LVGL's own picture, and a locked device hides notification text. **Not built:** IMAGE and NEED (an image or bitmap node shows as a box), the Mini as a
client, games (they stay on the host's panel for a secondary GPU client).

**Security.** Nothing the host sends is run: it is a description, so there is nothing to sign. Pairing, the host's question and the sealed stream are those of
section 4, and a locked host describes what it would show: the same rule as Extend for hidden notification text.

**Links.** TCP over Wi-Fi first. The same records can later travel the proximity link (ESP-NOW), with images only on request. Not LoRa: that carries commands.

A host that does not know mode 2 answers ERROR `mode` and the client takes Extend (section 7b). Protocol core and tests first, then the host's walk, then
purrlink's canvas.

## 8. Open

Several clients per host (the protocol allows it; the first host serves one). The Heltec V3 profile (MONO1, 128 x 64, one button, and a UI of its own). Whether mirroring needs a scale for other panels. Audio (none).
