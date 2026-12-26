#!/usr/bin/env python3
"""The Studio app's own logic (the C in PurrOS/main/studio, as the device runs it) against the real host helper over loopback. Python stands in only for the device's
sockets; the link's handshake and sealing are the link's C code. Keys are made for the test and thrown away; system builds are replaced by a quick stand-in
(the real build is purrstrap's, tested by its own tests); the app build runs for real when the Xtensa compiler is there. Needs gcc and ESP-IDF's cJSON."""
import ctypes
import glob
import json
import os
import secrets
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import studio_helper                                                              # noqa: E402
from studio_actions import Studio                                                 # noqa: E402
import purrlink                                                                   # noqa: E402
import test_studio                                                                # noqa: E402  (its key maker)

HELPER_PORT, STUDIO_PORT = 47842, 47843
BUILDING, SIGNING, PUBLISHING, PULLING, DONE_OK, DONE_FAILED, DONE_CANCELLED = range(1, 8)
FAILED = []


def check(ok, what):
    print("  %s  %s" % ("ok " if ok else "FAIL", what))
    if not ok:
        FAILED.append(what)


class QuickStudio(Studio):
    """The helper with a system build that takes a second: it prints what ninja prints and leaves a made-up binary."""
    slow = False

    def system_build(self, board, profile="full", flavor=""):
        out = self._out("purros.bin")
        script = ("for i in 1 2 3; do echo \"[$i/3] Building C object esp-idf/main/CMakeFiles/__idf_main.dir/file$i.c.obj\"; %s done; "
                  "printf '\\351' > \"$1\"; head -c 4095 /dev/urandom >> \"$1\"") % ("sleep 30;" if self.slow else "")
        return self._start("Build %s (%s)" % (board, profile), [{"argv": ["/bin/sh", "-c", script, "sh", out], "cwd": self.root}],
                           lambda: self._keep(out, kind="system", name="purros.bin", board=board, profile=profile))


def build_shim(where):
    idf = os.environ.get("IDF_PATH") or os.path.expanduser("~/esp/esp-idf-v5.3.5")
    cjson = os.path.join(idf, "components", "json", "cJSON")
    studio = os.path.join(ROOT, "PurrOS", "main", "studio")
    out = os.path.join(where, "libstudio_client.so")
    subprocess.run([os.environ.get("CC", "gcc"), "-std=gnu11", "-O1", "-g", "-shared", "-fPIC", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                    "-fno-sanitize-recover=all", "-I", studio, "-I", cjson, os.path.join(HERE, "client_shim.c"), os.path.join(studio, "purr_studio_app.c"),
                    os.path.join(studio, "purr_studio_wire.c"), os.path.join(cjson, "cJSON.c"), "-o", out], check=True)
    return out


