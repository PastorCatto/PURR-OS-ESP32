"""`purrstrap studio vm` (Studio/SPEC.md, "The machine"): builds PURR Studio's system into a machine image that keeps its account and pairing, and runs it in the
ESP32 emulator with the host helper.

A build makes the drivers (signed with the developer key), the system (signed with the boot key), the bootloader and, on a new machine, the trust block, which enforces
signatures and, on the real machine, locks the device; a rebuild writes the system over the machine and leaves its data alone. With test keys the build is made from a copy of the source whose trust list holds those keys, so the repository is never
changed and a system that trusts throwaway keys never comes out of it."""
import filecmp
import getpass
import hashlib
import json
import os
import re
import secrets
import shutil
import signal
import subprocess
import sys
import threading

from studio_actions import raw_public_key, trusted_keys

FLASH_SIZE = 16 * 1024 * 1024
BOARD = "studio"
TEST_PASSPHRASE = "throwaway-studio-test"                      # opens only the keys --test-keys makes, which only a test machine trusts
TRUST_FILE = os.path.join("PurrOS", "components", "coreos", "keys", "purr_default_keys.c")
KERNEL_BUILD = os.path.join("PurrOS", "build", "studio-full-vm")     # where `purrstrap coreos build --board studio --flavor vm` puts it
CONFIG_FILES = ("PurrOS/sdkconfig.defaults", "PurrOS/sdkconfig.board.studio", "PurrOS/sdkconfig.profile.full", "PurrOS/sdkconfig.flavor.vm",
                "bootloader/sdkconfig.defaults", "bootloader/sdkconfig.board.studio")
DRIVERS = (("rgbfb", "rgbfb_module", "rgbfb_entry"), ("gt911", "gt911_module", "gt911_entry"), ("kbd_i2c", "kbd_i2c_module", "kbd_i2c_entry"))
LINK_PARTS = ("purr_prox", "purr_px_pair", "purr_px_crypto", "purr_px_link", "purr_px_setup", "uecc/px_uecc", "px_libc")
LINK_FLAGS = "-DPURR_PX_MODULE_CLASS=PURR_PX_CLASS_VM -DPURR_PX_MODULE_CAPS=PURR_PX_CAP_SHARE"
SECRET = "PURRSTRAP_KEY_PASSWORD"
INBOUND = ("PURR_QEMU_USER_OPTS", "ESP32_QEMU_ARGS")            # from the shell, either could open a way into the machine (a forwarded port, a debugger's port)


class Failed(Exception):
    """A step that cannot go on; the message is for the person."""


def _home(variable, default):
    return os.path.join(os.environ.get(variable) or os.path.expanduser(default), "purr-studio")


class Places:
    """Where a machine lives. A test machine has keys, a build and a dev server folder of its own, so trying things out never touches the real one."""

    def __init__(self, root, test):
        mode = "test" if test else "real"
        self.root, self.test = root, test
        self.data = os.path.join(_home("XDG_DATA_HOME", "~/.local/share"), mode)     # the machine: kept
        self.cache = os.path.join(_home("XDG_CACHE_HOME", "~/.cache"), mode)         # what a build makes: can be deleted
        self.source = os.path.join(self.cache, "src") if test else root
        self.flash, self.efuse = os.path.join(self.data, "flash.bin"), os.path.join(self.data, "efuse.bin")
        self.state_file = os.path.join(self.data, "machine.json")
        self.serial_log, self.window_log = os.path.join(self.data, "serial.log"), os.path.join(self.data, "window.log")
        self.parts = os.path.join(self.cache, "parts")

    def state(self):
        try:
            with open(self.state_file) as fh:
                return json.load(fh)
        except (OSError, ValueError):
            return None

    def keep(self, **changes):
        state = dict(self.state() or {}, **changes)
        with open(self.state_file, "w") as fh:
            json.dump(state, fh, indent=1)


def partitions(path):
    """{name: (offset, size)} of a partition table CSV."""
    out = {}
    with open(path) as fh:
        for line in fh:
            cells = [c.strip() for c in line.split("#")[0].split(",")]
            if len(cells) >= 5 and cells[0]:
                out[cells[0]] = (int(cells[3], 0), int(cells[4], 0))
    return out


