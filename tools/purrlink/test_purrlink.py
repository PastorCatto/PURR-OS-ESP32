#!/usr/bin/env python3
"""test_purrlink.py - two copies of the program on this computer: they pair (six digits), reconnect, and hand a Wi-Fi network over the encrypted session.
Nothing is sent to the network: both only announce themselves to each other on 127.0.0.1. Run: python3 tools/purrlink/test_purrlink.py"""
import ctypes
import json
import struct
import subprocess
import os
import shutil
import socket
import sys
import tempfile
import threading
import time
import types

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import purrlink  # noqa: E402

FAILED = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        FAILED.append(what)


def wait_for(cond, seconds=8.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        got = cond()
        if got:
            return got
        time.sleep(0.05)
    return cond()


class SceneNodeT(ctypes.Structure):
    _fields_ = [("id", ctypes.c_uint16), ("parent", ctypes.c_uint16), ("place", ctypes.c_uint16), ("kind", ctypes.c_uint8), ("flags", ctypes.c_uint8),
                ("x", ctypes.c_int16), ("y", ctypes.c_int16), ("w", ctypes.c_int16), ("h", ctypes.c_int16), ("bg", ctypes.c_uint16), ("bg_opa", ctypes.c_uint8),
                ("radius", ctypes.c_uint8), ("fg", ctypes.c_uint16), ("border", ctypes.c_uint16), ("border_w", ctypes.c_uint8), ("font", ctypes.c_uint8),
                ("image", ctypes.c_uint32), ("value", ctypes.c_uint16), ("text_len", ctypes.c_uint16), ("text", ctypes.c_char_p)]


def scene_tests(d):
    """The secondary GPU's tree: records written by the device's own code (purr_rdscene.c), read by purrlink."""
    so = os.path.join(d, "rdscene.so")
    source = os.path.join(purrlink.ROOT, "Modules", "vdisplay", "purr_rdscene.c")
    subprocess.run([os.environ.get("CC", "gcc"), "-shared", "-fPIC", "-Wall", "-Werror", source, "-o", so], check=True)
    c = ctypes.CDLL(so)

    def record(ident, parent, text, **more):
        n = SceneNodeT(id=ident, parent=parent, kind=1, x=-3, y=7, w=100, h=16, bg=0x1234, bg_opa=255, fg=0xFFFF, font=14, value=250, **more)
        raw = text.encode()
        n.text, n.text_len = raw, len(raw)
        out = ctypes.create_string_buffer(546)
        got = c.purr_scene_node_put(ctypes.byref(n), out, 546)
        assert got > 0
        return out.raw[:got]

    class Sent:
        def __init__(self):
            self.messages = []

        def send(self, typ, body):
            self.messages.append((typ, body))

    screen = purrlink.Screen(None, "host", 1, width=480, height=272, mode=purrlink.MODE_GPU)
    screen.stream = Sent()
    screen.handle(purrlink.T_SCENE, struct.pack("<HH", 480, 272))
    screen.handle(purrlink.T_NODE, record(1, 0, ""))
    screen.handle(purrlink.T_NODE, record(2, 1, "Wi-Fi \u00e9t\u00e9", radius=6, border_w=1))
    screen.handle(purrlink.T_NODE, record(3, 2, "inside"))
    screen.handle(purrlink.T_COMMIT, struct.pack("<I", 5))
    check(screen.stream.messages == [(purrlink.T_ACK, struct.pack("<I", 5))] and screen.frames == 1, "a commit is acknowledged")
    two = screen.nodes[2]
    check(two[:9] == [2, 1, 0, 1, 0, -3, 7, 100, 16] and two[9:] == [0x1234, 255, 6, 0xFFFF, 0, 1, 14, 250, "Wi-Fi \u00e9t\u00e9"], "a record from the device reads back")
    ctype, data = screen.picture()
    check(ctype == "application/json" and len(json.loads(data)["nodes"]) == 3, "the page is given the tree")
    screen.handle(purrlink.T_DROP, struct.pack("<H", 2))
    check(sorted(screen.nodes) == [1], "a drop takes what is inside with it")
    screen.handle(purrlink.T_NODE, record(4, 5, "x"))
    screen.handle(purrlink.T_NODE, record(5, 4, "y"))
    screen.handle(purrlink.T_DROP, struct.pack("<H", 4))
    check(sorted(screen.nodes) == [1], "a loop of parents is dropped and ends")

    good = record(1, 0, "ok")
    bad = [good[:-1], good + b"x", good[:33], b"\0\0" + good[2:], struct.pack("<H", 513) + good[2:], good[:2] + struct.pack("<H", 1) + good[4:],
           good[:6] + b"\x08" + good[7:], good[:7] + b"\x10" + good[8:], good[:34] + b"\xff\xfe", good[:34] + b"a\0"]
    refused = 0
    for body in bad:
        try:
            screen.handle(purrlink.T_NODE, body)
        except ConnectionError:
            refused += 1
    check(refused == len(bad), "records that are not records end the session (%d of %d)" % (refused, len(bad)))
    try:
        screen.handle(purrlink.T_SCENE, struct.pack("<HH", 320, 240))
        check(False, "a scene of another size")
    except ConnectionError:
        check(True, "a scene of another size")
    screen.handle(purrlink.T_SCENE, struct.pack("<HH", 480, 272))
    check(screen.nodes == {}, "a new scene starts over")

    browser = shutil.which("google-chrome") or shutil.which("chromium")
    if browser:                                  # the page draws a tree: run it as the browser would, with the server stood in for
        page = purrlink.PAGE.replace("__W3__", "960").replace("__W__", "320").replace("__H__", "240").replace("__TOKEN__", "t")
        tree = json.dumps({"nodes": [[1, 0, 0, 0, 0, 0, 0, 320, 240, 0, 255, 0, 0xFFFF, 0, 0, 14, 0, ""], [2, 1, 0, 1, 0, 8, 8, 200, 40, 0, 0, 0, 0xFFFF, 0, 0, 14, 0, "two\nlines"]]})
        fake = ('<script>let served=false;window.fetch=()=>{if(served)return new Promise(()=>{});served=true;return Promise.resolve({status:200,headers:{get:n=>'
                'n==="X-Version"?"1":n==="X-Status"?"drawn":n==="Content-Type"?"application/json":null},json:()=>Promise.resolve(%s)})};</script>' % tree)
        with open(os.path.join(d, "page.html"), "w") as f:
            f.write(page.replace("<canvas", fake + "<canvas", 1))
        r = subprocess.run([browser, "--headless=new", "--disable-gpu", "--no-first-run", "--user-data-dir=" + os.path.join(d, "chrome"), "--enable-logging=stderr",
                            "--virtual-time-budget=2000", "--dump-dom", "file://" + os.path.join(d, "page.html")], capture_output=True, text=True, timeout=90)
        check('<div id="s">drawn</div>' in r.stdout and "Uncaught" not in r.stderr, "the page draws a tree without a script error")


def admin_tests():
    """The administrator sign-in's messages (RemoteDisplay/SPEC.md 4c) against a stand-in device on a plain socket."""
    def serve(listener, how, got):
        c, _ = listener.accept()

        def rx():
            typ, _, _, n = struct.unpack("<BBHI", purrlink.recv_exact(c, 8))
            return typ, purrlink.recv_exact(c, n)

        def tx(typ, body=b""):
            c.sendall(struct.pack("<BBHI", typ, 0, 0, len(body)) + body)

        try:
            got["mode"] = rx()[1][-1]
            tx(purrlink.T_WELCOME, struct.pack("<BBBBHHHBBI", 1, 0, 0, 1, 320, 240, 4096, 1, 3, 1))
            got["ask"] = rx()
            if how == "refuse":
                tx(purrlink.T_ADMIN, b"\x02\x00wrong password\0")
                return
            tx(purrlink.T_ADMIN, b"\x02\x01warned\0")
            tx(purrlink.T_ADMIN, bytes([7, 1, 30]))
            if how == "cancel":
                tx(purrlink.T_ADMIN, bytes([7, 0, 0]))
                time.sleep(0.3)
                return
            tx(purrlink.T_ADMIN, bytes([7, 2, 0]))
            tx(purrlink.T_FILL, struct.pack("<HHHHH", 0, 0, 320, 240, 0x1234))
            tx(purrlink.T_PRESENT, struct.pack("<I", 7))
            got["after"] = []
            while True:
                got["after"].append(rx())
        except (ConnectionError, OSError):
            pass
        finally:
            c.close()

    link = types.SimpleNamespace(lock=threading.Lock())
    for how in ("refuse", "cancel", "accept"):
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen(1)
        got = {}
        thread = threading.Thread(target=serve, args=(listener, how, got), daemon=True)
        thread.start()
        screen = purrlink.AdminScreen(link, "127.0.0.1", listener.getsockname()[1], None)
        said, why = [], ""
        try:
            screen.sign_in("alex", "stand-in", said.append)
            for _ in range(20):
                screen.step()
        except (purrlink.Fail, ConnectionError) as e:
            why = str(e)
        screen.end()
        thread.join(5)
        listener.close()
        if how == "refuse":
            check(got.get("mode") == 3 and got.get("ask") == (purrlink.T_ADMIN, b"\x01\x04alex\x08stand-in"), "admin: asks in mode 3 with the account and password")
            check("wrong password" in why, "admin: a refusal says why")
        elif how == "cancel":
            check("cancelled" in why, "admin: cancelled at the device")
        else:
            sent = [t for t, _ in got.get("after", [])]
            check(screen.frames == 1 and screen.fb[:2] == b"\x34\x12" and purrlink.T_ACK in sent, "admin: after the warning the screen is drawn and acknowledged")
            check((purrlink.T_ADMIN, b"\x06") in got.get("after", []), "admin: ending it says so")


def main():
    d = tempfile.mkdtemp(prefix="purrlink-test-")
    lib = purrlink.build_library()
    other = os.path.join(d, "second.so")          # the C code keeps one device per loaded library, so the second needs its own copy
    shutil.copy(lib, other)
    a = b = None
    try:
        a = purrlink.Link(os.path.join(d, "a"), 47831, ["127.0.0.1:47832"], lib, broadcast=False)
        b = purrlink.Link(os.path.join(d, "b"), 47832, ["127.0.0.1:47831"], other, broadcast=False)
        aid, aname = a.me()
        bid, bname = b.me()
        check(aid != bid, "two different identities")
        check(wait_for(lambda: a.find(bname)) and wait_for(lambda: b.find(aname)), "each hears the other")
        check(wait_for(lambda: a.find(bname).ip), "with an address")

        a.call("pxs_option", purrlink.OPT_PAIR_WINDOW, 60)
        b.call("pxs_option", purrlink.OPT_PAIR_WINDOW, 60)
        check(a.call("pxs_pair", bid) == 0, "a asks to pair")
        pa = wait_for(lambda: (lambda p: p if p is not None and p.code >= 0 else None)(a.prompt()))
        pb = wait_for(lambda: (lambda p: p if p is not None and p.code >= 0 else None)(b.prompt()))
        check(pa is not None and pb is not None and pa.code == pb.code, "both show the same six digits")
        check(not a.paired() and not b.paired(), "nothing is saved before both say yes")
        a.call("pxs_answer", 1)
        time.sleep(0.3)
        check(not a.paired() and not b.paired(), "one yes is not enough")
        b.call("pxs_answer", 1)
        check(wait_for(lambda: a.paired() and b.paired()), "paired both ways")

        check(a.connect(bid), "a secure session")
        check(a.call("pxs_share_wifi", bid, b"TestNet", b"not-a-real-password") == 0, "a offers a network")
        got_ssid, got_pass = purrlink.ctypes.create_string_buffer(33), purrlink.ctypes.create_string_buffer(65)
        check(wait_for(lambda: b.call("pxs_got_wifi", got_ssid, got_pass)), "b receives it")
        check(got_ssid.value == b"TestNet" and got_pass.value == b"not-a-real-password", "intact")

        check(a.send(bid, purrlink.CH_SETUP, b"hello over the session") == 0, "a message")
        m = wait_for(lambda: b.recv(aid))
        check(m == (purrlink.CH_SETUP, b"hello over the session"), "arrives on its channel")

        b.close()
        b = purrlink.Link(os.path.join(d, "b"), 47832, ["127.0.0.1:47831"], other, broadcast=False)
        check([p.ident for p in b.paired()] == [aid], "the pairing is still there after a restart")
        check(wait_for(lambda: b.find(aname) and b.find(aname).ip) and b.connect(aid), "and reconnects without asking anyone")

        # an app handed from one to the other: what "Send an app" on a device and `purrlink receive` do
        pkg = bytearray(b"RRUP" + bytes(3000))
        pkg[9], pkg[13:19], pkg[45:50] = 4, b"nodes\0", b"0.2.0"                 # an app
        for i in range(60, len(pkg)):
            pkg[i] = i * 7 % 251
        src, got_dir = os.path.join(d, "app.cat"), os.path.join(d, "got")
        with open(src, "wb") as f:
            f.write(pkg)
        errors = []

        def take():
            try:
                purrlink.cmd_receive(a, types.SimpleNamespace(out=got_dir, seconds=30))
            except purrlink.Fail as e:
                errors.append(str(e))

        t = threading.Thread(target=take)
        t.start()
        time.sleep(0.5)
        try:
            purrlink.cmd_send(b, types.SimpleNamespace(who=aname, file=src))
        except purrlink.Fail as e:
            errors.append(str(e))
        t.join(timeout=40)
        saved = os.path.join(got_dir, "nodes.cat")
        check(not errors, "an app is sent and received %s" % errors)
        check(os.path.exists(saved) and open(saved, "rb").read() == bytes(pkg), "the package arrives byte for byte, under its own name")
        check(purrlink.free_path(got_dir, "nodes").endswith("nodes-1.cat"), "a second one would not overwrite it")

        # themes and drivers go the same way, marked by their header; a system image is not something to hand over
        theme = bytearray(pkg)
        theme[9], theme[11], theme[13:19] = 3, 11, b"froyo\0"
        driver = bytearray(pkg)
        driver[9], driver[11] = 3, 5
        kernel = bytearray(pkg)
        kernel[9], kernel[11] = 3, 1
        check([purrlink.share_kind(x) for x in (pkg, theme, driver, kernel, pkg[:100])] == [1, 2, 3, 0, 0], "kinds by header")
        with open(src, "wb") as f:
            f.write(theme)
        errors.clear()
        t = threading.Thread(target=take)
        t.start()
        time.sleep(0.5)
        try:
            purrlink.cmd_send(b, types.SimpleNamespace(who=aname, file=src))
        except purrlink.Fail as e:
            errors.append(str(e))
        t.join(timeout=40)
        check(not errors and os.path.exists(os.path.join(got_dir, "froyo.cat")), "a theme is sent and received %s" % errors)
        with open(src, "wb") as f:
            f.write(kernel)
        try:
            purrlink.cmd_send(b, types.SimpleNamespace(who=aname, file=src))
            refused = ""
        except purrlink.Fail as e:
            refused = str(e)
        check("only apps, themes and drivers" in refused, "a system image is not sent")

        # a node's new system: sent in pieces, then kept at the next sign-in after its restart (the node's side, purr_node_update.c, is played here)
        def system(path, sub):
            body = bytes((i * 11) % 256 for i in range(30000))
            h = bytearray(173)
            h[:4], h[9], h[11], h[13:19], h[45:50] = b"RRUP", 3, sub, b"purros", b"9.9.9"
            h[69:73], h[73:77] = (173).to_bytes(4, "little"), len(body).to_bytes(4, "little")
            with open(path, "wb") as f:
                f.write(bytes(h) + body)
            return bytes(h), body

        khdr, body = system(os.path.join(d, "kernel.cat"), 1)
        lhdr, _ = system(os.path.join(d, "loader.cat"), 8)
        node = {"link": a, "got": bytearray(), "size": 0, "kind": 0, "restarts": 0, "kept": False, "password": b""}

        def say(channel, data):
            end = time.monotonic() + 10
            while node["link"].send(bid, channel, data) != 0 and time.monotonic() < end:
                time.sleep(0.01)

        def restart():
            time.sleep(1.0)
            node["link"].close()
            time.sleep(1.0)
            node["link"] = purrlink.Link(os.path.join(d, "a"), 47831, ["127.0.0.1:47832"], lib, broadcast=False)
            node["restarts"] += 1

        def play_node():
            end = time.monotonic() + 90
            while time.monotonic() < end and not node["kept"]:
                got = node["link"].recv(bid)
                if got is None:
                    time.sleep(0.01)
                    continue
                ch, m = got
                if ch == purrlink.CH_TERMINAL and m and m[0] == 1:
                    node["password"] = m[3 + m[1]:]
                    say(purrlink.CH_TERMINAL, b"\x02\x01signed in")
                    if node["restarts"] == 1:                     # on trial: it copies itself into place and restarts again
                        say(purrlink.CH_SHARE, bytes([purrlink.SHARE_ANSWER, 0]) + b"keeping it")
                        restart()
                    elif node["restarts"] == 2:
                        say(purrlink.CH_SHARE, bytes([purrlink.SHARE_RESULT, 0]) + b"kept: it now runs 9.9.9")
                        node["kept"] = True
                elif ch == purrlink.CH_SHARE and m and m[0] == purrlink.SHARE_OFFER:
                    node["kind"], node["size"] = m[1], int.from_bytes(m[2:6], "little")
                    say(purrlink.CH_SHARE, bytes([purrlink.SHARE_ANSWER, 0]) + b"send it")
                elif ch == purrlink.CH_SHARE and m and m[0] == purrlink.SHARE_DATA and len(m) <= 5 + purrlink.SYSTEM_CHUNK:
                    if int.from_bytes(m[1:5], "little") == len(node["got"]):
                        node["got"] += m[5:]
                    if len(node["got"]) == node["size"]:
                        say(purrlink.CH_SHARE, bytes([purrlink.SHARE_RESULT, 0]) + b"restarting")
                        restart()

        t = threading.Thread(target=play_node)
        t.start()
        real_getpass, purrlink.getpass.getpass = purrlink.getpass.getpass, lambda *x: "node-password"
        errors.clear()
        try:
            purrlink.cmd_update(b, types.SimpleNamespace(who=aname, kernel=os.path.join(d, "kernel.cat"), loader=os.path.join(d, "loader.cat"), user="admin",
                                                         wait=60, state=os.path.join(d, "b"), link_port=47832, peer=["127.0.0.1:47831"], only_peers=True,
                                                         library=other))
        except purrlink.Fail as e:
            errors.append(str(e))
        finally:
            purrlink.getpass.getpass = real_getpass
        t.join(timeout=100)
        a = node["link"]
        check(not errors and node["kept"] and node["restarts"] == 2, "a node takes a new system, and only the one that comes up again says it is kept %s" % errors)
        check(node["kind"] == purrlink.SHARE_KIND_SYSTEM and bytes(node["got"]) == lhdr + khdr + body, "both signatures, then the system, byte for byte")
        check(node["password"] == b"node-password", "it signs in again by itself after the restart")
        system(os.path.join(d, "other.cat"), 8)
        with open(os.path.join(d, "other.cat"), "r+b") as f:
            f.seek(200)
            f.write(b"\xff")
        try:
            purrlink.system_update(os.path.join(d, "kernel.cat"), os.path.join(d, "other.cat"))
            refused = ""
        except purrlink.Fail as e:
            refused = str(e)
        check("not the same system" in refused, "two different builds are not sent as one")

        check(a.call("pxs_forget", bid) == 1 and not a.paired(), "forget")
        check(os.stat(os.path.join(d, "a", "identity")).st_mode & 0o77 == 0, "the key file is private")
        scene_tests(d)
        admin_tests()
    finally:
        for link in (a, b):
            if link is not None:
                link.close()
        shutil.rmtree(d, ignore_errors=True)
    print("%s" % ("ALL PASSED" if not FAILED else "%d FAILED" % len(FAILED)))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