class Device:
    """The C client with Python doing what the device's platform code does: the socket, and the link's seal and open."""

    def __init__(self, lib_path, link, peer):
        self.link, self.peer = link, peer
        self.lib = ctypes.CDLL(lib_path)
        SEAL = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
        SEND = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
        self.seal_cb, self.open_cb, self.send_cb = SEAL(self._seal), SEAL(self._open), SEND(self._send)
        self.lib.shim_init(self.seal_cb, self.open_cb, self.send_cb)
        self.lib.shim_state.restype = ctypes.c_void_p
        self.lib.shim_free.argtypes = [ctypes.c_void_p]
        self.lib.shim_feed.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_uint32]
        self.lib.shim_build_system.argtypes = [ctypes.c_char_p, ctypes.c_uint, ctypes.c_char_p, ctypes.c_char_p]
        self.lib.shim_build_app.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
        self.sock = self.handle = None
        self.heard = []                                         # every state seen, to check the passphrase is never in one

    def connect(self):
        hello1 = ctypes.create_string_buffer(152)
        with self.link.lock:
            self.handle = self.link.lib.pxs_stream_start(self.peer.ident, hello1, len(hello1))
        assert self.handle >= 1
        self.sock = socket.create_connection(("127.0.0.1", HELPER_PORT), timeout=20)
        self.sock.sendall(b"PRS1" + hello1.raw)
        reply = b""
        while len(reply) < 144:
            part = self.sock.recv(144 - len(reply))
            if not part:
                raise ConnectionError("refused")
            reply += part
        with self.link.lock:
            assert self.link.lib.pxs_stream_finish(self.handle, reply, 144) == 0
        assert self.lib.shim_connected(self.now()) == 0

    def now(self):
        return int(time.monotonic() * 1000) & 0xFFFFFFFF

    def _seal(self, ctx, pt, n, out, cap):
        data = ctypes.string_at(pt, n)
        buf = ctypes.create_string_buffer(cap)
        with self.link.lock:
            r = self.link.lib.pxs_stream_seal(self.handle, 0, data, n, buf, cap)
        if r > 0:
            ctypes.memmove(out, buf, r)
        return r

    def _open(self, ctx, rec, n, pt, cap):
        data = ctypes.string_at(rec, n)
        ch, buf = ctypes.create_string_buffer(1), ctypes.create_string_buffer(cap)
        with self.link.lock:
            r = self.link.lib.pxs_stream_open(self.handle, data, n, ch, buf, cap)
        if r > 0:
            ctypes.memmove(pt, buf, r)
        return r

    def _send(self, ctx, data, n):
        try:
            self.sock.sendall(ctypes.string_at(data, n))
            return 0
        except OSError:
            return -1

    def state(self):
        p = self.lib.shim_state()
        text = ctypes.string_at(p).decode()
        self.lib.shim_free(p)
        self.heard.append(text)
        return json.loads(text)

    def pump(self, until, seconds=60):
        """Reads from the helper until `until(state)` is true."""
        end = time.monotonic() + seconds
        self.sock.settimeout(0.2)
        while True:
            s = self.state()
            if until(s):
                return s
            if time.monotonic() > end:
                raise AssertionError("did not happen: %s" % json.dumps(s)[:600])
            try:
                data = self.sock.recv(1500)                      # small pieces, so records arrive split
            except socket.timeout:
                assert self.lib.shim_tick(self.now()) == 0
                continue
            assert data, "the helper hung up"
            assert self.lib.shim_feed(data, len(data), self.now()) == 0, "the client refused what the helper sent"


