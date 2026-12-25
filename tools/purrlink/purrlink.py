#!/usr/bin/env python3
"""purrlink - a computer as a PURR OS device on the proximity link (RemoteDisplay/SPEC.md).

  purrlink.py nearby                        devices heard on the network
  purrlink.py pair NAME                     pair with one (six digits on both screens); on the device: Settings, Connectivity, "Pair a new device" (e-paper: Pair; a node: pair 120)
  purrlink.py wait                          wait for a device to ask to pair (you started it on the device)
  purrlink.py paired | forget NAME
  purrlink.py screen NAME|IP                the device's screen in your browser, with touch and keys
  purrlink.py screen NAME|IP --shot a.png   one picture, then exit (--tap X,Y presses there first)
  purrlink.py shell NAME|IP                 its command line (the device needs `settings set remote.shell on`)
  purrlink.py setup NAME                    set up a new node that asks for it (name, account, Wi-Fi)
  purrlink.py wifi NAME SSID                hand a Wi-Fi network to a paired device

The link and display code are the C files the devices run, built into a library on first use (needs gcc). Nothing else is needed."""
import argparse
import ctypes
import getpass
import glob
import hashlib
import http.server
import ipaddress
import json
import os
import queue
import re
import secrets
import select
import socket
import struct
import subprocess
import sys
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PX = os.path.join(ROOT, "Modules", "proximity")
VD = os.path.join(ROOT, "Modules", "vdisplay")
SOURCES = [os.path.join(HERE, "pxshim.c")] + [os.path.join(PX, f) for f in (
    "purr_px_link.c", "purr_px_pair.c", "purr_px_crypto.c", "purr_prox.c", "purr_px_setup.c", "purr_rsetup.c", "uecc/px_uecc.c")] + [
    os.path.join(VD, f) for f in ("purr_rdisp.c", "purr_rdterm.c")]
INCLUDES = [PX, os.path.join(PX, "uecc"), VD, os.path.join(ROOT, "PurrOS", "components", "kernel", "include"),
            os.path.join(ROOT, "PurrOS", "components", "coreos", "include")]

LINK_PORT, DISPLAY_PORT, PROBE_PORT = 47804, 47803, 47802
CH_TERMINAL, CH_SETUP, CH_SHARE = 2, 3, 4
# sharing a package (coreos purr_share.h)
SHARE_OFFER, SHARE_ANSWER, SHARE_DATA, SHARE_RESULT, SHARE_KIND_APP = 1, 2, 3, 4, 1
SHARE_KIND_THEME, SHARE_KIND_DRIVER = 2, 3
SHARE_KINDS = (SHARE_KIND_APP, SHARE_KIND_THEME, SHARE_KIND_DRIVER)
SHARE_CANCEL = 5
SHARE_OK, SHARE_REFUSED, SHARE_TOO_BIG, SHARE_FAILED = 0, 1, 3, 4
SHARE_CHUNK, SHARE_MAX = 960, 512 * 1024
SHARE_KIND_SYSTEM = 4                                        # a node's new system (plan9.md "Node updates")
SYSTEM_CHUNK = 400                                           # a node has little memory: smaller pieces
MOD_KERNEL, MOD_LOADER = 1, 8                                # package subtypes
ROLE_SCREEN, ROLE_HEADLESS, ROLE_PAIRING, ROLE_UNOWNED, ROLE_DEV, ROLE_SETUP = 1, 2, 4, 8, 16, 32
CLASSES = {0: "T-Deck", 1: "PURR host", 2: "Mini", 3: "Heltec", 4: "emulator", 5: "computer"}
OPT_PAIR_WINDOW = 3
# remote display messages (purr_rdisp.h)
T_HELLO, T_WELCOME, T_RECT, T_PRESENT, T_FILL, T_INPUT, T_ACK, T_SHELL = 0x01, 0x02, 0x10, 0x12, 0x13, 0x20, 0x21, 0x50
T_PING, T_PONG, T_BYE, T_ERROR = 0x30, 0x31, 0x3F, 0x7F
CAP_FILL, CAP_TOUCH, CAP_KEYS, CAP_SHELLONLY = 1, 8, 16, 32
IN_DOWN, IN_MOVE, IN_UP, IN_KEY = 0, 1, 2, 3
T_SCENE, T_NODE, T_DROP, T_COMMIT = 0x60, 0x61, 0x62, 0x65          # the secondary GPU (RemoteDisplay/SPEC.md 7c)
MODE_EXTEND, MODE_GPU = 1, 2
MODE_ADMIN, T_ADMIN = 3, 0x52                                # a remote administrator (RemoteDisplay/SPEC.md 4c)
ADMIN_ASK, ADMIN_RESULT, ADMIN_CLOSE, ADMIN_STATE = 1, 2, 6, 7
SCENE_NODE = struct.Struct("<HHHBBhhhhHBBHHBBIHH")               # purr_rdscene.h's node record, its 34 fixed bytes
SCENE_MAX_NODES = SCENE_MAX_TEXT = 512


class Fail(Exception):
    """A message for the user; no traceback."""


# ------------------------------------------------------------------ the C library

def build_library():
    cache = os.path.join(os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")), "purrlink")
    h = hashlib.sha256()
    files = list(SOURCES)
    for d in INCLUDES[:3]:
        files += sorted(glob.glob(os.path.join(d, "*.h")))
    for f in files:
        with open(f, "rb") as fh:
            h.update(fh.read())
    out = os.path.join(cache, "libpx-%s.so" % h.hexdigest()[:16])
    if not os.path.exists(out):
        os.makedirs(cache, mode=0o700, exist_ok=True)
        cmd = [os.environ.get("CC", "gcc"), "-std=gnu11", "-D_GNU_SOURCE", "-O2", "-shared", "-fPIC", "-Wall"]
        for d in INCLUDES:
            cmd += ["-I", d]
        tmp = out + ".tmp"
        r = subprocess.run(cmd + SOURCES + ["-o", tmp], capture_output=True, text=True)
        if r.returncode != 0:
            raise Fail("could not build the link library:\n" + r.stderr[-3000:])
        os.replace(tmp, out)
    return out


class Peer(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint8 * 8), ("name", ctypes.c_char * 17), ("roles", ctypes.c_uint8), ("klass", ctypes.c_uint8),
                ("rssi", ctypes.c_int8), ("paired", ctypes.c_uint8), ("close", ctypes.c_uint8), ("online", ctypes.c_uint8),
                ("via", ctypes.c_uint8), ("session", ctypes.c_uint8), ("caps_lo", ctypes.c_uint8), ("ip", ctypes.c_uint32)]

    @property
    def ident(self):
        return bytes(self.id)

    @property
    def label(self):
        return self.name.decode("utf-8", "replace")

    @property
    def address(self):
        return socket.inet_ntoa(struct.pack("=I", self.ip)) if self.ip else ""


class Prompt(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_int), ("id", ctypes.c_uint8 * 8), ("name", ctypes.c_char * 17), ("code", ctypes.c_int)]


def default_state_dir():
    return os.path.join(os.environ.get("XDG_CONFIG_HOME", os.path.expanduser("~/.config")), "purrlink")