def assemble(path, parts, fresh):
    """Writes [(offset, space, bytes)] into the machine's flash. A new machine starts erased (all ones); otherwise everything outside the parts stays as it is."""
    if fresh or not os.path.isfile(path):
        image = bytearray(b"\xff" * FLASH_SIZE)
    else:
        with open(path, "rb") as fh:
            image = bytearray(fh.read())
        if len(image) != FLASH_SIZE:
            raise Failed("%s is not a 16 MB flash image; --fresh makes a new machine" % path)
    for offset, space, data in parts:
        if len(data) > space or offset + space > FLASH_SIZE:
            raise Failed("a part of %d bytes at 0x%x does not fit its %d bytes" % (len(data), offset, space))
        image[offset:offset + space] = data + b"\xff" * (space - len(data))
    with open(path + ".new", "wb") as fh:
        fh.write(image)
    os.replace(path + ".new", path)


def key_ids(keys_dir, trust_file):
    """{"boot": id, "developer": id}, as the source's trust list numbers the keys in the folder; Failed when it does not trust them."""
    trusted, out = trusted_keys(trust_file), {}
    for role in ("boot", "developer"):
        public, private = os.path.join(keys_dir, role + ".pub"), os.path.join(keys_dir, role + ".key")
        if not os.path.isfile(public) or not os.path.isfile(private):
            raise Failed("there is no %s.key and %s.pub in %s" % (role, role, keys_dir))
        known = trusted.get(raw_public_key(public))
        if known is None or known[1] != role:
            raise Failed("the source does not trust the %s key in %s" % (role, keys_dir))
        out[role] = known[0]
    return out


def ask_passphrase(keys_dir, role):
    """The passphrase of one key, checked to open it before anything is built."""
    from cryptography.hazmat.primitives import serialization
    path = os.path.join(keys_dir, role + ".key")
    value = os.environ.get(SECRET)
    if value is None:
        if not sys.stdin.isatty():
            raise Failed("the %s key needs its passphrase: run this in a terminal" % role)
        value = getpass.getpass("Passphrase for %s: " % path)
    with open(path, "rb") as fh:
        data = fh.read()
    try:
        serialization.load_pem_private_key(data, value.encode())
    except (ValueError, TypeError):
        raise Failed("that passphrase does not open %s" % path) from None
    return value


def _run(argv, cwd, env, secret=None):
    env = dict(env)
    env.pop(SECRET, None)                                      # only the one program that signs gets it
    if secret is not None:
        env[SECRET] = secret
    if subprocess.run(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL).returncode != 0:
        raise Failed("a build step failed: %s" % " ".join(os.path.basename(a) for a in argv[1:4]))


def idf_py(env):
    """`idf.py` run by ESP-IDF's own Python, whichever Python this program runs under."""
    venv = env.get("IDF_PYTHON_ENV_PATH")
    python = os.path.join(venv, *(("Scripts", "python.exe") if os.name == "nt" else ("bin", "python"))) if venv else sys.executable
    return [python, os.path.join(env["IDF_PATH"], "tools", "idf.py")]


def sync_source(root, dest):
    """Copies the repository's files (tracked and new, never ignored ones or keys) for a build with its own trust list; only changed files are written."""
    listed = subprocess.run(["git", "-C", root, "ls-files", "-z", "--cached", "--others", "--exclude-standard"], capture_output=True, check=True).stdout
    names = [n for n in listed.decode("utf-8", "surrogateescape").split("\0")
             if n and not re.match(r"(archive|CatReleases)/", n) and not n.endswith(".key") and os.path.isfile(os.path.join(root, n))]
    for name in names:
        source, copy = os.path.join(root, name), os.path.join(dest, name)
        if not os.path.isfile(copy) or not filecmp.cmp(source, copy, shallow=False):
            os.makedirs(os.path.dirname(copy), exist_ok=True)
            shutil.copy2(source, copy)
    record = os.path.join(dest, ".copied")
    if os.path.isfile(record):                                 # what left the repository leaves the copy
        with open(record, encoding="utf-8", errors="surrogateescape") as fh:
            for name in set(fh.read().split("\n")) - set(names) - {""}:
                if os.path.isfile(os.path.join(dest, name)):
                    os.remove(os.path.join(dest, name))
    os.makedirs(dest, exist_ok=True)
    with open(record, "w", encoding="utf-8", errors="surrogateescape") as fh:
        fh.write("\n".join(names))
    components = os.path.join(root, "PurrOS", "managed_components")          # downloaded parts: a copy saves fetching them again
    if os.path.isdir(components) and not os.path.isdir(os.path.join(dest, "PurrOS", "managed_components")):
        shutil.copytree(components, os.path.join(dest, "PurrOS", "managed_components"), symlinks=True)


