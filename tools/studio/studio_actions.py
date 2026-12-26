"""What the host helper does for PURR Studio (Studio/SPEC.md): a fixed list of actions with checked arguments, each run as a program with
an argument list, never through a shell. Nothing the Studio sends is used as a path or a command."""
import collections
import hashlib
import os
import re
import signal
import subprocess
import sys
import threading
import tomllib

PROFILES = ("minimal", "recovery", "full")
FLAVORS = ("standard", "vm")
VERSION_RE = re.compile(r"\d{1,3}\.\d{1,3}\.\d{1,3}")
# which part of a published system a build of each profile is (purrstrap dev ota)
PART = {"full": "--kernel-bin", "minimal": "--loader-bin", "recovery": "--kittenos-bin"}
# The parts of a system (Studio/SPEC.md, "Actions"): three firmware images, named by their build profile, and what a board needs around them.
FIRMWARE = {"kernel": "full", "loader": "minimal", "kittenos": "recovery"}
PARTS = tuple(FIRMWARE) + ("drivers", "bootmenu", "bootloader")
BOOTMENU_BOARDS = ("tdeck", "tdeck_plus", "waveshare154", "playtime")        # `purrstrap bootpkg build`'s boards
NO_RECOVERY_BOARDS = ("heltec_v3",)         # its image has no Broken Kitty and no KittenOS (tools/hw/make_heltec_image.sh)

# What a board's kernel carries inside it (out/link/, PurrOS/main/CMakeLists.txt), built as tools/hw/build_board_image.sh builds it: a driver as
# (file, module name, sources, entry, flags), an app by its name.
_PX = ",".join(["Modules/drivers/proximity_module.c"] + ["Modules/proximity/%s.c" % n for n in
               ("purr_prox", "purr_px_pair", "purr_px_crypto", "purr_px_link", "purr_px_setup", "uecc/px_uecc", "px_libc")])
_PX_SMALL = "-DPURR_PX_MSG_MAX=512 -DPURR_PX_FRAG_MAX=3 -DPURR_PXL_SESSIONS=1 -DPURR_PXL_STREAMS=1 "
_PX_AS = "-DPURR_PX_MODULE_CLASS=PURR_PX_CLASS_%s -DPURR_PX_MODULE_CAPS=PURR_PX_CAP_%s"
_TDECK = (("proximity", "proximity", _PX, "proximity_entry", ""),
          ("lora-sx126x", "lora-sx126x", "Modules/drivers/lora_sx126x_module.c", "lora_sx126x_entry", ""), "meshtastic")
CARRIED = {"tdeck_plus": _TDECK, "tdeck": _TDECK,
           "heltec_v3": (("proximity-node", "proximity", _PX, "proximity_entry", _PX_SMALL + _PX_AS % ("HELTEC", "SHELL")),),
           "waveshare154": (("proximity-epd", "proximity", _PX, "proximity_entry", _PX_AS % ("S3", "SHARE")),)}
CARRIED_FILES = ("proximity", "proximity-node", "proximity-epd", "lora-sx126x", "meshtastic")
# A board whose image carries drivers that the SDK's list does not have (purrsdk/drivers.py), as tools/hw/build_board_image.sh packs them.
HW_DRIVERS = {"waveshare154": (("es8311", "Modules/drivers/es8311_module.c", "es8311_entry"),)}
_REMOVE = "import os, sys\nfor p in sys.argv[1:]:\n    if os.path.exists(p):\n        os.remove(p)"
_EMBEDDED = ("import sys\ntext = open(sys.argv[1], errors='replace').read()\nmissing = [d for d in sys.argv[2:] if d + '=1' not in text]\n"
             "if missing:\n    sys.exit('studio: the kernel was built without ' + ', '.join(missing))")
SECRET = "PURRSTRAP_KEY_PASSWORD"
KEEP_LINES = 2000


class Refused(Exception):
    """The request is not one the helper carries out; the message goes to the Studio."""