class Link:
    """One link device in this process. The C code is not thread-safe, so every call is made under one lock, and a thread pumps it."""

    def __init__(self, state_dir=None, bind_port=LINK_PORT, addresses=(), library=None, name="PC", broadcast=True, local_only=False):
        state_dir = state_dir or default_state_dir()
        os.makedirs(state_dir, mode=0o700, exist_ok=True)
        os.chmod(state_dir, 0o700)
        lib = ctypes.CDLL(library or build_library())
        u8p = ctypes.c_char_p
        lib.pxs_open.argtypes = [u8p, u8p, ctypes.c_int]
        lib.pxs_add_address.argtypes = [u8p, ctypes.c_int]
        lib.pxs_self.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        lib.pxs_nearby.argtypes = lib.pxs_paired.argtypes = [ctypes.POINTER(Peer), ctypes.c_int]
        lib.pxs_pair.argtypes = lib.pxs_forget.argtypes = lib.pxs_connect.argtypes = [u8p]
        lib.pxs_prompt.argtypes = [ctypes.POINTER(Prompt)]
        lib.pxs_send.argtypes = [u8p, ctypes.c_int, u8p, ctypes.c_size_t]
        lib.pxs_recv.argtypes = [u8p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t]
        lib.pxs_share_wifi.argtypes = [u8p, u8p, u8p]
        lib.pxs_got_wifi.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        lib.pxs_stream_start.argtypes = [u8p, ctypes.c_char_p, ctypes.c_size_t]
        lib.pxs_stream_finish.argtypes = [ctypes.c_int, u8p, ctypes.c_size_t]
        lib.pxs_stream_seal.argtypes = [ctypes.c_int, ctypes.c_int, u8p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t]
        lib.pxs_stream_open.argtypes = [ctypes.c_int, u8p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t]
        lib.pxs_stream_close.argtypes = [ctypes.c_int]
        lib.purr_rd_decode.argtypes = [ctypes.c_int, u8p, ctypes.c_int, ctypes.c_char_p, ctypes.c_int]
        lib.pxs_stream_accept.argtypes = [u8p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p]
        if lib.pxs_sizeof_peer() != ctypes.sizeof(Peer) or lib.pxs_sizeof_prompt() != ctypes.sizeof(Prompt):
            raise Fail("the link library does not match this program (rebuild: remove ~/.cache/purrlink)")
        self.lib = lib
        self.lock = threading.RLock()
        self.extra_addresses = list(addresses)
        self.broadcast = broadcast
        lib.pxs_broadcast(1 if broadcast else 0)
        lib.pxs_local_only(1 if local_only else 0)
        path = os.path.join(state_dir, "identity")
        if lib.pxs_open(path.encode(), name.encode(), bind_port) != 0:
            raise Fail("the link did not start (no network, or %s cannot be written)" % path)
        for a in addresses:
            host, _, port = a.partition(":")
            if lib.pxs_add_address(socket.gethostbyname(host).encode(), int(port or LINK_PORT)) != 0:
                raise Fail("not an address: " + a)
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._pump, daemon=True)
        self._thread.start()

    def _pump(self):
        while not self._stop.wait(0.03):
            with self.lock:
                self.lib.pxs_tick()

    def close(self):
        self._stop.set()
        self._thread.join(timeout=2)
        with self.lock:
            self.lib.pxs_close()

    def me(self):
        i, n = ctypes.create_string_buffer(8), ctypes.create_string_buffer(17)
        with self.lock:
            self.lib.pxs_self(i, n)
        return i.raw, n.value.decode("utf-8", "replace")

    def _list(self, fn):
        arr = (Peer * 16)()
        with self.lock:
            n = fn(arr, 16)
        return [Peer.from_buffer_copy(arr[i]) for i in range(max(0, min(n, 16)))]

    def nearby(self):
        return self._list(self.lib.pxs_nearby)

    def paired(self):
        return self._list(self.lib.pxs_paired)

    def find(self, who, paired_first=True):
        """A device by name, by the start of its id, or by address."""
        lists = [self.paired(), self.nearby()] if paired_first else [self.nearby()]
        w = who.lower()
        for peers in lists:
            for p in peers:
                if p.label.lower() == w or (len(w) >= 4 and p.ident.hex().startswith(w)) or p.address == who:
                    return p
        return None

    def wait_for(self, who, seconds=8.0, need_ip=False):
        end = time.monotonic() + seconds
        while True:
            p = self.find(who)
            if p is not None and (p.ip or not need_ip):
                return p
            if time.monotonic() > end:
                return p
            time.sleep(0.1)

    def call(self, name, *args):
        with self.lock:
            return getattr(self.lib, name)(*args)

    def prompt(self):
        p = Prompt()
        with self.lock:
            return p if self.lib.pxs_prompt(ctypes.byref(p)) == 1 else None

    def recv(self, ident):
        ch, buf = ctypes.create_string_buffer(1), ctypes.create_string_buffer(4096)
        with self.lock:
            n = self.lib.pxs_recv(ident, ch, buf, len(buf))
        return (ch.raw[0], buf.raw[:n]) if n > 0 else None

    def send(self, ident, channel, data):
        with self.lock:
            return self.lib.pxs_send(ident, channel, data, len(data))

    def accept(self, hello1):
        """The server side of a secure stream: (handle, the reply to send, the peer's id), or None for a device that is not paired."""
        reply, ident = ctypes.create_string_buffer(144), ctypes.create_string_buffer(8)
        with self.lock:
            handle = self.lib.pxs_stream_accept(hello1, len(hello1), reply, len(reply), ident)
        return (handle, reply.raw, ident.raw) if handle >= 1 else None

    def connect(self, ident, seconds=6.0):
        """A secure datagram session with a paired device."""
        with self.lock:
            if self.lib.pxs_connect(ident) != 0:
                return False
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if any(p.ident == ident and p.session for p in self.paired()):
                return True
            time.sleep(0.1)
        return False


# ------------------------------------------------------------------ the display stream (TCP 47803)

def recv_exact(s, n):
    b = bytearray()
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise ConnectionError("the device closed the connection")
        b += c
    return bytes(b)


class Stream:
    """The TCP connection of the remote display: plain, or (to a paired device) sealed record by record."""

    def __init__(self, link, host, port, peer=None, timeout=10.0):
        self.link, self.handle, self.seq = link, 0, 0
        self.wlock = threading.Lock()
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        if peer is not None:
            hello1 = ctypes.create_string_buffer(152)
            with link.lock:
                self.handle = link.lib.pxs_stream_start(peer.ident, hello1, 152)
            if self.handle < 1:
                raise Fail("not paired with that device")
            self.sock.sendall(b"PRS1" + hello1.raw)
            try:
                hello2 = recv_exact(self.sock, 144)
            except ConnectionError:
                raise Fail("the device refused: it does not know this computer (pair again)") from None
            with link.lock:
                if link.lib.pxs_stream_finish(self.handle, hello2, len(hello2)) != 0:
                    self.handle = 0
                    raise Fail("the device did not prove it is the one paired with")

    def send(self, typ, payload=b""):
        with self.wlock:
            msg = struct.pack("<BBHI", typ, 0, self.seq & 0xFFFF, len(payload)) + payload
            self.seq += 1
            if self.handle:
                out = ctypes.create_string_buffer(len(msg) + 64)
                with self.link.lock:
                    n = self.link.lib.pxs_stream_seal(self.handle, 0, msg, len(msg), out, len(out))
                if n <= 0:
                    raise ConnectionError("could not seal a message")
                msg = struct.pack("<H", n) + out.raw[:n]
            self.sock.sendall(msg)

    def recv(self):
        if not self.handle:
            typ, _, _, n = struct.unpack("<BBHI", recv_exact(self.sock, 8))
            if n > 65536:
                raise ConnectionError("a message too long")
            return typ, recv_exact(self.sock, n)
        (rl,) = struct.unpack("<H", recv_exact(self.sock, 2))
        rec = recv_exact(self.sock, rl)
        ch, out = ctypes.create_string_buffer(1), ctypes.create_string_buffer(rl + 16)
        with self.link.lock:
            n = self.link.lib.pxs_stream_open(self.handle, rec, rl, ch, out, len(out))
        if n < 8:
            raise ConnectionError("a message that did not check out")
        typ, _, _, ln = struct.unpack("<BBHI", out.raw[:8])
        if ln != n - 8:
            raise ConnectionError("a message of the wrong length")
        return typ, out.raw[8:n]

    def close(self):
        try:
            self.sock.close()
        finally:
            if self.handle:
                with self.link.lock:
                    self.link.lib.pxs_stream_close(self.handle)
                self.handle = 0


def hello(width, height, caps, mode=0):
    return struct.pack("<BBHHBBHHH16s64s", 1, 0, width, height, 1, 7, caps, 4096, 16384, b"purrlink", bytes(64)) + bytes([mode])


def welcome(body):
    major, minor, fmt, codecs, w, h, max_px, window, mode, session = struct.unpack("<BBBBHHHBBI", body[:16])
    return {"width": w, "height": h, "max_px": max_px, "window": window, "mode": mode, "major": major}


ERRORS = {1: "the screen size is different", 2: "buffer too small", 3: "the remote shell is off on the device (settings set remote.shell on), or this computer is not paired",
          4: "that display mode is not available"}


def device_error(body):
    return Fail("the device refused: " + ERRORS.get(body[0] if body else 0, "error %r" % body))


def scene_node(body):
    """One NODE record, checked as the device's own decoder checks it (purr_rdscene.c)."""
    if len(body) < SCENE_NODE.size:
        raise ConnectionError("a short node record")
    (ident, parent, place, kind, flags, x, y, w, h, bg, opa, radius, fg, border, border_w, font, _image, value, length) = SCENE_NODE.unpack_from(body)
    if (not 1 <= ident <= SCENE_MAX_NODES or parent > SCENE_MAX_NODES or parent == ident or kind > 7 or flags & ~0x0F or value > 1000
            or length > SCENE_MAX_TEXT or len(body) != SCENE_NODE.size + length):
        raise ConnectionError("a bad node record")
    try:
        text = body[SCENE_NODE.size:].decode("utf-8")
    except UnicodeDecodeError:
        raise ConnectionError("a node whose text is not UTF-8") from None
    if "\0" in text:
        raise ConnectionError("a node whose text has a zero in it")
    return [ident, parent, place, kind, flags, x, y, w, h, bg, opa, radius, fg, border, border_w, font, value, text]


def drop_node(nodes, ident):
    """Removes a node and everything inside it. A loop of parents cannot keep this going: each node is taken once."""
    gone, more = {ident}, True
    while more:
        more = False
        for i, n in nodes.items():
            if i not in gone and n[1] in gone:
                gone.add(i)
                more = True
    for i in gone:
        nodes.pop(i, None)