def make_test_keys(places, ps, env):
    """Throwaway keys of the test machine (made once), and the copy's trust list holding them."""
    keys = os.path.join(places.data, "keys")
    if not all(os.path.isfile(os.path.join(keys, f)) for f in ("boot.key", "boot.pub", "developer.key", "developer.pub")):
        shutil.rmtree(keys, ignore_errors=True)
        for role, number in (("boot", "3"), ("developer", "4")):
            _run(ps + ["keys", "generate", "--role", role, "--out", keys, "--key-id", number], places.source, env, TEST_PASSPHRASE)
    public = os.path.join(places.cache, "pubs")
    shutil.rmtree(public, ignore_errors=True)
    for role, number in (("boot", "3"), ("developer", "4")):
        _run(ps + ["keys", "export-public", "--pub", os.path.join(keys, role + ".pub"), "--role", role, "--key-id", number, "--out", public], places.source, env)
    shutil.copyfile(os.path.join(public, "purr_default_keys.c"), os.path.join(places.source, TRUST_FILE))
    return keys


def config_stamp(source):
    """Changes when the board's settings files do: an old build folder would keep the old settings."""
    digest = hashlib.sha256()
    for name in CONFIG_FILES:
        path = os.path.join(source, name)
        if os.path.isfile(path):
            with open(path, "rb") as fh:
                digest.update(name.encode() + b"\0" + fh.read() + b"\0")
    return digest.hexdigest()


