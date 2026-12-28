"""The parts of `purrstrap studio vm` that need no ESP-IDF and no emulator: the machine's image, the key and passphrase checks, the test copy of the source,
what a build step is handed and how the machine is stopped. Run: python3 tools/studio/test_studio_vm.py"""
import os
import secrets
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "purrstrap", "lib"))
import purrcfg                                                                   # noqa: E402
import studio_vm as vm                                                            # noqa: E402
from test_studio import FAILED, check, make_keys                                  # noqa: E402


def fails(call):
    try:
        call()
    except vm.Failed:
        return True
    return False


def read(path):
    with open(path, "rb") as fh:
        return fh.read()


def write(path, data=b""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as fh:
        fh.write(data)


def image(d):
    table = vm.partitions(os.path.join(ROOT, "PurrOS", "partitions", "studio.csv"))
    check(table["kernel"] == (0x1E0000, 0x420000) and table["drivers"] == (0xFEC000, 0x14000) and table["purrcfg"] == (0xF000, 0x2000)
          and table["root"] == (0x7C1000, 0x82B000), "the board's partition table is read")
    flash = os.path.join(d, "flash.bin")
    at, size = table["kernel"]
    cfg, root = table["purrcfg"], table["root"]
    vm.assemble(flash, [(at, size, b"one" * 1000), cfg + (b"trust",), root + (b"account",)], True)
    first = read(flash)
    check(len(first) == vm.FLASH_SIZE and first[at:at + 3] == b"one" and first[0x20000:0x20004] == b"\xff" * 4, "a new machine: the parts, the rest erased")
    vm.assemble(flash, [(at, size, b"two")], False)
    second = read(flash)
    check(second[at:at + 3] == b"two" and second[at + 3:at + 3000] == b"\xff" * 2997, "a rebuild replaces the whole system slot, nothing of the old one stays")
    check(second[cfg[0]:cfg[0] + 5] == b"trust" and second[root[0]:root[0] + 7] == b"account", "and keeps the trust block and the account")
    check(fails(lambda: vm.assemble(flash, [(0, 4, b"too long")], False)) and read(flash) == second, "a part that does not fit changes nothing")
    write(flash, b"short")
    check(fails(lambda: vm.assemble(flash, [(at, size, b"x")], False)), "a file that is not a flash image is not written over")


def keys(d):
    folder, password = os.path.join(d, "keys"), "test-" + secrets.token_hex(12)
    make_keys(folder, password)
    trust = os.path.join(folder, "purr_default_keys.c")
    check(vm.key_ids(folder, trust) == {"boot": 8, "developer": 7}, "the key ids come from the source's trust list")
    other = os.path.join(d, "other")
    make_keys(other, password)
    check(fails(lambda: vm.key_ids(other, trust)), "a key the source does not trust is refused")
    saved = os.environ.pop(vm.SECRET, None)
    try:
        os.environ[vm.SECRET] = "wrong"
        check(fails(lambda: vm.ask_passphrase(folder, "boot")), "a wrong passphrase is refused before anything is built")
        os.environ[vm.SECRET] = password
        check(vm.ask_passphrase(folder, "boot") == password, "the right one opens the key")
        del os.environ[vm.SECRET]
        stdin, sys.stdin = sys.stdin, open(os.devnull)
        try:
            check(fails(lambda: vm.ask_passphrase(folder, "boot")), "without a terminal it says so and waits for nothing")
        finally:
            sys.stdin.close()
            sys.stdin = stdin
    finally:
        os.environ.pop(vm.SECRET, None)
        if saved is not None:
            os.environ[vm.SECRET] = saved


def steps(d):
    seen = os.path.join(d, "seen")
    show = [sys.executable, "-c", "import os, sys; open(sys.argv[1], 'w').write(os.environ.get('%s', 'none'))" % vm.SECRET, seen]
    env = dict(os.environ, **{vm.SECRET: "left over"})
    vm._run(show, d, env)
    check(read(seen) == b"none", "a build step is handed no passphrase")
    vm._run(show, d, env, "for this one")
    check(read(seen) == b"for this one", "the signing step is handed it")
    check(fails(lambda: vm._run([sys.executable, "-c", "raise SystemExit(3)"], d, env)), "a failed step stops the build")


def copy(d):
    repo, out = os.path.join(d, "repo"), os.path.join(d, "copy")
    for name in ("kept.c", "gone.c", "new.c", "secret.key", "out/built.bin", "archive/old.c"):
        write(os.path.join(repo, name), name.encode())
    write(os.path.join(repo, ".gitignore"), b"out/\n")
    for argv in (["init", "-q"], ["add", ".gitignore", "kept.c", "gone.c", "secret.key", "archive/old.c"]):
        subprocess.run(["git", "-C", repo] + argv, check=True, capture_output=True)
    vm.sync_source(repo, out)
    check(os.path.isfile(os.path.join(out, "kept.c")) and os.path.isfile(os.path.join(out, "new.c")), "the copy has the source, new files too")
    check(not any(os.path.exists(os.path.join(out, n)) for n in ("secret.key", "out/built.bin", "archive/old.c")), "and no key, built file or archive")
    before = os.stat(os.path.join(out, "kept.c")).st_mtime_ns
    os.remove(os.path.join(repo, "gone.c"))
    write(os.path.join(out, "build", "made.o"), b"object")
    vm.sync_source(repo, out)
    check(not os.path.exists(os.path.join(out, "gone.c")) and os.path.isfile(os.path.join(out, "build", "made.o")), "a removed file leaves, built files stay")
    check(os.stat(os.path.join(out, "kept.c")).st_mtime_ns == before, "an unchanged file is not written again")
    board = os.path.join(out, "PurrOS", "sdkconfig.board.studio")
    write(board, b"A=1\n")
    stamp = vm.config_stamp(out)
    write(board, b"A=2\n")
    check(vm.config_stamp(out) != stamp, "a changed board setting is noticed")


def hardened(d):
    folder, password, out = os.path.join(d, "lock-keys"), "test-" + secrets.token_hex(12), os.path.join(d, "purrcfg.bin")
    make_keys(folder, password)

    def block(test):
        subprocess.run([sys.executable, os.path.join(ROOT, "purrstrap", "purrstrap.py")] + vm.trust_args(folder, out, test), check=True,
                       capture_output=True, env=dict(os.environ, PURRSTRAP_KEY_PASSWORD=password))
        cfg = purrcfg.parse_cfg(read(out))
        assert cfg["secure_mode"] == purrcfg.SECURE["enforce"] and not cfg["flags"] & purrcfg.CFGF_FRESH
        return bool(cfg["trust_flags"] & purrcfg.TRUSTF_DEV_LOCKED), bool(cfg["flags"] & purrcfg.CFGF_DEV_MODE)

    check(block(False) == (True, False), "a new machine enforces signatures and is locked, developer mode off")
    check(block(True) == (False, True), "a test machine enforces them too, in developer mode so it can sign itself in")
    saved = {name: os.environ.get(name) for name in vm.INBOUND}
    try:
        for name in vm.INBOUND:
            os.environ[name] = "x"
        said = []
        real, trial = vm.machine_env(vm.Places(d, False), said.append), vm.machine_env(vm.Places(d, True), said.append)
        check(not any(name in real for name in vm.INBOUND) and len(said) == len(vm.INBOUND), "nothing from the shell opens the real machine, and it says so")
        check(all(trial.get(name) == "x" for name in vm.INBOUND), "the test machine still takes a tool's settings")
    finally:
        for name, value in saved.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value


def stopping():
    if os.name != "posix":
        return
    machine = subprocess.Popen(["sh", "-c", "sleep 60 & echo $!; wait"], stdout=subprocess.PIPE, start_new_session=True)
    child = int(machine.stdout.readline())
    vm.stop(machine)
    gone = False
    for _ in range(100):
        try:
            os.kill(child, 0)
            time.sleep(0.05)
        except ProcessLookupError:
            gone = True
            break
    machine.stdout.close()
    check(machine.poll() is not None and gone, "stopping the machine stops what it started (the emulator's QEMU)")


def persistence(d):
    table = vm.partitions(os.path.join(ROOT, "PurrOS", "partitions", "studio.csv"))
    flash = os.path.join(d, "persist.bin")
    vm.assemble(flash, [table["kernel"] + (b"k",)], True)
    check(vm.nvs_blank(flash, ROOT), "a freshly assembled flash has blank NVS (unpaired)")
    runtime = os.path.join(d, "run", "flash.bin")
    os.makedirs(os.path.dirname(runtime), exist_ok=True)
    shutil.copyfile(flash, runtime)
    st0 = os.stat(runtime)
    check(not vm.save_runtime_flash(runtime, flash, (st0.st_mtime_ns, st0.st_ino)), "an untouched run/flash.bin is not copied back")
    buf = bytearray(read(runtime))
    nvs_off = table["nvs"][0]
    buf[nvs_off:nvs_off + 8] = b"NVS-DATA"
    write(runtime, bytes(buf))
    os.utime(runtime, ns=(st0.st_atime_ns, st0.st_mtime_ns + 1_000_000))
    check(vm.save_runtime_flash(runtime, flash, (st0.st_mtime_ns, st0.st_ino)), "a modified run/flash.bin is saved back to the machine")
    check(not vm.nvs_blank(flash, ROOT) and read(flash)[nvs_off:nvs_off + 8] == b"NVS-DATA", "saved NVS bytes survive and are no longer blank")
    write(runtime, b"truncated")
    check(not vm.save_runtime_flash(runtime, flash, None) and len(read(flash)) == vm.FLASH_SIZE, "a truncated runtime flash never overwrites the machine")


def main():
    d = tempfile.mkdtemp(prefix="purr-studio-vm-test-")
    try:
        image(d)
        persistence(d)
        keys(d)
        steps(d)
        copy(d)
        hardened(d)
        stopping()
    finally:
        shutil.rmtree(d, ignore_errors=True)
    print("FAILED: %s" % FAILED if FAILED else "ALL PASSED")
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