class Screen:
    """The device's screen, kept up to date by a thread; touches and keys go back."""

    def __init__(self, link, host, port, peer=None, width=320, height=240, mode=0):
        self.link, self.host, self.port, self.peer = link, host, port, peer
        self.width, self.height, self.mode = width, height, mode
        self.fb = bytearray(width * height * 2)
        self.nodes = {}                             # the secondary GPU's tree, by id; changed under `changed`
        self.version = 0
        self.status = "connecting"
        self.changed = threading.Condition()
        self.inputs = queue.Queue()
        self.frames = 0
        self._stop = threading.Event()
        self.stream = None

    def open(self):
        self.stream = Stream(self.link, self.host, self.port, self.peer)
        try:
            self.stream.send(T_HELLO, hello(self.width, self.height, CAP_FILL | CAP_TOUCH | CAP_KEYS, self.mode))
            typ, body = self.stream.recv()
        except ConnectionError:
            if self.peer is None:
                raise Fail("the device closed the connection: once it is paired with anything it only lets paired devices look (purrlink.py pair NAME)") from None
            raise
        if typ == T_ERROR:
            raise device_error(body)
        if typ != T_WELCOME:
            raise Fail("unexpected answer (type 0x%02x)" % typ)
        w = welcome(body)
        if (w["width"], w["height"]) != (self.width, self.height):
            raise Fail("the device's screen is %dx%d (use --size)" % (w["width"], w["height"]))
        if self.mode and w["mode"] != self.mode:
            raise Fail("this device's software has no %s mode yet (it would mirror instead)" % ("secondary GPU" if self.mode == MODE_GPU else "second-screen"))
        self._note("connected")

    def _note(self, status):
        with self.changed:
            self.status = status
            self.version += 1
            self.changed.notify_all()

    def _blit(self, x, y, w, h, data):
        if x + w > self.width or y + h > self.height or len(data) != w * h * 2:
            raise ConnectionError("a rectangle outside the screen")
        for row in range(h):
            o = ((y + row) * self.width + x) * 2
            self.fb[o:o + w * 2] = data[row * w * 2:(row + 1) * w * 2]

    def handle(self, typ, body):
        if typ == T_RECT:
            x, y, w, h, codec, fmt = struct.unpack("<HHHHBB", body[:10])
            n = w * h * 2
            if n <= 0 or n > len(self.fb) or fmt != 0:
                raise ConnectionError("a bad rectangle")
            out = ctypes.create_string_buffer(n)
            data = body[10:]
            with self.link.lock:
                got = self.link.lib.purr_rd_decode(codec, data, len(data), out, n)
            if got < 0:
                raise ConnectionError("a rectangle that did not decode")
            self._blit(x, y, w, h, out.raw)
        elif typ == T_FILL:
            x, y, w, h, colour = struct.unpack("<HHHHH", body[:10])
            self._blit(x, y, w, h, struct.pack("<H", colour) * (w * h))
        elif typ == T_SCENE and self.mode == MODE_GPU:
            if len(body) != 4 or struct.unpack("<HH", body) != (self.width, self.height):
                raise ConnectionError("a scene of another size")
            with self.changed:
                self.nodes.clear()
        elif typ == T_NODE and self.mode == MODE_GPU:
            node = scene_node(body)
            with self.changed:
                self.nodes[node[0]] = node
        elif typ == T_DROP and self.mode == MODE_GPU:
            if len(body) != 2:
                raise ConnectionError("a bad drop")
            with self.changed:
                drop_node(self.nodes, struct.unpack("<H", body)[0])
        elif typ in (T_PRESENT, T_COMMIT):
            self.stream.send(T_ACK, body[:4])
            self.frames += 1
            with self.changed:
                self.version += 1
                self.changed.notify_all()
        elif typ == T_PING:
            self.stream.send(T_PONG, body[:4])
        elif typ in (T_BYE, T_ERROR):
            raise ConnectionError("the device ended the session")

    def step(self, wait=0.02):
        """Sends what is queued, then takes one message if there is one."""
        try:
            while True:
                kind, x, y = self.inputs.get_nowait()
                if kind is None:                        # a finger held down for x milliseconds
                    time.sleep(x / 1000.0)
                    continue
                self.stream.send(T_INPUT, struct.pack("<BBHH", kind, 0, x, y))
        except queue.Empty:
            pass
        if select.select([self.stream.sock], [], [], wait)[0]:
            self.handle(*self.stream.recv())

    def tap(self, x, y):
        self.inputs.put((IN_DOWN, x, y))
        self.inputs.put((None, 80, 0))                  # as long as a finger's tap: a release sent with the press is missed by a device from before it counted presses
        self.inputs.put((IN_UP, x, y))

    def key(self, code):
        self.inputs.put((IN_KEY, code, 0))

    def run(self):
        """Keeps the session up (reconnecting) until stop()."""
        while not self._stop.is_set():
            try:
                if self.stream is None:
                    self.open()
                last_ping = time.monotonic()
                while not self._stop.is_set():
                    self.step()
                    if time.monotonic() - last_ping > 2:
                        self.stream.send(T_PING, struct.pack("<I", int(last_ping) & 0xFFFFFFFF))
                        last_ping = time.monotonic()
            except (OSError, ConnectionError, Fail) as e:
                self._note("disconnected: %s" % e)
                if self.stream is not None:
                    self.stream.close()
                    self.stream = None
                self._stop.wait(3)
        if self.stream is not None:
            self.stream.close()
            self.stream = None

    def stop(self):
        self._stop.set()

    def picture(self):
        """What a viewer draws: the pixels, or the tree. Called under `changed`."""
        if self.mode == MODE_GPU:
            return "application/json", json.dumps({"nodes": list(self.nodes.values())}).encode()
        return "application/octet-stream", bytes(self.fb)

    def png(self):
        return png(bytes(self.fb), self.width, self.height)


class AdminScreen(Screen):
    """A remote administrator's desktop (SPEC.md 4c): the sign-in and the local user's warning first, then the viewer. It never
    reconnects by itself: the device restarts when a session ends, and another one takes the password again."""

    def __init__(self, link, host, port, peer, width=320, height=240):
        super().__init__(link, host, port, peer, width, height, mode=MODE_ADMIN)

    def sign_in(self, user, password, say):
        u, p = user.encode(), password.encode()
        if not 0 < len(u) <= 24 or not 0 < len(p) <= 64:
            raise Fail("name or password too long, or empty")
        self.stream = Stream(self.link, self.host, self.port, self.peer, timeout=40)     # the device answers after checking the password
        self.stream.send(T_HELLO, hello(self.width, self.height, CAP_FILL | CAP_TOUCH | CAP_KEYS, MODE_ADMIN))
        typ, body = self.stream.recv()
        if typ == T_ERROR:
            raise Fail("remote sign-in is off on that device") if body[:1] == b"\x04" else device_error(body)
        if typ != T_WELCOME or welcome(body)["mode"] != MODE_ADMIN:
            raise Fail("that device's software has no remote sign-in")
        self.stream.send(T_ADMIN, bytes([ADMIN_ASK, len(u)]) + u + bytes([len(p)]) + p)
        pinged = time.monotonic()
        while True:
            if time.monotonic() - pinged > 1:                   # silence at the end of the warning cancels it
                self.stream.send(T_PING, bytes(4))
                pinged = time.monotonic()
            if not select.select([self.stream.sock], [], [], 0.25)[0]:
                continue
            typ, body = self.stream.recv()
            if typ == T_ADMIN and body[:1] == bytes([ADMIN_RESULT]):
                if body[1:2] != b"\x01":
                    raise Fail("the device refused: " + clean(body[2:].rstrip(b"\0")))
                say("Signed in. The person at the device is being warned; Ctrl+C cancels.")
            elif typ == T_ADMIN and body[:1] == bytes([ADMIN_STATE]) and len(body) >= 3:
                if body[1] == 2:
                    break
                if body[1] != 1:
                    raise Fail("cancelled at the device" if body[1] == 0 else "the session ended")
                if body[2] % 5 == 0 or body[2] <= 3:
                    say("Signing them out in %d s" % body[2])
            elif typ in (T_BYE, T_ERROR):
                raise Fail("the device ended the session")
        self._note("connected")

    def handle(self, typ, body):
        if typ == T_ADMIN and body[:1] == bytes([ADMIN_STATE]) and body[1:2] != b"\x02":
            raise ConnectionError("the session ended")
        super().handle(typ, body)

    def run(self):
        try:
            pinged = time.monotonic()
            while not self._stop.is_set():
                self.step()
                if time.monotonic() - pinged > 2:
                    self.stream.send(T_PING, bytes(4))
                    pinged = time.monotonic()
        except (OSError, ConnectionError, Fail) as e:
            self._note("the session is over: %s" % e)
        finally:
            self.end()

    def end(self):
        """Ends the warning or the session; the device restarts from a session."""
        stream, self.stream = self.stream, None
        if stream is None:
            return
        try:
            stream.send(T_ADMIN, bytes([ADMIN_CLOSE]))
            stream.send(T_BYE, b"\0")
        except (OSError, ConnectionError):
            pass                                              # already gone
        stream.close()


def png(fb, w, h):
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        for x in range(w):
            v = fb[(y * w + x) * 2] | fb[(y * w + x) * 2 + 1] << 8
            r, g, b = v >> 11 & 31, v >> 5 & 63, v & 31
            rows += bytes((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(rows), 6)) + chunk(b"IEND", b"")


# ------------------------------------------------------------------ the browser window (local only)