def _embedded(build_dir):
    """Which carried files a configured build embeds (their PURR_EMBED_ names), or None when it has not been configured."""
    try:
        with open(os.path.join(build_dir, "compile_commands.json"), errors="replace") as fh:
            text = fh.read()
    except OSError:
        return None
    return {name for name in ("PURR_EMBED_PROXIMITY", "PURR_EMBED_LORA_SX126X", "PURR_EMBED_MESHTASTIC") if name + "=1" in text}


def trusted_keys(source):
    """{the 64 raw bytes of a public key: (key id, role)} from the key list built into the system."""
    found = {}
    try:
        with open(source) as fh:
            text = fh.read()
    except OSError:
        return found
    for m in re.finditer(r"\.key_id\s*=\s*(\d+)\s*,\s*\.role\s*=\s*PURR_ROLE_([A-Z_]+)\s*,\s*\.pub\s*=\s*\{([^}]*)\}", text):
        raw = bytes(int(v, 16) for v in re.findall(r"0x([0-9a-fA-F]{1,2})", m.group(3)))
        if len(raw) == 64:
            found.setdefault(raw, (int(m.group(1)), m.group(2).lower()))
    return found


def raw_public_key(path):
    from cryptography.hazmat.primitives import serialization
    with open(path, "rb") as fh:
        numbers = serialization.load_pem_public_key(fh.read()).public_numbers()
    return numbers.x.to_bytes(32, "big") + numbers.y.to_bytes(32, "big")


class Job:
    """One or more programs run in order; their output is kept (the newest lines) and numbered so a session can follow it."""

    def __init__(self, ident, title, steps, done=None, shorten=None):
        self.id, self.title, self.steps, self.done = ident, title, steps, done
        self.shorten = shorten or (lambda text: text)
        self.state, self.rc, self.artifact = "running", None, None
        self.lines = collections.deque(maxlen=KEEP_LINES)
        self.count = 0
        self.lock = threading.Lock()
        self.process, self.cancelled = None, False
        self.finished = threading.Event()

    def add(self, line):
        with self.lock:
            self.lines.append(self.shorten(line)[:400])
            self.count += 1

    def since(self, number, limit=40):
        """(the next number, how many lines were lost, up to `limit` lines from `number` on)."""
        with self.lock:
            first = self.count - len(self.lines)
            start = max(number, first)
            out = [self.lines[i - first] for i in range(start, min(self.count, start + limit))]
            return start + len(out), start - number, out

    def brief(self, tail=20):
        with self.lock:
            lines = list(self.lines)[-tail:] if tail else []
        out = {"job": self.id, "title": self.title, "state": self.state, "rc": self.rc, "tail": lines}
        if self.artifact:
            out["artifact"] = public(self.artifact)
        return out

    def cancel(self):
        self.cancelled = True
        self._kill()

    def _kill(self):
        process = self.process
        if process is None or process.poll() is not None:
            return
        try:
            os.killpg(process.pid, signal.SIGTERM)
            threading.Timer(5.0, lambda: process.poll() is None and os.killpg(process.pid, signal.SIGKILL)).start()
        except (OSError, AttributeError):               # no process groups (Windows)
            process.terminate()

    def run(self):
        rc = 0
        try:
            for step in self.steps:
                if self.cancelled:
                    break
                rc = self._step(step)
                if rc != 0:
                    break
            if rc == 0 and not self.cancelled and self.done:
                self.artifact = self.done()
        except Exception as e:                          # a job never takes the helper down
            self.add("studio: %s" % e)
            rc = 1
        finally:
            for step in self.steps:
                step.pop("secret", None)
            self.rc = rc
            self.state = "cancelled" if self.cancelled else "done" if rc == 0 else "failed"
            self.finished.set()

    def _step(self, step):
        secret = step.get("secret")
        env = dict(os.environ, PYTHONUNBUFFERED="1", GIT_TERMINAL_PROMPT="0")
        env.pop(SECRET, None)                                  # a passphrase left in the helper's own shell is no job's
        env.update(step.get("env", {}))
        env.pop(SECRET, None)                           # only a signing step has it, and only the one asked for
        if secret is not None:
            env[SECRET] = secret
        self.process = subprocess.Popen(step["argv"], cwd=step["cwd"], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, errors="replace", start_new_session=True)
        env.pop(SECRET, None)
        if self.cancelled:                              # cancelled while it was starting: there was nothing to stop yet
            self._kill()
        lower_priority(self.process.pid)
        for line in self.process.stdout:
            line = line.rstrip("\n")
            self.add(line.replace(secret, "[passphrase]") if secret else line)
        return self.process.wait()


