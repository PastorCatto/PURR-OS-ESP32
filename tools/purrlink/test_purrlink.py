#!/usr/bin/env python3
"""test_purrlink.py - two copies of the program on this computer: they pair (six digits), reconnect, and hand a Wi-Fi network over the encrypted session.
Nothing is sent to the network: both only announce themselves to each other on 127.0.0.1. Run: python3 tools/purrlink/test_purrlink.py"""
import os
import shutil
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

        check(a.call("pxs_forget", bid) == 1 and not a.paired(), "forget")
        check(os.stat(os.path.join(d, "a", "identity")).st_mode & 0o77 == 0, "the key file is private")
    finally:
        for link in (a, b):
            if link is not None:
                link.close()
        shutil.rmtree(d, ignore_errors=True)
    print("%s" % ("ALL PASSED" if not FAILED else "%d FAILED" % len(FAILED)))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