PAGE = """<!doctype html><meta charset="utf-8"><title>PURR OS screen</title>
<style>
 body{margin:0;background:#15171c;color:#c9d1d9;font:13px system-ui,sans-serif;display:flex;flex-direction:column;align-items:center;gap:8px;padding:16px}
 canvas{image-rendering:pixelated;background:#000;touch-action:none;outline:1px solid #30363d;width:min(96vw,__W3__px);cursor:pointer}
 #s{opacity:.8}
</style>
<canvas id="c" width="__W__" height="__H__" tabindex="0"></canvas>
<div id="s">connecting</div>
<div>Click or drag to touch. Click the screen, then type: keys go to the device.</div>
<script>
const W=__W__,H=__H__,T="__TOKEN__",c=document.getElementById("c"),s=document.getElementById("s"),g=c.getContext("2d"),img=g.createImageData(W,H);
const rgb=v=>{const R=v>>11,G=v>>5&63,B=v&31;return "rgb("+(R<<3|R>>2)+","+(G<<2|G>>4)+","+(B<<3|B>>2)+")"};
function lines(text,width){const out=[];for(const part of text.split("\\n")){let line="";for(const word of part.split(" ")){const next=line?line+" "+word:word;if(line&&g.measureText(next).width>width){out.push(line);line=word}else line=next}out.push(line)}return out}
function box(x,y,w,h,r){g.beginPath();g.roundRect(x,y,Math.max(0,w),Math.max(0,h),Math.max(0,Math.min(r,w/2,h/2)))}
function scene(nodes){
  if(c.width!==W*3){c.width=W*3;c.height=H*3;c.style.imageRendering="auto"}
  g.setTransform(3,0,0,3,0,0);g.fillStyle="#000";g.fillRect(0,0,W,H);
  const kids=new Map();
  for(const n of nodes){if(!kids.has(n[1]))kids.set(n[1],[]);kids.get(n[1]).push(n)}
  for(const l of kids.values())l.sort((a,b)=>a[2]-b[2]);
  const draw=(n,depth)=>{
    const[id,parent,place,kind,flags,x,y,w,h,bg,opa,radius,fg,edge,edgew,font,value,text]=n;
    if(depth>16||flags&1)return;
    g.save();
    if(opa){box(x,y,w,h,radius);g.globalAlpha=opa/255;g.fillStyle=rgb(bg);g.fill();g.globalAlpha=1}
    if(edgew){box(x,y,w,h,radius);g.strokeStyle=rgb(edge);g.lineWidth=edgew;g.stroke()}
    g.beginPath();g.rect(x,y,w,h);g.clip();
    const size=font&127;
    g.font=(font&128?"bold ":"")+size+"px system-ui,sans-serif";g.textBaseline="top";g.fillStyle=rgb(fg);
    if(kind===1&&h<size*1.9&&text.indexOf("\\n")<0){
      // one line: the browser's font is not the device's, so a box that was sized to its text is filled, and a longer text is squeezed into it
      const m=g.measureText(text).width;
      if(m>w*.75&&m<w*1.34){g.save();g.translate(x,y);g.scale(w/m,1);g.fillText(text,0,0);g.restore()}else g.fillText(text,x,y,Math.max(1,w));
    }
    else if(kind===1)lines(text,w+1).forEach((l,i)=>g.fillText(l,x,y+i*size*1.2));
    else if(kind===5){g.strokeStyle=rgb(fg);g.lineWidth=1;g.strokeRect(x+1,y+(h-12)/2,12,12);if(flags&4)g.fillRect(x+4,y+(h-12)/2+3,6,6);g.fillText(text,x+18,y+(h-size)/2)}
    else if(kind===4){box(x,y,w,h,h/2);g.fillStyle=flags&4?"#33b5e5":"#555c66";g.fill();g.beginPath();g.arc(flags&4?x+w-h/2:x+h/2,y+h/2,h/2-2,0,7);g.fillStyle="#fff";g.fill()}
    else if(kind===3||kind===6){box(x,y,w*value/1000,h,radius);g.fillStyle="#33b5e5";g.fill()}
    else if(kind===2||kind===7){g.strokeStyle="#7f8a99";g.lineWidth=1;g.strokeRect(x+.5,y+.5,w-1,h-1);g.beginPath();g.moveTo(x,y);g.lineTo(x+w,y+h);g.stroke()}
    for(const k of kids.get(id)||[])draw(k,depth+1);
    g.restore();
  };
  for(const n of kids.get(0)||[])draw(n,0);
}
let v=-1,down=false,last=0;
async function frames(){
  for(;;){
    try{
      const r=await fetch("/frame?t="+T+"&v="+v,{cache:"no-store"});
      if(r.status===403){s.textContent="this page is from an earlier run: open the new address";return}
      v=+r.headers.get("X-Version");s.textContent=r.headers.get("X-Status");
      if(r.status===200&&(r.headers.get("Content-Type")||"").startsWith("application/json"))scene((await r.json()).nodes);
      else if(r.status===200){
        const b=new Uint16Array(await r.arrayBuffer()),d=img.data;
        for(let i=0;i<b.length;i++){const p=b[i],R=p>>11,G=p>>5&63,B=p&31;d[i*4]=R<<3|R>>2;d[i*4+1]=G<<2|G>>4;d[i*4+2]=B<<3|B>>2;d[i*4+3]=255}
        g.putImageData(img,0,0)
      }
    }catch(e){s.textContent="purrlink stopped";await new Promise(q=>setTimeout(q,1000))}
  }
}
let chain=Promise.resolve();
function send(k,x,y){chain=chain.then(()=>fetch("/input?t="+T,{method:"POST",body:JSON.stringify([k,x,y])})).catch(()=>{})}
function at(e){const r=c.getBoundingClientRect();return[Math.max(0,Math.min(W-1,Math.floor((e.clientX-r.left)*W/r.width))),Math.max(0,Math.min(H-1,Math.floor((e.clientY-r.top)*H/r.height)))]}
c.addEventListener("pointerdown",e=>{down=true;c.setPointerCapture(e.pointerId);c.focus();send(0,...at(e))});
c.addEventListener("pointermove",e=>{if(down&&Date.now()-last>30){last=Date.now();send(1,...at(e))}});
c.addEventListener("pointerup",e=>{if(down){down=false;send(2,...at(e))}});
const K={Enter:13,Backspace:8,Escape:27,Tab:9,Delete:127,ArrowUp:257,ArrowDown:258,ArrowLeft:259,ArrowRight:260,Home:261};
c.addEventListener("keydown",e=>{let k=K[e.key];if(!k&&e.key.length===1&&!e.ctrlKey&&!e.metaKey){const n=e.key.charCodeAt(0);if(n>=32&&n<127)k=n}if(k){e.preventDefault();send(3,k,0)}});
frames();
</script>
"""


def web_server(screen, port, token):
    page = PAGE.replace("__W3__", str(screen.width * 3)).replace("__W__", str(screen.width)).replace("__H__", str(screen.height)).replace("__TOKEN__", token).encode()

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def reply(self, code, body=b"", ctype="text/plain", extra=()):
            self.send_response(code)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")
            for k, val in extra:
                self.send_header(k, val)
            self.end_headers()
            self.wfile.write(body)

        def allowed(self):
            """Only this computer, only with the token of this run: a web page elsewhere must not be able to see or touch the screen."""
            host = self.headers.get("Host", "")
            query = self.path.partition("?")[2]
            args = dict(p.partition("=")[::2] for p in query.split("&") if p)
            ok = host in ("127.0.0.1:%d" % port, "localhost:%d" % port) and secrets.compare_digest(args.get("t", ""), token)
            return args if ok else None

        def do_GET(self):
            args = self.allowed()
            path = self.path.partition("?")[0]
            if args is None:
                return self.reply(403, b"open the address purrlink printed")
            if path == "/":
                return self.reply(200, page, "text/html; charset=utf-8",
                                  [("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'")])
            if path == "/frame":
                seen = int(args.get("v", "-1"))
                with screen.changed:
                    if screen.version == seen:
                        screen.changed.wait(1.0)
                    version, status = screen.version, screen.status
                    ctype, data = screen.picture()
                head = [("X-Version", str(version)), ("X-Status", status.encode("ascii", "replace").decode()[:200])]
                return self.reply(200 if version != seen else 204, data if version != seen else b"", ctype, head)
            return self.reply(404)

        def do_POST(self):
            if self.allowed() is None or self.path.partition("?")[0] != "/input":
                return self.reply(403)
            n = int(self.headers.get("Content-Length", "0") or 0)
            if not 0 < n <= 64:
                return self.reply(400)
            try:
                k, x, y = (int(i) for i in json.loads(self.rfile.read(n)))
            except (ValueError, TypeError):
                return self.reply(400)
            if k in (IN_DOWN, IN_MOVE, IN_UP) and 0 <= x < screen.width and 0 <= y < screen.height:
                screen.inputs.put((k, x, y))
            elif k == IN_KEY and 0 < x <= 0xFFFF:
                screen.inputs.put((k, x, 0))
            return self.reply(204)

    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
    server.daemon_threads = True
    return server


# ------------------------------------------------------------------ the commands

def is_address(s):
    try:
        ipaddress.ip_address(s.partition(":")[0])
        return True
    except ValueError:
        return False


def target(link, who, plain=False):
    """(host, port, paired peer or None) for a name, id or address."""
    if is_address(who):
        host, _, port = who.partition(":")
        time.sleep(1.5)
        peer = next((p for p in link.paired() if p.address == host), None)
        if peer is None and not plain:
            # a device behind a port forward answers from another address: one paired device that is online is the one meant
            online = [p for p in link.paired() if p.online]
            peer = online[0] if len(online) == 1 and link.extra_addresses else None
        return host, int(port or DISPLAY_PORT), None if plain else peer
    p = link.wait_for(who, need_ip=True)
    if p is None or not p.ip:
        raise Fail("'%s' is not on the network (purrlink.py nearby)" % who)
    return p.address, DISPLAY_PORT, p if p.paired and not plain else None