def lower_priority(pid):
    """A build leaves the computer usable and a core free: the Studio's emulator needs it (plan5.md)."""
    try:
        os.setpriority(os.PRIO_PROCESS, pid, 10)
        cores = sorted(os.sched_getaffinity(0))
        if len(cores) > 1:
            os.sched_setaffinity(pid, cores[:-1])
    except (OSError, AttributeError):
        pass


def public(artifact):
    """What the Studio is told about a built file: never its path."""
    return {k: v for k, v in artifact.items() if k != "path"}


class Studio:
    def __init__(self, root, dev_dir, keys_dir, out_dir, trust_file=None, python=None):
        self.root, self.dev_dir, self.keys_dir, self.out_dir = root, dev_dir, keys_dir, out_dir
        self.trust_file = trust_file or os.path.join(root, "PurrOS", "components", "coreos", "keys", "purr_default_keys.c")
        self.python = python or sys.executable
        self.lock = threading.Lock()
        self.jobs, self.job = 0, None
        self.artifacts = collections.OrderedDict()
        self.made = 0
        sys.path.insert(0, os.path.join(root, "purrstrap"))
        from scripts import coreos
        self.coreos = coreos
        os.makedirs(out_dir, mode=0o700, exist_ok=True)
        # name: (handler, required arguments, optional arguments)
        self.actions = {
            "status": (self.status, (), ()),
            "source.pull": (self.source_pull, (), ()),
            "system.build": (self.system_build, ("board",), ("profile", "flavor", "part", "key", "password", "version")),
            "system.publish": (self.system_publish, ("artifact", "version"), ("key", "password")),
            "app.build": (self.app_build, ("app",), ("board",)),
            "app.sign": (self.app_sign, ("artifact", "key", "password"), ()),
            "app.publish": (self.app_publish, ("artifact",), ()),
            "job.cancel": (self.job_cancel, ("job",), ()),
        }

    def handle(self, action, args):
        if not isinstance(action, str) or action not in self.actions:
            raise Refused("no such action")
        handler, need, may = self.actions[action]
        if not isinstance(args, dict) or set(args) - set(need) - set(may) or set(need) - set(args):
            raise Refused("%s takes: %s" % (action, ", ".join(need + tuple("[%s]" % m for m in may)) or "nothing"))
        for name, value in args.items():
            kind = int if name in ("artifact", "job") else str
            if type(value) is not kind or (kind is str and not 0 < len(value) <= 128):
                raise Refused("'%s' is not right" % name)
        return handler(**args)

    # ---- what there is

    def _git(self, *args):
        r = subprocess.run(["git", "-C", self.root] + list(args), capture_output=True, text=True, timeout=20)
        return r.stdout.strip() if r.returncode == 0 else ""

    def repo(self):
        commit, _, subject = self._git("log", "-1", "--format=%h%x09%s").partition("\t")
        out = {"branch": self._git("rev-parse", "--abbrev-ref", "HEAD"), "commit": commit, "subject": subject[:100],
               "changed": len(self._git("status", "--porcelain", "--untracked-files=no").splitlines())}
        counts = self._git("rev-list", "--left-right", "--count", "@{upstream}...HEAD").split()
        if len(counts) == 2:
            out["behind"], out["ahead"] = int(counts[0]), int(counts[1])
        return out

    def apps(self):
        folder = os.path.join(self.root, "Apps")
        if not os.path.isdir(folder):
            return []
        return sorted(n for n in os.listdir(folder) if os.path.isfile(os.path.join(folder, n, "manifest.toml")))

    def keys(self):
        """Names and ids only: what is in the keys folder never leaves this computer."""
        trusted, out = trusted_keys(self.trust_file), []
        if not os.path.isdir(self.keys_dir):
            return out
        for name in sorted(os.listdir(self.keys_dir)):
            public_half = os.path.join(self.keys_dir, name[:-4] + ".pub")
            if not name.endswith(".key") or not os.path.isfile(public_half):
                continue
            try:
                known = trusted.get(raw_public_key(public_half))
            except (OSError, ValueError):
                continue
            out.append({"name": name[:-4], "id": known[0] if known else None, "role": known[1] if known else None})
        return out

    def folder_name(self, folder):
        """A folder as the Studio shows it: from the repository when it is inside, else just its name."""
        rel = os.path.relpath(folder, self.root)
        return os.path.basename(os.path.abspath(folder)) if rel.startswith("..") else rel.replace(os.sep, "/")

    def shorten(self, text):
        """Text for the Studio without this computer's folder names: a small screen has no room for them, and they need not leave it."""
        pairs = [(os.path.abspath(f), self.folder_name(f)) for f in (self.out_dir, self.dev_dir, self.keys_dir)]
        pairs += [(os.path.abspath(self.root) + os.sep, ""), (os.path.expanduser("~"), "~")]
        for long, short in sorted(pairs, key=lambda pair: -len(pair[0])):
            if len(long) > 1:
                text = text.replace(long, short)
        return text

    def status(self):
        return {"repo": self.repo(), "boards": sorted(self.coreos.BOARDS), "profiles": list(PROFILES), "flavors": list(FLAVORS),
                "apps": self.apps(), "keys": self.keys(), "keys_dir": self.folder_name(self.keys_dir), "artifacts": [public(a) for a in self.artifacts.values()],
                "job": self.job.brief() if self.job else None}

    # ---- jobs

    def _start(self, title, steps, done=None):
        with self.lock:
            if self.job and self.job.state == "running":
                raise Refused("busy: %s is still running" % self.job.title)
            self.jobs += 1
            self.job = job = Job(self.jobs, title, steps, done, self.shorten)
        threading.Thread(target=job.run, daemon=True).start()
        return {"job": job.id, "title": title}

    def job_cancel(self, job):
        if not self.job or self.job.id != job or self.job.state != "running":
            raise Refused("that job is not running")
        self.job.cancel()
        return {}

    def _purrstrap(self, *args, secret=None):
        step = {"argv": [self.python, os.path.join(self.root, "purrstrap", "purrstrap.py")] + list(args), "cwd": self.root}
        if secret is not None:
            step["secret"] = secret
        return step

    def _out(self, name):
        with self.lock:
            self.made += 1
            folder = os.path.join(self.out_dir, "%d-%d" % (os.getpid(), self.made))
        os.makedirs(folder, mode=0o700, exist_ok=True)
        return os.path.join(folder, name)

    def _keep(self, path, **facts):
        digest = hashlib.sha256()
        with open(path, "rb") as fh:
            for block in iter(lambda: fh.read(65536), b""):
                digest.update(block)
        with self.lock:
            number = len(self.artifacts) + 1
            self.artifacts[number] = artifact = dict(facts, artifact=number, path=path, size=os.path.getsize(path),
                                                     sha256=digest.hexdigest(), commit=self._git("rev-parse", "--short", "HEAD"))
        return artifact

    def _artifact(self, number, kind):
        artifact = self.artifacts.get(number)
        if artifact is None or artifact["kind"] != kind:
            raise Refused("there is no built %s with that number" % kind)
        return artifact

    def _key(self, name, want_boot):
        """The key's file and id. The boot key signs systems and nothing else."""
        for key in self.keys():
            if key["name"] == name:
                if key["id"] is None:
                    raise Refused("the system does not trust the key '%s'" % name)
                if (key["role"] == "boot") != want_boot:
                    raise Refused("a system is signed with the boot key" if want_boot else "the boot key does not sign apps")
                return os.path.join(self.keys_dir, name + ".key"), str(key["id"])
        raise Refused("no key called '%s'" % name)

    def _facts(self, app):
        with open(os.path.join(self.root, "Apps", app, "manifest.toml"), "rb") as fh:
            return tomllib.load(fh)

    def _app_steps(self, app, board, out):
        """As the repository's apps are built (tools/vm/publish_apps.sh): their own script where there is one, else modules build."""
        script = os.path.join(self.root, "tools", app, "build.sh")
        if os.path.isfile(script):                      # Doom and Maps: several sources and their own flags; they build for any board
            return [{"argv": ["/bin/sh", script, out], "cwd": self.root, "env": {"PYTHON": self.python}}]
        facts = self._facts(app)
        source, steps = os.path.join("Apps", app, app + ".c"), []
        if os.path.isdir(os.path.join(self.root, "Apps", app, "ui")):       # its screens are described apart and compiled in (plan6.md)
            screens = os.path.join(os.path.dirname(out), "ui")
            steps.append(self._purrstrap("uidesc", "build", "--project", os.path.join("Apps", app), "--out", screens))
            source += "," + os.path.join(screens, "ui_blobs.c")
        steps.append(self._purrstrap("modules", "build", "--board", board, "--source", source, "--entry", str(facts.get("entry", app + "_entry")),
                                     "--kind", "app", "--name", app, "--version", str(facts.get("version", "0.1.0")), "--out", out))
        return steps

    # ---- the actions

    def source_pull(self):
        return self._start("Pull the latest source", [{"argv": ["git", "-C", self.root, "pull", "--ff-only"], "cwd": self.root}])

    def system_build(self, board, profile="full", flavor="", part="", key="", password="", version="1.3.0"):
        """One part of a system. Without `part`, the firmware image of `profile` alone (an app of the Studio from before parts)."""
        if part and part not in PARTS:
            raise Refused("no such part")
        profile = FIRMWARE.get(part, profile)
        flavor = flavor or ("vm" if board == "studio" else "standard")
        if board not in self.coreos.BOARDS or profile not in PROFILES or flavor not in FLAVORS:
            raise Refused("no such board, profile or flavor")
        if board == "studio" and flavor != "vm":
            raise Refused("the studio board exists only in the virtual machine (flavor vm)")
        if profile != "full" and board in NO_RECOVERY_BOARDS:
            raise Refused("this board has no Broken Kitty and no KittenOS")
        if not VERSION_RE.fullmatch(version):
            raise Refused("a version is like 1.3.0")
        if part == "drivers":
            return self._drivers_build(board, version, key, password)
        if part == "bootmenu":
            return self._bootmenu_build(board)
        if part == "bootloader":
            return self._bootloader_build(board)
        build_dir = os.path.join(self.root, "PurrOS", self.coreos.build_dir_name(board, profile, flavor))
        step = self._purrstrap("coreos", "build", "--board", board, "--profile", profile, "--flavor", flavor)
        steps, facts = [step], {"part": part} if part else {}
        if part == "kernel" and board in CARRIED:
            if not key or not password:
                raise Refused("this kernel carries drivers signed with the developer key: give it and its passphrase")
            keyfile, key_id = self._key(key, want_boot=False)
            wanted = {"PURR_EMBED_" + ("PROXIMITY" if n.startswith("proximity") else n.upper().replace("-", "_"))
                      for n in (item if isinstance(item, str) else item[0] for item in CARRIED[board])}
            configured = _embedded(build_dir)
            if configured is not None and configured != wanted:     # CMake notices a carried file that appeared or left only when configured afresh
                step["argv"].append("--clean")
            check = [self.python, "-I", "-c", _EMBEDDED, os.path.join(build_dir, "compile_commands.json")] + sorted(wanted)
            steps = self._carried_steps(board, version, keyfile, key_id, password) + [step, {"argv": check, "cwd": self.root}]
        built = os.path.join(build_dir, "purros.bin")
        return self._start("Build %s (%s)" % (board, profile), steps,
                           lambda: self._keep(built, kind="system", name="purros.bin", board=board, profile=profile, **facts))

    def _carried_steps(self, board, version, keyfile, key_id, password):
        """What the board's kernel carries, built and signed into out/link/; what another board's build left there is removed."""
        link = os.path.join(self.root, "out", "link")
        os.makedirs(link, exist_ok=True)
        names = [item if isinstance(item, str) else item[0] for item in CARRIED[board]]
        stale = [os.path.join(link, n + ".cat") for n in CARRIED_FILES if n not in names]
        steps = [{"argv": [self.python, "-I", "-c", _REMOVE] + stale, "cwd": self.root}]
        for item, name in zip(CARRIED[board], names):
            out = os.path.join(link, name + ".cat")
            if isinstance(item, str):
                steps += self._app_steps(item, board, out)
            else:
                _, module, source, entry, flags = item
                step = self._purrstrap("modules", "build", "--board", board, "--source", source, "--entry", entry, "--kind", "driver",
                                       "--name", module, "--version", version, "--out", out)
                step["env"] = {"PURR_MODULE_CFLAGS": flags}
                steps.append(step)
            steps.append(self._purrstrap("keys", "sign", "--key", keyfile, "--image", out, "--key-id", key_id, secret=password))
        return steps

    def _drivers_build(self, board, version, key, password):
        """The drivers partition and the system modules, signed with the developer key as they are built."""
        if not key or not password:
            raise Refused("drivers are signed with the developer key: give it and its passphrase")
        keyfile, key_id = self._key(key, want_boot=False)
        image = self._out("drivers-%s.bin" % board)
        folder = os.path.join(os.path.dirname(image), "modules")
        tools = os.path.join(self.root, "tools", "release")
        signing = ["--board", board, "--key", keyfile, "--key-id", key_id]
        if board in HW_DRIVERS:
            steps, packed = [], []
            for name, source, entry in HW_DRIVERS[board]:
                cat = os.path.join(os.path.dirname(image), name + ".cat")
                steps.append(self._purrstrap("modules", "build", "--board", board, "--source", source, "--entry", entry, "--kind", "driver",
                                             "--name", name, "--version", version, "--out", cat))
                steps.append(self._purrstrap("keys", "sign", "--key", keyfile, "--image", cat, "--key-id", key_id, secret=password))
                packed.append(cat)
            steps.append(self._purrstrap("drvpart", "pack", "--out", image, "--files", ",".join(packed)))
        else:
            steps = [{"argv": [self.python, os.path.join(tools, "make_drivers_partition.py")] + signing + ["--version", version, "--out", image],
                      "cwd": self.root, "secret": password}]
        steps.append({"argv": [self.python, os.path.join(tools, "system_modules.py")] + signing + ["--out", folder, "--no-inc"],
                      "cwd": self.root, "secret": password})
        return self._start("Build the drivers and system modules for %s" % board, steps,
                           lambda: self._keep(image, kind="system", name=os.path.basename(image), board=board, part="drivers",
                                              modules=os.path.join(folder, board)))

    def _bootmenu_build(self, board):
        if board not in BOOTMENU_BOARDS:
            raise Refused("this board has no boot menu")
        image = self._out("bootpkg.bin")
        step = self._purrstrap("bootpkg", "build", "--board", board, "--out", os.path.dirname(image))
        return self._start("Build the boot menu for %s" % board, [step],
                           lambda: self._keep(image, kind="system", name="bootpkg.bin", board=board, part="bootmenu"))

    def _bootloader_build(self, board):
        if not os.environ.get("IDF_PATH"):
            raise Refused("building the bootloader needs the helper to run from an ESP-IDF shell")
        venv = os.environ.get("IDF_PYTHON_ENV_PATH")
        python = os.path.join(venv, "Scripts" if os.name == "nt" else "bin", "python") if venv else self.python
        source, out = os.path.join(self.root, "bootloader"), os.path.join(self.root, "bootloader", "build_" + board)
        step = {"argv": [python, os.path.join(os.environ["IDF_PATH"], "tools", "idf.py"), "-B", out, "-D", "IDF_TARGET=" + self.coreos.BOARDS[board],
                         "-D", "SDKCONFIG=" + os.path.join(out, "sdkconfig"), "-D", "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.board." + board,
                         "build"], "cwd": source}
        built = os.path.join(out, "bootloader", "bootloader.bin")
        return self._start("Build the bootloader for %s" % board, [step],
                           lambda: self._keep(built, kind="system", name="bootloader.bin", board=board, part="bootloader"))

    def app_build(self, app, board="any"):
        if app not in self.apps():
            raise Refused("no such app")
        if board != "any" and board not in self.coreos.BOARDS:
            raise Refused("no such board")
        out = self._out(app + ".cat")
        steps = self._app_steps(app, board, out)
        return self._start("Build %s" % app, steps, lambda: self._keep(out, kind="app", name=app, board=board, signed=False))

    def app_sign(self, artifact, key, password):
        app = self._artifact(artifact, "app")
        keyfile, key_id = self._key(key, want_boot=False)
        out = self._out(app["name"] + ".cat")
        step = self._purrstrap("keys", "sign", "--key", keyfile, "--image", app["path"], "--out", out, "--key-id", key_id, secret=password)
        return self._start("Sign %s with key %s" % (app["name"], key_id), [step],
                           lambda: self._keep(out, kind="app", name=app["name"], board=app["board"], signed=True, key_id=int(key_id)))

    def app_publish(self, artifact):
        app = self._artifact(artifact, "app")
        if not app["signed"]:
            raise Refused("sign it first: devices refuse an unsigned app")
        facts = self._facts(app["name"])
        step = self._purrstrap("dev", "publish", "--file", app["path"], "--dir", self.dev_dir, "--title", app["name"].capitalize(),
                               "--desc", str(facts.get("description", "")), "--manifest", os.path.join("Apps", app["name"], "manifest.toml"))
        return self._start("Publish %s to the dev server" % app["name"], [step])

    def system_publish(self, artifact, version, key="", password=""):
        system = self._artifact(artifact, "system")
        part = system.get("part") or {p: name for name, p in FIRMWARE.items()}[system["profile"]]
        if part == "bootloader":
            raise Refused("the bootloader is not published: updating it over the air is off, so flash it over USB")
        if not VERSION_RE.fullmatch(version):
            raise Refused("a version is like 1.3.0")
        publish = ["dev", "ota", "--version", version, "--dir", self.dev_dir, "--board", system["board"]]
        if part == "drivers":                       # signed as they were built; the update wants a boot key named, and signs nothing with it
            boot = next((k for k in self.keys() if k["role"] == "boot" and k["id"] is not None), None)
            if boot is None:
                raise Refused("there is no boot key the system trusts")
            step = self._purrstrap(*publish, "--key", os.path.join(self.keys_dir, boot["name"] + ".key"), "--key-id", str(boot["id"]),
                                   "--drivers", system["path"], "--modules", system["modules"])
            return self._start("Publish the drivers and system modules for %s" % system["board"], [step])
        if not key or not password:
            raise Refused("this part is signed with the boot key: give it and its passphrase")
        keyfile, key_id = self._key(key, want_boot=True)
        with_key = publish + ["--key", keyfile, "--key-id", key_id]
        if part == "bootmenu":                      # signed here, then hosted as it is
            steps = [self._purrstrap("keys", "sign", "--key", keyfile, "--image", system["path"], "--key-id", key_id, secret=password),
                     self._purrstrap(*with_key, "--bootpkg", system["path"])]
        else:
            steps = [self._purrstrap(*with_key, PART[FIRMWARE[part]], system["path"], secret=password)]
        return self._start("Sign %s %s with key %s and publish it" % (system["board"], version, key_id), steps)