def main():
    d = tempfile.mkdtemp(prefix="purr-studio-client-")
    password = "test-\"quoted\\-" + secrets.token_hex(8)             # quotes and a backslash go through JSON
    keys, dev, log = os.path.join(d, "keys"), os.path.join(d, "dev"), []
    helper = fake = None
    try:
        test_studio.make_keys(keys, password)
        studio = QuickStudio(ROOT, dev, keys, os.path.join(d, "out"), trust_file=os.path.join(keys, "purr_default_keys.c"))
        lib = purrlink.build_library()
        other = os.path.join(d, "second.so")
        shutil.copy(lib, other)
        helper = studio_helper.Helper(studio, os.path.join(d, "helper"), HELPER_PORT, lib, log=log.append)
        threading.Thread(target=helper.serve, daemon=True).start()
        fake = purrlink.Link(os.path.join(d, "fake"), STUDIO_PORT, ["127.0.0.1:%d" % HELPER_PORT], other, name="Studio", broadcast=False, local_only=True)
        peer = fake.wait_for(helper.link.me()[1], seconds=10)
        answered = []
        t = threading.Thread(target=lambda: answered.append(helper.pair(30, yes=True)), daemon=True)
        t.start()
        time.sleep(0.3)
        fake.call("pxs_option", purrlink.OPT_PAIR_WINDOW, 60)
        fake.call("pxs_pair", peer.ident)
        ok = purrlink.answer_pairing(fake, 30, True)
        t.join(timeout=40)
        check(ok and answered == [True], "they pair")

        shim = build_shim(d)
        dv = Device(shim, fake, fake.paired()[0])
        dv.connect()
        s = dv.pump(lambda s: s["have_status"])
        check(s["ready"] and s["host"] == "linux" and s["computer"] and s["branch"] and s["commit"], "it connects and learns what the computer has")
        check("surfdemo" in s["apps"] and "studio" in s["boards"] and {(k["name"], k["id"]) for k in s["keys"]} == {("boot", 8), ("developer", 7)}
              and s["keys_dir"] == "keys", "apps, boards, key names and the keys folder's name arrive")

        check(dv.lib.shim_build_system(b"tdeck_plus", 1, b"1.3", password.encode()) != 0 and "1.3.0" in dv.state()["error"], "a short version is refused")
        check(dv.lib.shim_build_system(b"tdeck_plus", 7, b"9.9.9", password.encode()) == 0, "three parts start")
        s = dv.state()
        check(s["title"] == "Kernel, Broken Kitty and KittenOS for T-Deck Plus, 9.9.9" and s["phase"] == BUILDING and not s["pass_empty"], "the title and the phase")
        s = dv.pump(lambda s: s["phase"] == PUBLISHING)
        check("[3/3] file3.c" in s["lines"] and s["prog_total"] == 3, "build lines are shortened and counted")
        s = dv.pump(lambda s: not s["busy"], seconds=120)
        check(s["phase"] == DONE_OK and s["outcome"] == "Signed with key id 8 and published to the dev server.", "they are built, signed and published: %s" % s["outcome"])
        check(s["pass_empty"] == 1, "the passphrase is wiped")
        manifest = open(os.path.join(dev, "recovery", "recovery.manifest")).read()
        check(manifest.count("9.9.9") >= 3, "the dev server folder lists all three parts at 9.9.9")
        print("        the manifest: %s" % " ".join(manifest.split())[:400])

        check(dv.lib.shim_build_system(b"tdeck_plus", 1, b"9.9.8", b"wrong passphrase") == 0, "a wrong passphrase starts")
        s = dv.pump(lambda s: not s["busy"], seconds=120)
        check(s["phase"] == DONE_FAILED and s["pass_empty"] == 1 and "lines below" in s["outcome"], "and fails, wiped: %s" % s["outcome"])

        studio.slow = True
        check(dv.lib.shim_build_system(b"tdeck_plus", 1, b"9.9.7", password.encode()) == 0, "a long build starts")
        dv.pump(lambda s: s["job"] > 0)
        check(dv.lib.shim_cancel() == 0, "it is cancelled")
        check(dv.state()["phase"] == DONE_CANCELLED and dv.state()["pass_empty"] == 1, "cancelled, and the passphrase wiped at once")
        dv.pump(lambda s: studio.job.state != "running", seconds=30)
        check(studio.job.state == "cancelled", "the helper stopped the build")
        studio.slow = False

        if shutil.which("xtensa-esp32s3-elf-gcc") or glob.glob(os.path.expanduser("~/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin")):
            check(dv.lib.shim_build_app(b"surfdemo", password.encode()) == 0, "an app build starts")
            s = dv.pump(lambda s: not s["busy"], seconds=300)
            check(s["phase"] == DONE_OK and "key id 7" in s["outcome"] and s["pass_empty"] == 1, "an app is built, signed and published: %s" % s["outcome"])
            check(glob.glob(os.path.join(dev, "**", "surfdemo*"), recursive=True), "and it is in the dev server folder")
        else:
            print("  skip  no Xtensa compiler")

        dv.lib.shim_dropped()
        s = dv.state()
        check(not s["ready"] and s["pass_empty"] == 1, "a dropped connection is noticed")
        everything = "\n".join(dv.heard + log)
        check(password not in everything and "wrong passphrase" not in everything, "no passphrase in anything shown or logged")
    finally:
        if helper is not None:
            helper.close()
        if fake is not None:
            fake.close()
        shutil.rmtree(d, ignore_errors=True)
    print("%s" % ("ALL PASSED" if not FAILED else "%d FAILED" % len(FAILED)))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