def describe(p):
    bits = [CLASSES.get(p.klass, "device") if p.via else "device", "paired" if p.paired else "not paired"]      # what it is comes from its beacon
    if p.roles & ROLE_SETUP:
        bits.append("asks to be set up")
    if p.roles & ROLE_PAIRING:
        bits.append("accepting pairing")
    if not p.online:
        bits.append("not heard now")
    return "%-18s %-15s %s  %s" % (p.label or "?", p.address or "-", p.ident.hex()[:8], ", ".join(bits))


def confirm(question, assume=None):
    if assume is not None:
        print(question + (" yes" if assume else " no"))
        return assume
    return input(question + " [y/N] ").strip().lower() in ("y", "yes")


def answer_pairing(link, seconds, yes=None):
    """Shows the six digits of a pairing when they arrive, asks, and waits for the other side. True when paired."""
    end = time.monotonic() + seconds
    asked = None
    while time.monotonic() < end:
        pr = link.prompt()
        if pr is not None and pr.code >= 0 and asked != bytes(pr.id):
            asked = bytes(pr.id)
            print("\n  Pairing with %s\n  The device must show the same code:   %03d %03d\n" % (pr.name.decode("utf-8", "replace") or "a device", pr.code // 1000, pr.code % 1000))
            ok = confirm("Do the codes match, and do you want to pair?", yes)
            link.call("pxs_answer", 1 if ok else 0)
            if not ok:
                return False
            print("Waiting for the other side...")
            end = time.monotonic() + max(seconds, 30)          # the other side has a person to ask, too
        if asked is not None and link.call("pxs_pairing") == 0:
            done = [p for p in link.paired() if p.ident == asked]
            if done:
                print("Paired with %s." % done[0].label)
                return True
            print("The other side did not accept.")
            return False
        time.sleep(0.1)
    return False


def probe_screens(extra=(), seconds=1.2, broadcast=True):
    """Devices serving their screen (remote.display on), found by the display's own probe: they need not have the proximity driver."""
    found = {}
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.settimeout(0.2)
        for host in (["255.255.255.255"] if broadcast else []) + [a.partition(":")[0] for a in extra]:
            try:
                s.sendto(b"PRD1" + bytes(8), (host, PROBE_PORT))
            except OSError:
                pass
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                data, addr = s.recvfrom(64)
            except socket.timeout:
                continue
            if len(data) >= 40 and data[:4] == b"PRD1" and data[4] == 1:
                found[addr[0]] = clean(data[16:40])
    finally:
        s.close()
    return found


def cmd_nearby(link, a):
    screens = probe_screens(link.extra_addresses, a.seconds, link.broadcast)
    peers = link.nearby()
    if not peers and not screens:
        print("Nothing heard. A device is heard once its proximity driver is running (or remote.display is on) and it is on this network.")
    for p in peers:
        print(describe(p) + (", serves its screen" if screens.pop(p.address, None) is not None else ""))
    for ip, label in sorted(screens.items()):
        print("%-18s %-15s          serves its screen (no link driver heard)" % (label, ip))


def cmd_paired(link, a):
    time.sleep(1.5)
    peers = link.paired()
    print("This computer is %s." % link.me()[1])
    if not peers:
        print("No paired devices.")
    for p in peers:
        print(describe(p))


def cmd_forget(link, a):
    p = link.find(a.who)
    if p is None or not p.paired:
        raise Fail("no paired device called '%s'" % a.who)
    link.call("pxs_forget", p.ident)
    time.sleep(0.2)
    print("Forgot %s. It still lists this computer until it is removed there too." % p.label)


def cmd_pair(link, a):
    p = link.wait_for(a.who, seconds=a.seconds)
    if p is None:
        raise Fail("'%s' was not heard. On the device: Settings, Connectivity; it must be on this network." % a.who)
    if p.paired:
        print("Already paired with %s." % p.label)
        return
    link.call("pxs_option", OPT_PAIR_WINDOW, 120)
    print("Asking %s to pair. It asks only while it is accepting: on the device open Settings, Connectivity, Pair a new device (e-paper board: Pair; a node: the command pair 120)." % p.label)
    for _ in range(6):
        link.call("pxs_pair", p.ident)
        if answer_pairing(link, 10, a.yes):
            return
        if link.find(a.who).paired:
            return
    raise Fail("not paired (no answer, or refused)")


def cmd_wait(link, a):
    link.call("pxs_option", OPT_PAIR_WINDOW, min(int(a.seconds), 300))
    print("This computer is %s. On the device: Settings, Connectivity, tap it to pair." % link.me()[1])
    if not answer_pairing(link, a.seconds, a.yes):
        raise Fail("nobody paired")


def parse_size(s):
    w, _, h = s.lower().partition("x")
    w, h = int(w), int(h)
    if not (16 <= w <= 1024 and 16 <= h <= 1024):
        raise Fail("size out of range")
    return w, h


def cmd_screen(link, a):
    host, port, peer = target(link, a.who, a.plain)
    if peer is None and not a.plain:
        raise Fail("this computer is not paired with %s, and a device shows its screen only to paired ones: purrlink pair %s" % (a.who, a.who))
    w, h = parse_size(a.size)
    if a.gpu and a.extend:
        raise Fail("--extend or --gpu, not both")
    screen = Screen(link, host, port, peer, w, h, mode=MODE_GPU if a.gpu else MODE_EXTEND if a.extend else 0)
    screen.open()
    print("Connected to %s:%d%s." % (host, port, " (encrypted)" if peer else " (not encrypted: this computer is not paired with it)"))
    if a.shot:
        steps = [tuple(int(v) for v in t.split(",")) for t in a.tap or []]
        def settle(seconds):
            end = time.monotonic() + seconds
            while time.monotonic() < end:
                screen.step()
        settle(a.seconds)
        for x, y in steps:
            screen.tap(x, y)
            settle(a.seconds)
        with open(a.shot, "wb") as f:
            f.write(screen.picture()[1] if a.gpu else screen.png())      # a secondary GPU's picture is its tree, saved as JSON
        print("Saved %s after %d frames." % (a.shot, screen.frames))
        screen.stream.send(T_BYE, b"\0")
        screen.stream.close()
        return
    view_in_browser(screen, a.port)


def view_in_browser(screen, port):
    """Serves an open screen to a browser on this computer only, until Ctrl+C."""
    token = secrets.token_urlsafe(18)
    try:
        server = web_server(screen, port, token)
    except OSError as e:
        raise Fail("port %d is in use (--port): %s" % (port, e)) from None
    thread = threading.Thread(target=screen.run, daemon=True)
    thread.start()
    print("Open  http://127.0.0.1:%d/?t=%s\nCtrl+C ends it." % (port, token))
    try:
        server.serve_forever(poll_interval=0.2)
    except KeyboardInterrupt:
        print()
    finally:
        screen.stop()
        thread.join(timeout=5)
        server.server_close()


def cmd_admin(link, a):
    host, port, peer = target(link, a.who)
    if peer is None:
        raise Fail("remote sign-in needs pairing first (purrlink.py pair %s)" % a.who)
    w, h = parse_size(a.size)
    screen = AdminScreen(link, host, port, peer, w, h)
    user = a.user or input("Administrator account: ").strip()
    try:
        screen.sign_in(user, getpass.getpass("Password (sent only to %s, encrypted): " % a.who), lambda line: print(line, flush=True))
        print("The device is yours.")
        view_in_browser(screen, a.port)
    except KeyboardInterrupt:
        print("\nEnded.")
    finally:
        screen.end()


class RemoteShell:
    """The device's command line over the encrypted stream (RemoteDisplay/SPEC.md section 4a)."""

    def __init__(self, link, host, port, peer, size=(320, 240)):
        if peer is None:
            raise Fail("a shell needs pairing first (purrlink.py pair NAME)")
        self.stream = Stream(link, host, port, peer, timeout=130)
        self.stream.send(T_HELLO, hello(size[0], size[1], CAP_SHELLONLY))
        typ, body = self.stream.recv()
        if typ == T_ERROR:
            raise device_error(body)
        if typ != T_WELCOME:
            raise Fail("unexpected answer (type 0x%02x)" % typ)
        self._stop = threading.Event()
        threading.Thread(target=self._keepalive, daemon=True).start()

    def _keepalive(self):
        """The device drops a shell that says nothing for a minute, and a person takes longer than that to think."""
        while not self._stop.wait(20):
            try:
                self.stream.send(T_PING, bytes(4))
            except (OSError, ConnectionError):
                return

    def login(self, user, password):
        u, p = user.encode(), password.encode()
        if not 0 < len(u) <= 24 or len(p) > 64:
            raise Fail("name or password too long")
        self.stream.send(T_SHELL, bytes([1, len(u)]) + u + bytes([len(p)]) + p)
        while True:
            typ, body = self.stream.recv()
            if typ == T_SHELL and body[:1] == b"\x02":
                return body[1:2] == b"\x01", body[2:].rstrip(b"\0").decode("utf-8", "replace")
            if typ in (T_BYE, T_ERROR):
                raise Fail("the device ended the session")

    def run(self, line, out):
        data = line.encode("utf-8", "replace")[:200]
        self.stream.send(T_SHELL, b"\x03" + data)
        while True:
            typ, body = self.stream.recv()
            if typ == T_SHELL and body[:1] == b"\x04":
                out(clean(body[1:]))
            elif typ == T_SHELL and body[:1] == b"\x05":
                return
            elif typ == T_SHELL and body[:1] == b"\x02":
                raise Fail("signed out: " + body[2:].decode("utf-8", "replace"))
            elif typ in (T_BYE, T_ERROR):
                raise Fail("the device ended the session")

    def close(self):
        self._stop.set()
        try:
            self.stream.send(T_SHELL, b"\x06")
        except (OSError, ConnectionError):
            pass                                  # already gone
        finally:
            self.stream.close()


def clean(data):
    """Text from a device: printable characters and new lines only, so it cannot drive this terminal (SPEC.md 4a, rule e)."""
    return "".join(chr(c) if 32 <= c < 127 or c in (9, 10) else "?" if c >= 128 else "" for c in data.rstrip(b"\0"))


def cmd_shell(link, a):
    host, port, peer = target(link, a.who)
    if peer is None:
        raise Fail("the command line is only for paired devices: purrlink pair %s" % a.who)
    sh = RemoteShell(link, host, port, peer)
    try:
        user = a.user or input("Account on the device: ").strip()
        ok, text = sh.login(user, getpass.getpass("Password: "))
        print(text)
        if not ok:
            raise Fail("not signed in")
        print("Type commands; 'exit' leaves.")
        while True:
            try:
                line = input("%s> " % user)
            except (EOFError, KeyboardInterrupt):
                print()
                break
            if line.strip() in ("exit", "logout"):
                break
            if line.strip():
                sh.run(line, lambda t: print(t, end="", flush=True))
    finally:
        sh.close()


# ------------------------------------------------------------------ remote setup of a node (the wizard of Modules/proximity/purr_rsetup.c)

NOW = ctypes.CFUNCTYPE(ctypes.c_uint32, ctypes.c_void_p)
SLEEP = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_uint32)
SEND = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_uint8, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
RECV = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
TEXT = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_char), ctypes.c_int, ctypes.c_bool)
CHOICE = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p)
STATUS = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_char_p)
WIFI = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.POINTER(ctypes.c_char), ctypes.POINTER(ctypes.c_char))


