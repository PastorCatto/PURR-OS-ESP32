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


def make_keys(folder, password, developer=None):
    tool = [sys.executable, os.path.join(ROOT, "purrstrap", "purrstrap.py"), "keys"]
    for role, ident in (("boot", 8), ("developer", 7)):
        env = dict(os.environ, PURRSTRAP_KEY_PASSWORD=developer if developer and role == "developer" else password)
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


def parts_checks(d, keys, dev, trust, password):
    """What each part of a system runs, read from the steps the helper would start; nothing is built."""
    studio = Studio(ROOT, dev, keys, os.path.join(d, "out-parts"), trust_file=trust)
    seen = []
    studio._start = lambda title, steps, done=None: seen.append((title, steps, done)) or {"job": len(seen), "title": title}

    def steps_of(args):
        studio.handle("system.build", args)
        return seen[-1][1]

    def words(step):
        return " ".join(str(a) for a in step["argv"])

    def signing(steps):
        return [words(s) for s in steps if "secret" in s]

    dev_key = {"key": "developer", "password": password}
    check(refused(studio, "system.build", {"board": "tdeck_plus", "part": "frob"}) and refused(studio, "system.build", {"board": "tdeck_plus", "part": "kernel"}),
          "an unknown part is refused, and a kernel without the developer key")
    check(refused(studio, "system.build", {"board": "tdeck_plus", "part": "kernel", "key": "boot", "password": password})
          and refused(studio, "system.build", {"board": "tdeck_plus", "part": "drivers"})
          and refused(studio, "system.build", {"board": "tdeck_plus", "part": "drivers", "key": "boot", "password": password}),
          "the boot key signs no drivers, and drivers need the developer key")
    kernel = steps_of(dict(dev_key, board="tdeck_plus", part="kernel", version="9.9.9"))
    built = [words(s) for s in kernel]
    check(all("keys sign" in w and "--key-id 7" in w for w in signing(kernel)) and len(signing(kernel)) == 3
          and all(s["secret"] == password for s in kernel if "secret" in s), "a T-Deck's kernel signs its three carried files with the developer key")
    check(any("--name proximity" in w and "--kind driver" in w and "--version 9.9.9" in w for w in built) and any("--name lora-sx126x" in w for w in built)
          and any("tools/meshtastic/build.sh" in w.replace(os.sep, "/") for w in built) and "coreos build --board tdeck_plus --profile full" in built[-2]
          and "PURR_EMBED_MESHTASTIC" in built[-1], "it builds them, then the kernel, then checks that they are in it")
    check(not any(password in w for w in built), "no passphrase in a command line")
    heltec = steps_of(dict(dev_key, board="heltec_v3", part="kernel"))
    px = [s for s in heltec if "--name proximity" in words(s)]
    check(len(px) == 1 and "PURR_PXL_SESSIONS=1" in px[0]["env"]["PURR_MODULE_CFLAGS"] and "CLASS_HELTEC" in px[0]["env"]["PURR_MODULE_CFLAGS"]
          and "proximity-node.cat" in words(px[0]) and len(signing(heltec)) == 1, "a Heltec's kernel carries the small pairing driver alone")
    share = steps_of(dict(dev_key, board="waveshare154", part="kernel"))
    check(any("proximity-epd.cat" in words(s) and "CAP_SHARE" in s.get("env", {}).get("PURR_MODULE_CFLAGS", "") for s in share), "a Waveshare's its own")
    loader = steps_of({"board": "waveshare154", "part": "loader", "version": "9.9.9"})
    check(refused(studio, "system.build", {"board": "heltec_v3", "part": "loader"}) and refused(studio, "system.build", {"board": "heltec_v3", "part": "kittenos"})
          and refused(studio, "system.build", {"board": "heltec_v3", "profile": "recovery"}), "a Heltec has no Broken Kitty and no KittenOS")
    kitten = steps_of({"board": "tdeck_plus", "part": "kittenos"})
    old = steps_of({"board": "tdeck_plus", "profile": "full"})
    check(len(loader) == 1 and "--profile minimal" in words(loader[0]) and len(kitten) == 1 and "--profile recovery" in words(kitten[0])
          and len(old) == 1 and not signing(loader + kitten + old), "Broken Kitty, KittenOS and a request from before parts are one build each, unsigned")
    drivers = steps_of(dict(dev_key, board="tdeck_plus", part="drivers", version="9.9.9"))
    check(len(drivers) == 2 and len(signing(drivers)) == 2 and "make_drivers_partition.py" in words(drivers[0]) and "system_modules.py" in words(drivers[1])
          and "--no-inc" in words(drivers[1]) and "--key-id 7" in words(drivers[1]), "drivers: the partition and the system modules, signed as built")
    sound = steps_of(dict(dev_key, board="waveshare154", part="drivers", version="9.9.9"))
    check([w for w in map(words, sound) if "es8311" in w and "modules build" in w] and any("drvpart pack" in words(s) for s in sound)
          and len(signing(sound)) == 2 and "system_modules.py" in words(sound[-1]), "a Waveshare's one driver is built as its image script builds it")
    menu = steps_of({"board": "tdeck_plus", "part": "bootmenu"})
    check(refused(studio, "system.build", {"board": "heltec_v3", "part": "bootmenu"}) and "bootpkg build --board tdeck_plus" in words(menu[0]) and not signing(menu),
          "the boot menu, on the boards that have one")
    was = os.environ.pop("IDF_PATH", None)
    check(refused(studio, "system.build", {"board": "tdeck_plus", "part": "bootloader"}), "the bootloader needs an ESP-IDF shell")
    os.environ["IDF_PATH"] = os.path.join(d, "idf")
    boot = words(steps_of({"board": "heltec_v3", "part": "bootloader"})[0])
    check("idf.py" in boot and "sdkconfig.board.heltec_v3" in boot and "build_heltec_v3" in boot, "and is built in its own folder")
    if was is None:
        del os.environ["IDF_PATH"]
    else:
        os.environ["IDF_PATH"] = was

    def kept(part, name, **facts):
        path = os.path.join(d, name)
        with open(path, "wb") as fh:
            fh.write(secrets.token_bytes(64))
        return studio._keep(path, kind="system", name=name, board="tdeck_plus", part=part, **facts)["artifact"]

    def publish(number, **key):
        studio.handle("system.publish", dict(key, artifact=number, version="9.9.9"))
        return seen[-1][1]

    boot_key = {"key": "boot", "password": password}
    check(refused(studio, "system.publish", dict(boot_key, artifact=kept("bootloader", "bl.bin"), version="9.9.9")), "a bootloader is not published")
    drv = publish(kept("drivers", "drv.bin", modules=os.path.join(d, "mods")))
    check(len(drv) == 1 and not signing(drv) and "--drivers" in words(drv[0]) and "--modules" in words(drv[0]) and "boot.key" in words(drv[0]),
          "drivers are published with no passphrase, a boot key only named")
    number = kept("kernel", "k.bin")
    check(refused(studio, "system.publish", {"artifact": number, "version": "9.9.9"}), "a kernel is not published without the boot key")
    one = publish(number, **boot_key)
    check(len(one) == 1 and signing(one) and "--kernel-bin" in words(one[0]) and "--key-id 8" in words(one[0]), "a kernel is signed with the boot key as it is published")
    two = publish(kept("bootmenu", "bootpkg.bin"), **boot_key)
    check(len(two) == 2 and len(signing(two)) == 1 and "keys sign" in words(two[0]) and "--bootpkg" in words(two[1]), "a boot menu is signed, then published")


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
        parts_checks(d, keys, dev, trust, password)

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
