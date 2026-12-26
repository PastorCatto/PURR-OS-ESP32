#!/usr/bin/env python3
"""The Studio's host helper, end to end over loopback: a stand-in Studio pairs with it and drives it. Keys are made for the test and
thrown away. Needs gcc; the app build also needs the Xtensa compiler (skipped without it)."""
import glob
import json
import os
import secrets
import shutil
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import studio_helper                                                              # noqa: E402  (also puts purrlink on the path)
import studio_protocol as proto                                                   # noqa: E402
from studio_actions import Refused, Studio, trusted_keys                          # noqa: E402
import purrlink                                                                   # noqa: E402

HELPER_PORT, STUDIO_PORT = 47840, 47841
FAILED = []


def check(ok, what):
    print("  %s  %s" % ("ok " if ok else "FAIL", what))
    if not ok:
        FAILED.append(what)


def refused(studio, action, args):
    try:
        studio.handle(action, args)
    except Refused:
        return True
    return False


class FakeStudio:
    """What the Studio app will do, in Python: the client end of the stream."""

    def __init__(self, link, peer, hello=None):
        self.stream = purrlink.Stream(link, "127.0.0.1", HELPER_PORT, peer)
        self.stream.sock.settimeout(120)
        self.channel = proto.Channel(link, self.stream.sock, self.stream.handle, proto.MAX_FROM_HELPER)
        self.channel.send(proto.HELLO, hello or {"proto": proto.VERSION})
        typ, self.welcome = self.channel.recv()
        self.number, self.seen, self.heard = 0, [], []

    def ask(self, action, args=None):
        self.number += 1
        self.channel.send(proto.REQUEST, {"id": self.number, "action": action, "args": args or {}})
        while True:
            typ, obj = self.channel.recv()
            self.heard.append(json.dumps(obj))
            if typ == proto.REPLY and obj["id"] == self.number:
                return obj
            self.seen.append((typ, obj))

    def wait(self, job, seconds=180):
        """The job's DONE message and its output lines."""
        lines, lost, end = [], 0, time.monotonic() + seconds
        while time.monotonic() < end:
            typ, obj = self.seen.pop(0) if self.seen else self.channel.recv()
            self.heard.append(json.dumps(obj))
            if typ == proto.OUTPUT and obj["job"] == job:
                lines += obj["lines"]
                lost += obj["skipped"]
            elif typ == proto.DONE and obj["job"] == job:
                return obj, lines, lost
        raise AssertionError("the job did not finish")

    def run(self, action, args=None, seconds=180):
        reply = self.ask(action, args)
        if not reply["ok"]:
            return {"state": "refused", "error": reply["error"]}, [], 0
        return self.wait(reply["data"]["job"], seconds)

    def close(self):
        self.stream.close()


def make_keys(folder, password):
    env = dict(os.environ, PURRSTRAP_KEY_PASSWORD=password)
    tool = [sys.executable, os.path.join(ROOT, "purrstrap", "purrstrap.py"), "keys"]
    for role, ident in (("boot", 8), ("developer", 7)):
        subprocess.run(tool + ["generate", "--role", role, "--out", folder, "--key-id", str(ident)], check=True, env=env, capture_output=True)
        subprocess.run(tool + ["export-public", "--pub", os.path.join(folder, role + ".pub"), "--role", role, "--key-id", str(ident), "--out", folder],
                       check=True, env=env, capture_output=True)


def git_pair(d):
    """A repository with a commit its clone does not have yet."""
    def git(where, *args):
        subprocess.run(["git", "-C", where, "-c", "user.name=t", "-c", "user.email=t@t", "-c", "commit.gpgsign=false"] + list(args),
                       check=True, capture_output=True)
    origin, clone = os.path.join(d, "origin"), os.path.join(d, "clone")
    os.makedirs(origin)
    git(origin, "init", "-q", "-b", "main")
    git(origin, "commit", "-q", "--allow-empty", "-m", "one")
    subprocess.run(["git", "clone", "-q", origin, clone], check=True, capture_output=True)
    git(origin, "commit", "-q", "--allow-empty", "-m", "two")
    return clone