class SetupLinkT(ctypes.Structure):
    _fields_ = [("now_ms", NOW), ("sleep_ms", SLEEP), ("send", SEND), ("recv", RECV)]


class SetupUiT(ctypes.Structure):
    _fields_ = [("text", TEXT), ("choice", CHOICE), ("status", STATUS), ("wifi", WIFI)]


class SetupT(ctypes.Structure):
    _fields_ = [("link", ctypes.POINTER(SetupLinkT)), ("ui", ctypes.POINTER(SetupUiT)), ("ctx", ctypes.c_void_p),
                ("ack_wait_ms", ctypes.c_uint32), ("needs_wait_ms", ctypes.c_uint32), ("pause_ms", ctypes.c_uint32)]


def put_text(buf, cap, value):
    data = value.encode("utf-8", "replace")[:cap - 1] + b"\0"
    ctypes.memmove(buf, data, len(data))


def run_setup(link, peer, ask_text, ask_choice, say, ask_wifi, waits=(0, 0, 0)):
    """The shared wizard with these four questions. 0 when the node was set up."""
    def now(_):
        return int(time.monotonic() * 1000) & 0xFFFFFFFF

    def sleep(_, ms):
        time.sleep(ms / 1000.0)

    def send(_, ident, ch, data, n):
        return link.send(bytes(ident[:8]), ch, ctypes.string_at(data, n))

    def recv(_, ident, ch, buf, cap):
        got = link.recv(bytes(ident[:8]))
        if got is None:
            return 0
        ch[0] = got[0]
        data = got[1][:cap]
        ctypes.memmove(buf, data, len(data))
        return len(data)

    def text(_, title, prompt, out, cap, secret):
        value = ask_text(title.decode(), prompt.decode(), bool(secret))
        if value is None:
            return False
        put_text(out, cap, value)
        return True

    def choice(_, title, prompt, sub, yes, no):
        return 1 if ask_choice(title.decode(), prompt.decode(), (sub or b"").decode(), yes.decode(), no.decode()) else 0

    def status(_, title, line1, line2):
        say(title.decode(), line1.decode("utf-8", "replace"), line2.decode("utf-8", "replace"))

    def wifi(_, ssid, password):
        got = ask_wifi()
        if got is None:
            return False
        put_text(ssid, 33, got[0])
        put_text(password, 65, got[1])
        return True

    lt = SetupLinkT(NOW(now), SLEEP(sleep), SEND(send), RECV(recv))
    ui = SetupUiT(TEXT(text), CHOICE(choice), STATUS(status), WIFI(wifi))
    r = SetupT(ctypes.pointer(lt), ctypes.pointer(ui), None, *waits)
    link.lib.purr_rsetup_run.argtypes = [ctypes.POINTER(SetupT), ctypes.c_char_p, ctypes.c_char_p]
    return link.lib.purr_rsetup_run(ctypes.byref(r), peer.ident, peer.label.encode())



def terminal_wait(link, ident, kinds, seconds, keep=None):
    """The next terminal frame of one of these kinds, or None. Share-channel messages met on the way go to keep (a node says how an update ended)."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        got = link.recv(ident)
        if got is None:
            time.sleep(0.05)
        elif got[0] == CH_TERMINAL and got[1] and got[1][0] in kinds:
            return got[1]
        elif got[0] == CH_SHARE and keep is not None:
            keep.append(got[1])
    return None


def ask_account(user, label):
    user = (user or input("Account on %s: " % label).strip()).encode()
    password = getpass.getpass("Password (sent only to %s, encrypted): " % label).encode()
    if not (0 < len(user) < 24 and 0 < len(password) <= 64):
        raise Fail("an account name and a password are needed")
    return user, password


def node_sign_in(link, ident, user, password, keep=None):
    """Signs in to the device's command line over an open session; returns what it says."""
    link.send(ident, CH_TERMINAL, bytes([1, len(user)]) + user + bytes([len(password)]) + password)
    r = terminal_wait(link, ident, (2,), 30.0, keep)
    if r is None or len(r) < 2:
        raise Fail("no answer to the sign-in (a device with a screen answers only after: settings set remote.shell on)")
    if not r[1]:
        raise Fail(clean(r[2:]) or "refused")
    return clean(r[2:])


def read_system(path, subtype):
    """A signed system package made for one slot: its header, what it carries, and the header's name and version."""
    with open(path, "rb") as f:
        data = f.read(2 * 1024 * 1024)
    if len(data) < 173 or data[:4] != b"RRUP" or data[9] != 3 or data[11] != subtype:
        raise Fail("'%s' is not a %s package" % (path, "kernel" if subtype == MOD_KERNEL else "loader"))
    start, size = int.from_bytes(data[69:73], "little"), int.from_bytes(data[73:77], "little")     # purr_image_header_t
    version = data[45:57].split(b"\0")[0][:11]
    payload = data[start:start + size]
    if size == 0 or len(payload) != size:
        raise Fail("'%s' is cut short" % path)
    return data[:173], payload, data[13:45].split(b"\0")[0][:31], version


def system_update(kernel_path, loader_path):
    """(package, name, version): both signatures, then the one system they are for."""
    khdr, kbody, name, version = read_system(kernel_path, MOD_KERNEL)
    lhdr, lbody, _, lversion = read_system(loader_path, MOD_LOADER)
    if kbody != lbody or version != lversion:
        raise Fail("the two packages are not the same system: make both from one build")
    return lhdr + khdr + kbody, name, version