def build(places, keys_dir, ids, passwords, version, new_machine, say):
    """Makes the system and writes it into the machine. `passwords` is emptied as each key's last signature is made."""
    source = places.source
    env = dict(os.environ, PURR_REPO_ROOT=source)
    ps = [sys.executable, os.path.join(source, "purrstrap", "purrstrap.py")]
    idf = idf_py(env)
    os.makedirs(places.parts, exist_ok=True)
    part = lambda name: os.path.join(places.parts, name)                                     # noqa: E731

    def sign(image, role):
        _run(ps + ["keys", "sign", "--key", os.path.join(keys_dir, role + ".key"), "--key-id", str(ids[role]), "--image", image], source, env, passwords[role])

    def module(sources, entry, name, out, flags=""):
        _run(ps + ["modules", "build", "--board", BOARD, "--source", sources, "--entry", entry, "--kind", "driver", "--name", name, "--version", version, "--out", out],
             source, dict(env, PURR_MODULE_CFLAGS=flags))
        sign(out, "developer")

    say("1/4 drivers")
    link = os.path.join(source, "out", "link", "proximity-studio.cat")             # carried inside the system (PurrOS/main/CMakeLists.txt)
    os.makedirs(os.path.dirname(link), exist_ok=True)
    module(",".join(["Modules/drivers/proximity_module.c"] + ["Modules/proximity/%s.c" % p for p in LINK_PARTS]), "proximity_entry", "proximity", link, LINK_FLAGS)
    made = []
    for name, file, entry in DRIVERS:
        module("Modules/drivers/%s.c" % file, entry, name, part(name + ".cat"))
        made.append(part(name + ".cat"))
    passwords.pop("developer", None)
    _run(ps + ["drvpart", "pack", "--out", part("drivers.bin"), "--files", ",".join(made)], source, env)

    say("2/4 the system (a few minutes)")
    stamp, stamp_file = config_stamp(source), os.path.join(places.cache, "config.stamp")
    try:
        with open(stamp_file) as fh:
            stale = fh.read() != stamp
    except OSError:
        stale = True                                        # a build folder from before this command may hold older settings
    boot_dir = os.path.join(places.cache, "boot")
    if stale:
        shutil.rmtree(boot_dir, ignore_errors=True)
    _run(ps + ["coreos", "build", "--board", BOARD, "--profile", "full", "--flavor", "vm"] + (["--clean"] if stale else []), source, env)
    with open(stamp_file, "w") as fh:
        fh.write(stamp)
    _run(ps + ["coreos", "package-component", "--component", "kernel", "--file", os.path.join(source, KERNEL_BUILD, "purros.bin"), "--version", version,
               "--board", BOARD, "--out", part("kernel.cat")], source, env)
    sign(part("kernel.cat"), "boot")
    _run(ps + ["coreos", "slot-image", "--file", part("kernel.cat"), "--board", BOARD, "--slot", "kernel", "--out", part("kernel_slot.bin")], source, env)
    if new_machine:
        _run(ps + trust_args(keys_dir, part("purrcfg.bin"), places.test), source, env, passwords["boot"])
    passwords.pop("boot", None)

    say("3/4 the bootloader")
    _run(idf + ["-B", boot_dir, "-D", "IDF_TARGET=esp32s3", "-D", "SDKCONFIG=" + os.path.join(boot_dir, "sdkconfig"),
                "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board.studio", "build"], os.path.join(source, "bootloader"), env)

    say("4/4 the machine")
    table = partitions(os.path.join(source, "PurrOS", "partitions", BOARD + ".csv"))
    table_at = _table_offset(os.path.join(source, KERNEL_BUILD, "flash_args"))

    def data(path):
        with open(path, "rb") as fh:
            return fh.read()

    parts = [(0, table_at, data(os.path.join(boot_dir, "bootloader", "bootloader.bin"))),
             (table_at, 0x1000, data(os.path.join(source, KERNEL_BUILD, "partition_table", "partition-table.bin"))),
             table["kernel"] + (data(part("kernel_slot.bin")),), table["drivers"] + (data(part("drivers.bin")),)]
    if new_machine:
        parts.append(table["purrcfg"] + (data(part("purrcfg.bin")),))
        if places.test:                                        # a ready account, signed in at every start: trying it needs no set-up
            with open(part("system.conf"), "w") as fh:
                fh.write("login.autologin=studio\n")
            _run([sys.executable, os.path.join(source, "tools", "vm", "make_root.py"), "--out", part("root.bin"), "--blocks", str(table["root"][1] // 4096),
                  "--user", "studio:%s:admin" % secrets.token_urlsafe(12), "--file", "/etc/system.conf=" + part("system.conf")], source, env)
            parts.append(table["root"] + (data(part("root.bin")),))
    assemble(places.flash, parts, new_machine)


def trust_args(keys_dir, out, test=False):
    """A new machine's trust block: signatures enforced, and the real machine locked (hardened), so nothing on it can switch developer mode on.
    A test machine is a developer's instead: it signs itself in, which the system allows only in developer mode."""
    return ["keys", "trust-block", "--key", os.path.join(keys_dir, "boot.key"), "--mode", "enforce", "--dev-mode" if test else "--dev-locked",
            "--installed", "--out", out]


def _table_offset(flash_args):
    with open(flash_args) as fh:
        for line in fh:
            words = line.split()
            if len(words) == 2 and words[1].endswith("partition-table.bin"):
                return int(words[0], 0)
    raise Failed("the system build does not say where its partition table goes")


def emulator_program(folder):
    program = os.path.join(folder, "target", "release", "esp32-emulator" + (".exe" if os.name == "nt" else ""))
    if not os.path.isfile(program):
        raise Failed("there is no emulator at %s (in the ESP32-Emulator folder: cargo build --release, or give --emulator)" % program)
    return program


def only_one(places):
    """Keeps a second window off the same machine (two writers would spoil its flash). The returned file holds the lock."""
    handle = open(os.path.join(places.data, "lock"), "w")
    try:
        import fcntl
        fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except ImportError:
        pass                                                    # Windows: not guarded yet
    except OSError:
        handle.close()
        raise Failed("this Studio machine is already running") from None
    return handle


def stop(machine):
    """Stops the emulator and the QEMU it started (one process group on Linux and macOS), which would otherwise keep writing the machine's flash."""
    if machine.poll() is not None:
        return
    for how in ("SIGTERM", "SIGKILL"):
        try:
            if os.name == "posix":
                os.killpg(machine.pid, getattr(signal, how))
            else:
                machine.kill()
        except ProcessLookupError:
            return
        try:
            machine.wait(10)
            return
        except subprocess.TimeoutExpired:
            pass


def _interrupted(number, frame):
    raise KeyboardInterrupt


def nvs_blank(path, root):
    """True when the machine's NVS partition is erased (0xFF): it holds no saved pairing."""
    if not os.path.isfile(path):
        return True
    off, size = partitions(os.path.join(root, "PurrOS", "partitions", BOARD + ".csv"))["nvs"]
    if os.path.getsize(path) < off + size:
        return True
    with open(path, "rb") as fh:
        fh.seek(off)
        return all(b == 0xFF for b in fh.read(size))


def save_runtime_flash(runtime_flash, dest, before):
    """The emulator copies flash.bin into its run/ folder and runs QEMU on the copy; write it back once stopped so account and pairing persist."""
    try:
        st = os.stat(runtime_flash)
    except OSError:
        return False
    if st.st_size != FLASH_SIZE or (st.st_mtime_ns, st.st_ino) == before:
        return False
    tmp = dest + ".save"
    shutil.copyfile(runtime_flash, tmp)
    os.replace(tmp, dest)
    return True


def offer_pairing(places, helper, machine, asked_for, say):
    """Lets the machine's Studio pair while its window is open, if it has not yet (or --pair). A problem here never closes the window."""
    blank = nvs_blank(places.flash, places.root)
    if blank and (places.state() or {}).get("paired"):
        places.keep(paired=False)
    if not (asked_for or blank or not (places.state() or {}).get("paired") or not helper.link.paired()):
        return
    if not sys.stdin.isatty():
        say("Pairing needs a terminal to compare the six digits in: run `purrstrap studio vm` in one, or `purrstrap studio pair`.")
        return
    say("To pair: on the Studio, choose this computer under NEARBY COMPUTERS, then compare the six digits here.")
    try:
        if helper.pair_while(lambda: machine.poll() is None):
            places.keep(paired=True)
    except Exception as e:                                  # noqa: BLE001 - said, not raised
        say("Pairing stopped (%s); `purrstrap studio vm --pair` tries again." % e)


def machine_env(places, say):
    """What the emulator is started with: never a passphrase and, for the real machine, nothing from the shell that opens it to the network."""
    env = dict(os.environ, ESP32_EFUSE=places.efuse, ESP32_SERIAL_LOG=places.serial_log)
    env.pop(SECRET, None)
    if not places.test:
        for name in INBOUND:
            if env.pop(name, None) is not None:
                say("Left %s from your shell out: it could open a way into the machine." % name)
    return env


def run_machine(places, program, board_file, helper, pair, say, lock):
    """The window and, while it is open, the helper. `helper` may be None (another one already runs)."""
    if not os.path.isfile(places.efuse):
        with open(places.efuse, "wb") as fh:
            fh.write(bytes(336))
    env = machine_env(places, say)
    how = {"start_new_session": True, "pass_fds": (lock.fileno(),)} if os.name == "posix" else {}     # the machine holds the lock while it lives
    emu_dir = os.path.dirname(os.path.dirname(os.path.dirname(program)))
    runtime_flash = os.path.join(emu_dir, "run", "flash.bin")
    try:
        st0 = os.stat(runtime_flash)
        before_flash = (st0.st_mtime_ns, st0.st_ino)
    except OSError:
        before_flash = None
    with open(places.window_log, "w") as log:
        machine = subprocess.Popen([program, places.flash, board_file, "--run", "--meow"], cwd=emu_dir,
                                   env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, **how)
    before = {}
    try:
        for name in ("SIGTERM", "SIGHUP"):                  # a closed terminal or a kill stops the window too
            if hasattr(signal, name):
                try:
                    before[name] = signal.signal(getattr(signal, name), _interrupted)
                except ValueError:                          # not the main thread
                    pass
        if helper is not None:
            threading.Thread(target=helper.serve, daemon=True).start()
            offer_pairing(places, helper, machine, pair, say)
        say("The Studio is running. Close its window (or press Ctrl-C here) to stop.")
        machine.wait()
        if machine.returncode != 0:
            raise Failed("the emulator stopped with %s; see %s" % (machine.returncode, places.window_log))
    except KeyboardInterrupt:
        say("Stopping the Studio.")
    finally:
        stop(machine)
        save_runtime_flash(runtime_flash, places.flash, before_flash)
        for name, old in before.items():
            signal.signal(getattr(signal, name), old)


def main(say, root, build_it, test_keys, fresh, pair, run, keys, dev_dir, emulator, version):
    """The whole command; `say` prints one line. Returns normally, or raises Failed."""
    places = Places(root, test_keys)
    os.makedirs(places.data, exist_ok=True)
    lock = only_one(places)
    try:
        if fresh:
            for path in (places.flash, places.efuse, places.state_file):
                if os.path.exists(path):
                    os.remove(path)
            shutil.rmtree(os.path.join(places.data, "helper"), ignore_errors=True)
        state = places.state()
        new_machine = state is None or not os.path.isfile(places.flash)
        program = emulator_program(emulator or os.environ.get("PURR_EMULATOR") or os.path.expanduser("~/Projects/ESP32-Emulator")) if run else None
        if not test_keys:
            keys_dir = os.path.join(root, keys) if keys else os.path.join(root, "signing_keys", "new")
            if not keys and not os.path.isdir(keys_dir):
                keys_dir = os.path.join(root, "signing_keys")
        head = subprocess.run(["git", "-C", root, "log", "-1", "--format=%h"], capture_output=True, text=True).stdout.strip()

        if build_it or new_machine or not os.path.isfile(os.path.join(places.source, TRUST_FILE)):     # the last: a test machine whose cache was deleted
            if not os.environ.get("IDF_PATH"):
                raise Failed("building needs ESP-IDF: run this from its shell (. $IDF_PATH/export.sh)")
            if test_keys:
                say("Copying the source for the test build")
                sync_source(root, places.source)
                env = dict(os.environ, PURR_REPO_ROOT=places.source)
                keys_dir = make_test_keys(places, [sys.executable, os.path.join(places.source, "purrstrap", "purrstrap.py")], env)
            ids = key_ids(keys_dir, os.path.join(places.source, TRUST_FILE))
            public = raw_public_key(os.path.join(keys_dir, "boot.pub")).hex()
            if not new_machine and state.get("boot_key") != public:
                raise Failed("this machine trusts another boot key; --fresh makes a new one")
            passwords = {role: TEST_PASSPHRASE if test_keys else ask_passphrase(keys_dir, role) for role in ("boot", "developer")}
            build(places, keys_dir, ids, passwords, version, new_machine, say)
            places.keep(boot_key=public, commit=head, paired=False if new_machine else (state or {}).get("paired", False))
            say("Built: %s" % places.flash)
        else:
            if test_keys:
                keys_dir = os.path.join(places.data, "keys")
            if state.get("commit") != head:
                say("This machine's system was built at %s; the source is at %s now. --build updates it." % (state.get("commit"), head))
        if not run:
            return

        import studio_helper                                    # puts tools/purrlink on the path
        from studio_actions import Studio
        helper = None
        try:
            folder = os.path.join(root, dev_dir) if dev_dir else os.path.join(places.data, "devrepo") if test_keys else os.path.join(root, "rel", "devrepo")
            studio = Studio(root, folder, keys_dir, os.path.join(places.cache, "out"), trust_file=os.path.join(places.source, TRUST_FILE))
            helper = studio_helper.Helper(studio, state_dir=os.path.join(places.data, "helper") if test_keys else None, log=say)
        except studio_helper.purrlink.Fail as e:
            say("No helper started (%s); the Studio uses the one that runs, if any." % e)
        try:
            if test_keys:
                say("Test machine: throwaway keys, publishes to %s. When the Studio asks for a passphrase, type: %s" % (folder, TEST_PASSPHRASE))
            run_machine(places, program, os.path.join(root, "tools", "studio", "purr-studio.toml"), helper, pair, say, lock)
        finally:
            if helper is not None:
                helper.close()
    finally:
        lock.close()