def main():
    d = tempfile.mkdtemp(prefix="purr-studio-test-")
    password = "test-" + secrets.token_hex(12)
    keys, dev, log = os.path.join(d, "keys"), os.path.join(d, "dev"), []
    helper = fake = None
    try:
        make_keys(keys, password)
        trust = os.path.join(keys, "purr_default_keys.c")
        check(sorted(v for v in trusted_keys(trust).values()) == [(7, "developer"), (8, "boot")], "key ids and roles are read from the system's key list")
        studio = Studio(ROOT, dev, keys, os.path.join(d, "out"), trust_file=trust)

        status = studio.handle("status", {})
        text = json.dumps(status)
        check({(k["name"], k["id"], k["role"]) for k in status["keys"]} == {("boot", 8, "boot"), ("developer", 7, "developer")}, "status: key names and ids")
        check(keys not in text and "PRIVATE" not in text and "surfdemo" in status["apps"] and "studio" in status["boards"] and status["keys_dir"] == "keys",
              "status: no paths, no key contents, the keys folder by name")
        check(refused(studio, "rm", {}) and refused(studio, "status", {"x": "y"}) and refused(studio, "app.build", {}), "unknown actions and arguments are refused")
        check(refused(studio, "app.build", {"app": "../purrstrap"}) and refused(studio, "app.build", {"app": "surfdemo", "board": "--help"}), "an app or board not on the list is refused")
        check(refused(studio, "system.build", {"board": "studio", "flavor": "standard"}) and refused(studio, "system.build", {"board": "x; reboot"}), "a board that cannot be built is refused")
        check(refused(studio, "app.sign", {"artifact": "1", "key": "developer", "password": "x"}), "a number sent as text is refused")

        lib = purrlink.build_library()
        other = os.path.join(d, "second.so")            # the C code keeps one device per loaded library
        shutil.copy(lib, other)
        helper = studio_helper.Helper(studio, os.path.join(d, "helper"), HELPER_PORT, lib, log=log.append)
        threading.Thread(target=helper.serve, daemon=True).start()
        fake = purrlink.Link(os.path.join(d, "fake"), STUDIO_PORT, ["127.0.0.1:%d" % HELPER_PORT], other, name="Studio", broadcast=False, local_only=True)

        peer = fake.wait_for(helper.link.me()[1], seconds=10)
        check(peer is not None, "the Studio finds the helper on the loopback address")
        answered = []
        until = time.monotonic() + 45                   # as `studio vm` does it: for as long as the machine's window is open
        t = threading.Thread(target=lambda: answered.append(helper.pair_while(lambda: time.monotonic() < until, yes=True)), daemon=True)
        t.start()
        time.sleep(0.3)
        fake.call("pxs_option", purrlink.OPT_PAIR_WINDOW, 60)
        fake.call("pxs_pair", peer.ident)
        ok = purrlink.answer_pairing(fake, 30, True)
        t.join(timeout=40)
        check(ok and answered == [True] and len(helper.link.paired()) == 1, "they pair while the machine's window is open")
        check(helper.link.call("pxs_option", purrlink.OPT_PAIR_WINDOW, -1000) == 0, "and the pairing window is shut again")
        check(helper.pair_while(lambda: False, yes=True) is False, "with the window closed nothing is offered")
        check(os.stat(os.path.join(d, "helper", "identity")).st_mode & 0o77 == 0, "the helper's key file is private")

        peer = fake.paired()[0]
        app = FakeStudio(fake, peer)
        check(app.welcome.get("proto") == proto.VERSION, "a sealed session opens")
        data = app.ask("status")["data"]
        check(data["repo"]["commit"] and len(data["apps"]) > 3, "status over the link (%d apps, sent in pieces)" % len(data["apps"]))
        check(not app.ask("shell", {"cmd": "id"})["ok"], "no such action over the link")

        if glob.glob(os.path.expanduser("~/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc")):
            done, lines, _ = app.run("app.build", {"app": "surfdemo", "board": "tdeck_plus"})
            check(done["state"] == "done" and done.get("artifact", {}).get("kind") == "app" and lines, "an app is built and its output arrives")
            check(not any(d in line or os.path.expanduser("~") in line or ROOT + os.sep in line for line in lines), "the output carries none of this computer's folder names")
            number = done["artifact"]["artifact"]
            check(not app.ask("app.publish", {"artifact": number})["ok"], "an unsigned app is not published")
            check(not app.ask("app.sign", {"artifact": number, "key": "boot", "password": password})["ok"], "the boot key does not sign apps")
            done, lines, _ = app.run("app.sign", {"artifact": number, "key": "developer", "password": "wrong-" + password[:6]})
            check(done["state"] == "failed", "a wrong passphrase fails the job")
            done, lines, _ = app.run("app.sign", {"artifact": number, "key": "developer", "password": password})
            check(done["state"] == "done" and done["artifact"]["signed"] and done["artifact"]["key_id"] == 7, "it is signed with the developer key")
            done, lines, _ = app.run("app.publish", {"artifact": done["artifact"]["artifact"]})
            check(done["state"] == "done" and glob.glob(os.path.join(dev, "**", "*.cat"), recursive=True), "and published to the dev server folder")
        else:
            print("  skip  no Xtensa compiler: app build, sign and publish not run")

        binary = os.path.join(d, "purros.bin")
        with open(binary, "wb") as fh:
            fh.write(b"\xe9" + secrets.token_bytes(4095))
        number = studio._keep(binary, kind="system", name="purros.bin", board="tdeck_plus", profile="full")["artifact"]
        check(not app.ask("system.publish", {"artifact": number, "version": "1.3", "key": "boot", "password": password})["ok"], "a bad version is refused")
        check(not app.ask("system.publish", {"artifact": number, "version": "9.9.9", "key": "developer", "password": password})["ok"], "only the boot key signs a system")
        done, lines, _ = app.run("system.publish", {"artifact": number, "version": "9.9.9", "key": "boot", "password": password})
        listed = os.path.join(dev, "recovery", "recovery.manifest")
        check(done["state"] == "done" and os.path.isfile(listed) and "9.9.9" in open(listed).read(), "a system is signed and published")
        heard = "\n".join(app.heard + log)
        check(password not in heard and "'password': '...'" in heard,
              "the passphrase is in no message and no log line")

        meek = studio._start("meek", [{"argv": [sys.executable, "-c", "import os, time; time.sleep(0.5); print(os.getpriority(os.PRIO_PROCESS, 0), "
                                                               "len(os.sched_getaffinity(0)))"], "cwd": d}])["job"]
        done, lines, _ = app.wait(meek)
        cores = len(os.sched_getaffinity(0))
        check(lines and lines[0].split()[0] >= "10" and int(lines[0].split()[1]) == max(1, cores - 1), "a job runs at low priority and leaves a core free")
        loud = studio._start("loud", [{"argv": [sys.executable, "-c", "for i in range(5000): print(i)"], "cwd": d}])["job"]
        done, lines, lost = app.wait(loud)
        check(done["state"] == "done" and len(lines) + lost == 5000 and lines[-1] == "4999", "much output: newest kept, the lost ones counted (%d lost)" % lost)
        os.environ["PURRSTRAP_KEY_PASSWORD"] = "left-in-a-shell"
        seen = studio._start("env", [{"argv": [sys.executable, "-c", "import os; print(os.environ.get('PURRSTRAP_KEY_PASSWORD', 'none'))"], "cwd": d}])["job"]
        done, lines, _ = app.wait(seen)
        del os.environ["PURRSTRAP_KEY_PASSWORD"]
        check(lines == ["none"], "a job does not get a passphrase left in the helper's shell")
        slow = studio._start("slow", [{"argv": [sys.executable, "-c", "import time; print('go', flush=True); time.sleep(60)"], "cwd": d}])["job"]
        check("busy" in app.ask("system.build", {"board": "tdeck_plus"}).get("error", ""), "one job at a time")
        started = time.monotonic()
        check(app.ask("job.cancel", {"job": slow})["ok"], "a job can be cancelled")
        done, lines, _ = app.wait(slow, 30)
        check(done["state"] == "cancelled" and time.monotonic() - started < 15, "and stops")

        second = FakeStudio(fake, peer)
        try:
            app.ask("status")
            replaced = False
        except (OSError, proto.ProtocolError):
            replaced = True
        check(replaced and second.ask("status")["ok"], "a new session replaces the old one")
        try:
            second.ask("status", {"x": "y" * 20000})
            cut = False
        except (OSError, proto.ProtocolError):
            cut = True
        check(cut, "a message too long closes the connection")
        app.close()
        second.close()

        time.sleep(0.5)
        third = FakeStudio(fake, peer)
        check(third.ask("status")["ok"], "it serves again afterwards")
        third.close()
        helper.link.call("pxs_forget", fake.me()[0])
        try:
            FakeStudio(fake, peer).close()
            let_in = True
        except (OSError, purrlink.Fail, proto.ProtocolError):
            let_in = False
        check(not let_in, "a device that was forgotten is refused")

        clone = git_pair(d)
        pulling = Studio(clone, dev, keys, os.path.join(d, "out2"), trust_file=trust)
        check(pulling.repo().get("behind") == 0, "before a fetch nothing is known to be newer")
        pulling.handle("source.pull", {})
        pulling.job.finished.wait(60)
        check(pulling.job.state == "done" and pulling.repo()["subject"] == "two", "the source is pulled, fast-forward only")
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