def cmd_update(link, a):
    """Gives a node a new system over the link (plan9.md "Node updates"). The node tries it once and keeps it only when its administrator signs in to it."""
    package, name, version = system_update(a.kernel, a.loader)
    fresh = []                                               # links opened here after the node restarted

    def reach(ln, seconds):
        p = ln.wait_for(a.who, seconds=seconds, need_ip=True)
        if p is None or not p.paired or not p.ip:
            raise Fail("'%s' is not a paired device in range" % a.who)
        if not ln.connect(p.ident, seconds=30.0):
            raise Fail("no session with %s" % p.label)
        return p, bytes(p.ident[:8])

    def result(ln, ident, inbox, seconds, kinds=(SHARE_RESULT,)):
        end = time.monotonic() + seconds
        while True:
            while inbox:
                m = inbox.pop(0)
                if len(m) >= 2 and m[0] in kinds:
                    return m[0], m[1], clean(m[2:])
            got = ln.recv(ident)
            if got is not None and got[0] == CH_SHARE:
                inbox.append(got[1])
                continue
            if time.monotonic() > end:
                return None
            time.sleep(0.01)

    p, ident = reach(link, 15.0)
    label = p.label
    user, password = ask_account(a.user, label)
    inbox = []
    node_sign_in(link, ident, user, password, inbox)
    old = result(link, ident, inbox, 2.0)
    if old is not None:
        print("About the update before: %s" % old[2])

    def send(msg):
        end = time.monotonic() + 30
        while link.send(ident, CH_SHARE, msg) != 0:          # one at a time: the next goes when the node has taken the last
            if time.monotonic() > end:
                raise Fail("%s stopped taking data" % label)
            time.sleep(0.005)

    sent = False
    try:
        send(bytes([SHARE_OFFER, SHARE_KIND_SYSTEM]) + len(package).to_bytes(4, "little") + bytes([len(name)]) + name + bytes([len(version)]) + version)
        r = result(link, ident, inbox, 15.0, (SHARE_ANSWER, SHARE_RESULT))
        if r is None:
            raise Fail("no answer from %s: does its system take updates?" % label)
        if r[1] != 0:
            raise Fail("%s: %s" % (label, r[2] or "refused"))
        for off in range(0, len(package), SYSTEM_CHUNK):
            send(bytes([SHARE_DATA]) + off.to_bytes(4, "little") + package[off:off + SYSTEM_CHUNK])
            early = result(link, ident, inbox, 0)
            if early is not None:
                raise Fail("%s: %s" % (label, early[2] or "stopped"))
            if off % (SYSTEM_CHUNK * 32) == 0 or off + SYSTEM_CHUNK >= len(package):
                print("\r%d of %d KB" % ((min(off + SYSTEM_CHUNK, len(package)) + 1023) // 1024, (len(package) + 1023) // 1024), end="", flush=True)
        print("\nSent. %s is checking it..." % label)
        r = result(link, ident, inbox, 120.0)
        if r is None:
            raise Fail("no answer from %s after sending: it keeps its old system unless it says otherwise" % label)
        if r[1] != 0:
            raise Fail("%s: %s" % (label, r[2] or "refused"))
        sent = True
        print("%s: %s" % (label, r[2]))
    finally:
        if not sent:
            link.send(ident, CH_SHARE, bytes([SHARE_CANCEL]))

    end = time.monotonic() + a.wait
    link.close()                                             # the node restarts: the next session is made from nothing
    told = False
    try:
        while time.monotonic() < end:
            time.sleep(3)
            if fresh:
                fresh.pop().close()
            ln = Link(a.state, a.link_port, a.peer, getattr(a, "library", None), broadcast=not a.only_peers)
            fresh.append(ln)
            try:
                p, ident = reach(ln, 10.0)
                inbox = []
                node_sign_in(ln, ident, user, password, inbox)
            except Fail:
                continue
            r = result(ln, ident, inbox, 30.0, (SHARE_RESULT, SHARE_ANSWER))
            if r is None:
                continue                                     # it restarted meanwhile: sign in to what came up
            if r[0] == SHARE_ANSWER:                         # the system on trial is copying itself into place; only the next one can say it held
                if not told:
                    print("%s: %s" % (label, r[2]))
                    told = True
                time.sleep(8)
                continue
            if r[1] != 0:
                raise Fail("%s: %s" % (label, r[2]))
            print("%s: %s" % (label, r[2]))
            return
        raise Fail("no word from %s: unless it was signed in to, it goes back to its old system after 10 minutes" % label)
    finally:
        for ln in fresh:
            ln.close()


def cmd_node(link, a):
    """A paired device's command line over the encrypted link (plan9.md "Node sessions", plan1.md "Remote"): sign in, then type commands. A node takes one of its
    administrators; a device with a screen answers only with remote.shell on, unlocked, for the account signed in there. Only a paired device reaches either."""
    p = link.wait_for(a.who, need_ip=True)
    if p is None or not p.paired or not p.ip:
        raise Fail("'%s' is not a paired device in range" % a.who)
    if not link.connect(p.ident, seconds=30.0):                 # a node answers slowly: it does the key exchange in software
        raise Fail("no session with %s" % p.label)
    ident = bytes(p.ident[:8])

    def wait_frame(kinds, seconds):
        return terminal_wait(link, ident, kinds, seconds)

    user, password = ask_account(a.user, p.label)
    inbox = []
    welcome_text = node_sign_in(link, ident, user, password, inbox)
    print(welcome_text)
    end = time.monotonic() + 1.0                            # a node says how its last update ended, right after the sign-in
    while time.monotonic() < end:
        got = link.recv(ident)
        if got is not None and got[0] == CH_SHARE:
            inbox.append(got[1])
        time.sleep(0.05)
    for m in inbox:
        if len(m) >= 2 and m[0] == SHARE_RESULT:
            print("Note: %s" % clean(m[2:]))
    print("Type commands; 'exit' leaves.")
    while True:
        try:
            line = input("%s> " % p.label).strip()
        except (EOFError, KeyboardInterrupt):
            print()
            break
        if line in ("exit", "quit"):
            break
        if not line:
            continue
        link.send(ident, CH_TERMINAL, bytes([3]) + line.encode()[:200])
        while True:
            f = wait_frame((2, 4, 5), 125.0)
            if f is None:
                print("(no answer)")
                break
            if f[0] == 2:                                       # refused: the sign-in ended there (idle, locked, switched off, a new connection)
                link.send(ident, CH_TERMINAL, bytes([6]))
                raise Fail(clean(f[2:]) or "signed out")
            if f[0] == 5:
                break
            print(clean(f[1:]), end="", flush=True)             # the node's text, with control characters removed
    link.send(ident, CH_TERMINAL, bytes([6]))

def share_kind(data):
    """PURR_SHARE_KIND_* by the package header (image type, then the module subtype), as the device reads it; 0 for anything else."""
    if len(data) < 173 or data[:4] != b"RRUP":
        return 0
    itype, sub = data[9], data[11]
    if itype == 4:
        return SHARE_KIND_APP
    return {11: SHARE_KIND_THEME, 5: SHARE_KIND_DRIVER}.get(sub, 0) if itype == 3 else 0


def cmd_send(link, a):
    """Hands a signed app package to a paired device, which checks it and asks its user before installing (plan1.md "Status 2026-12-23"). Open "Receive an app" there first."""
    with open(a.file, "rb") as f:
        data = f.read(SHARE_MAX + 1)
    if not 173 <= len(data) <= SHARE_MAX or data[:4] != b"RRUP":
        raise Fail("'%s' is not a PURR package of 512 KB at most" % a.file)
    kind_of = share_kind(data)
    if not kind_of:
        raise Fail("only apps, themes and drivers can be sent")
    name = data[13:45].split(b"\0")[0][:31]              # what the header says, for the device's "Receiving" line
    version = data[45:57].split(b"\0")[0][:11]
    p = link.wait_for(a.who, need_ip=True)
    if p is None or not p.paired or not p.ip:
        raise Fail("'%s' is not a paired device in range" % a.who)
    if not link.connect(p.ident, seconds=30.0):
        raise Fail("no session with %s" % p.label)
    ident = bytes(p.ident[:8])

    def send(msg):
        end = time.monotonic() + 30
        while link.send(ident, CH_SHARE, msg) != 0:     # one at a time: the next goes when the device has taken the last
            if time.monotonic() > end:
                raise Fail("%s stopped taking data" % p.label)
            time.sleep(0.01)

    def reply(kind, seconds):
        end = time.monotonic() + seconds
        while True:
            got = link.recv(ident)
            if got is not None and got[0] == CH_SHARE and len(got[1]) >= 2 and got[1][0] in (kind, SHARE_RESULT):
                return got[1][0], got[1][1], clean(got[1][2:])
            if time.monotonic() > end:
                return None
            time.sleep(0.01)

    finished = False
    try:
        send(bytes([SHARE_OFFER, kind_of]) + len(data).to_bytes(4, "little") + bytes([len(name)]) + name + bytes([len(version)]) + version)
        r = reply(SHARE_ANSWER, 15.0)
        if r is None:
            raise Fail("no answer: open Settings, Connectivity, Receive an app on %s" % p.label)
        if r[1] != 0:
            raise Fail("%s: %s" % (p.label, r[2] or "refused"))
        for off in range(0, len(data), SHARE_CHUNK):
            send(bytes([SHARE_DATA]) + off.to_bytes(4, "little") + data[off:off + SHARE_CHUNK])
            early = reply(SHARE_RESULT, 0)                   # given up over there
            if early is not None:
                raise Fail("%s: %s" % (p.label, early[2] or "stopped"))
            print("\r%d of %d KB" % ((min(off + SHARE_CHUNK, len(data)) + 1023) // 1024, (len(data) + 1023) // 1024), end="", flush=True)
        print("\nSent. Waiting for the answer on %s..." % p.label)
        r = reply(SHARE_RESULT, 150.0)                        # a person has a minute to answer, then it installs
        if r is None:
            raise Fail("no answer from %s" % p.label)
        if r[1] != 0:
            raise Fail("not installed: %s" % (r[2] or "refused"))
        finished = True
    finally:
        if not finished:                                  # given up here: the device drops what it was waiting for
            link.send(ident, CH_SHARE, bytes([SHARE_CANCEL]))
    print("Installed on %s." % p.label)


def free_path(folder, name):
    """folder/name.cat, or name-1.cat and so on: an existing file is never overwritten."""
    for n in range(1000):
        path = os.path.join(folder, "%s%s.cat" % (name, "-%d" % n if n else ""))
        if not os.path.exists(path):
            return path
    raise Fail("too many files named %s in %s" % (name, folder))


def cmd_receive(link, a):
    """Takes an app a paired device sends (there: Settings, Connectivity, Send an app) and saves the package. Nothing is installed or run here."""
    os.makedirs(a.out, exist_ok=True)

    def reply(ident, kind, code, text=""):
        msg = bytes([kind, code]) + text.encode()[:60]
        end = time.monotonic() + 10
        while link.send(ident, CH_SHARE, msg) != 0 and time.monotonic() < end:
            time.sleep(0.01)

    print("This computer is %s. On the device: Settings, Connectivity, Send an app." % link.me()[1])
    offer, data = None, bytearray()                             # offer: (id, the sender's name, size, app name, version)
    end = time.monotonic() + a.seconds
    while time.monotonic() < end:
        idle = True
        for p in link.paired():
            ident = bytes(p.ident[:8])
            if offer is not None and ident != offer[0]:
                continue                                        # one at a time: the others wait
            got = link.recv(ident)
            if got is None or got[0] != CH_SHARE or not got[1]:
                continue
            idle, msg = False, got[1]
            if msg[0] == SHARE_OFFER and len(msg) >= 8 and msg[1] in SHARE_KINDS:
                size, n = int.from_bytes(msg[2:6], "little"), msg[6]
                name, version = msg[7:7 + n].decode("ascii", "replace"), clean(msg[8 + n:])
                if not 173 <= size <= SHARE_MAX:
                    reply(ident, SHARE_ANSWER, SHARE_TOO_BIG, "too big: 512 KB at most")
                    continue
                if not re.fullmatch(r"[A-Za-z0-9_-]{1,31}", name):
                    reply(ident, SHARE_ANSWER, SHARE_REFUSED, "not an app name")
                    continue
                offer, data = (ident, p.label, size, name, version), bytearray()
                reply(ident, SHARE_ANSWER, SHARE_OK)
                print("Receiving %s %s from %s (%d KB)..." % (name, version, p.label, (size + 1023) // 1024))
                end = time.monotonic() + 30
            elif offer is None:
                continue
            elif msg[0] == SHARE_CANCEL:
                raise Fail("cancelled on %s" % offer[1])
            elif msg[0] == SHARE_DATA and len(msg) > 5:
                if int.from_bytes(msg[1:5], "little") != len(data) or len(data) + len(msg) - 5 > offer[2]:
                    reply(ident, SHARE_RESULT, SHARE_FAILED, "the data came out of order")
                    raise Fail("the data came out of order")
                data += msg[5:]
                end = time.monotonic() + 30
                if len(data) < offer[2]:
                    continue
                if data[:4] != b"RRUP":
                    reply(ident, SHARE_RESULT, SHARE_REFUSED, "not a PURR package")
                    raise Fail("what came is not a PURR package")
                path = free_path(a.out, offer[3])
                with open(path, "xb") as f:
                    f.write(data)
                reply(ident, SHARE_RESULT, SHARE_OK, "saved on the computer")
                time.sleep(0.5)                                 # let the link deliver that before the program ends
                print("Saved %s. Its signature has not been checked: purrstrap keys verify does that." % path)
                return
        if idle:
            time.sleep(0.01)
    raise Fail("nothing came" if offer is None else "%s stopped sending" % offer[1])


def cmd_setup(link, a):
    p = link.wait_for(a.who, need_ip=True)              # a saved pairing is listed before the device is heard: without its address no session can start
    if p is None or not p.ip:
        raise Fail("'%s' was not heard" % a.who)
    if not p.paired:
        link.call("pxs_option", OPT_PAIR_WINDOW, 120)
        print("Pairing with %s first (press the button on the node when it shows the code)." % p.label)
        link.call("pxs_pair", p.ident)
        if not answer_pairing(link, 45):
            raise Fail("not paired")
    if not link.connect(p.ident):
        raise Fail("no session with %s" % p.label)

    def ask_text(title, prompt, secret):
        try:
            return getpass.getpass(prompt + ": ") if secret else input(prompt + ": ")
        except (EOFError, KeyboardInterrupt):
            print()
            return None

    def ask_choice(title, prompt, sub, yes, no):
        return confirm("%s %s(%s: y, %s: n)" % (prompt, sub + " " if sub else "", yes, no))

    def ask_wifi():
        ssid = input("Wi-Fi network for the node (empty to skip): ").strip()
        return (ssid, getpass.getpass("Wi-Fi password: ")) if ssid else None

    rc = run_setup(link, p, ask_text, ask_choice, lambda t, a1, a2: print("-- %s %s" % (a1, a2)), ask_wifi)
    print("Set up." if rc == 0 else "Setup ended before it finished.")


def cmd_wifi(link, a):
    p = link.wait_for(a.who, need_ip=True)
    if p is None or not p.paired or not p.ip:
        raise Fail("'%s' is not a paired device in range" % a.who)
    if not link.connect(p.ident):
        raise Fail("no session with %s" % p.label)
    password = getpass.getpass("Password of %s (sent only to %s, encrypted): " % (a.ssid, p.label))
    if link.call("pxs_share_wifi", p.ident, a.ssid.encode(), password.encode()) != 0:
        raise Fail("could not send it")
    time.sleep(1.5)
    print("Sent. %s saves the network and says who added it." % p.label)


def main(argv=None):
    ap = argparse.ArgumentParser(prog="purrlink", description=__doc__.split("\n\n")[0])
    ap.add_argument("--state", help="where this computer keeps its key and paired devices (default ~/.config/purrlink)")
    ap.add_argument("--peer", action="append", default=[], metavar="IP[:PORT]", help="also look for a device at this address (a broadcast cannot reach it)")
    ap.add_argument("--link-port", type=int, default=LINK_PORT, help="UDP port to listen on (0: any)")
    ap.add_argument("--only-peers", action="store_true", help="announce this computer only to the --peer addresses, not to the whole network")
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("nearby"); s.add_argument("--seconds", type=float, default=3); s.set_defaults(fn=cmd_nearby)
    s = sub.add_parser("paired"); s.set_defaults(fn=cmd_paired)
    s = sub.add_parser("forget"); s.add_argument("who"); s.set_defaults(fn=cmd_forget)
    s = sub.add_parser("pair"); s.add_argument("who"); s.add_argument("--seconds", type=float, default=8); s.add_argument("--yes", action="store_true", default=None, help="accept without asking (tests)"); s.set_defaults(fn=cmd_pair)
    s = sub.add_parser("wait"); s.add_argument("--seconds", type=float, default=120); s.add_argument("--yes", action="store_true", default=None, help="accept without asking (tests)"); s.set_defaults(fn=cmd_wait)
    s = sub.add_parser("screen"); s.add_argument("who"); s.add_argument("--port", type=int, default=8787); s.add_argument("--size", default="320x240")
    s.add_argument("--extend", action="store_true", help="a second screen instead of a mirror");
    s.add_argument("--gpu", action="store_true", help="a second screen drawn here from its description, not from pixels"); s.add_argument("--plain", action="store_true", help="do not use pairing (only an emulator with nothing paired accepts this)")
    s.add_argument("--shot", metavar="FILE.png"); s.add_argument("--tap", action="append", metavar="X,Y"); s.add_argument("--seconds", type=float, default=3); s.set_defaults(fn=cmd_screen)
    s = sub.add_parser("shell"); s.add_argument("who"); s.add_argument("--user"); s.set_defaults(fn=cmd_shell)
    s = sub.add_parser("admin", help="sign in to a paired device as its administrator and use it from here")
    s.add_argument("who"); s.add_argument("--user"); s.add_argument("--port", type=int, default=8787); s.add_argument("--size", default="320x240"); s.set_defaults(fn=cmd_admin)
    s = sub.add_parser("setup"); s.add_argument("who"); s.set_defaults(fn=cmd_setup)
    s = sub.add_parser("node", help="a paired device's command line over the link"); s.add_argument("who"); s.add_argument("--user"); s.set_defaults(fn=cmd_node)
    s = sub.add_parser("update", help="give a node a new system over the link")
    s.add_argument("who"); s.add_argument("kernel", help="the system signed as its kernel"); s.add_argument("loader", help="the same system signed as a loader")
    s.add_argument("--user"); s.add_argument("--wait", type=float, default=600, help="seconds to wait for the node to come back"); s.set_defaults(fn=cmd_update)
    s = sub.add_parser("wifi"); s.add_argument("who"); s.add_argument("ssid"); s.set_defaults(fn=cmd_wifi)
    s = sub.add_parser("receive", help="take an app a paired device sends and save its package")
    s.add_argument("--out", default="."); s.add_argument("--seconds", type=float, default=180); s.set_defaults(fn=cmd_receive)
    s = sub.add_parser("send", help="hand a signed app package to a paired device"); s.add_argument("who"); s.add_argument("file"); s.set_defaults(fn=cmd_send)
    a = ap.parse_args(argv)
    link = None
    try:
        link = Link(a.state, a.link_port, a.peer, broadcast=not a.only_peers)
        a.fn(link, a)
        return 0
    except Fail as e:
        print("purrlink: %s" % e, file=sys.stderr)
        return 1
    except (OSError, ConnectionError) as e:
        print("purrlink: %s" % e, file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print()
        return 130
    finally:
        if link is not None:
            link.close()


if __name__ == "__main__":
    sys.exit(main())
