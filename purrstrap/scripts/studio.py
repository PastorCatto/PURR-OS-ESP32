"""purrstrap studio - PURR Studio (Studio/SPEC.md). `studio vm` builds the Studio's machine and runs it with its helper; `studio pair` and `studio serve` are the
helper on its own."""
import os
import sys

from lib.model import Script, Action, Param

PORT = 47810


def _helper(ctx, dir="rel/devrepo", keys="", port=PORT):
    sys.path.insert(0, os.path.join(ctx.repo_root, "tools", "studio"))
    import studio_helper
    from studio_actions import Studio
    if not keys:
        keys = os.path.join("signing_keys", "new")
        if not os.path.isdir(os.path.join(ctx.repo_root, keys)):
            keys = "signing_keys"
    cache = os.path.join(os.environ.get("XDG_CACHE_HOME", os.path.expanduser("~/.cache")), "purr-studio")
    studio = Studio(ctx.repo_root, os.path.join(ctx.repo_root, dir), os.path.join(ctx.repo_root, keys), os.path.join(cache, "out"))
    return studio_helper, studio_helper.Helper(studio, port=port, log=lambda text: print(text, flush=True))


def _run(ctx, what, **options):
    """Starts the helper, does `what` with it and closes it; a problem is one line, not a traceback."""
    try:
        module, helper = _helper(ctx, **options)
    except Exception as e:                              # no compiler for the link library, the port taken, ...
        ctx.error(str(e))
        return 1
    try:
        return what(module, helper)
    except KeyboardInterrupt:
        return 0
    finally:
        helper.close()


def vm(ctx, build, test_keys, fresh, pair, run, keys, dir, emulator, version):
    sys.path.insert(0, os.path.join(ctx.repo_root, "tools", "studio"))
    import studio_vm
    try:
        studio_vm.main(lambda text: print(text, flush=True), ctx.repo_root, build, test_keys, fresh, pair, run, keys, dir, emulator, version)
    except studio_vm.Failed as e:
        ctx.error(str(e))
        return 1
    except KeyboardInterrupt:                               # at a passphrase prompt or in the middle of a build
        ctx.error("stopped")
        return 1
    return 0


def serve(ctx, dir, keys, port):
    def go(module, helper):
        paired = helper.link.paired()
        if not paired:
            ctx.error("no Studio is paired with this computer yet: run `purrstrap studio pair` first")
            return 1
        ctx.info("PURR Studio's helper, on this computer only (port %d). It answers: %s. Ctrl-C stops it."
                 % (helper.port, ", ".join(p.label for p in paired)))
        helper.serve()
        return 0
    return _run(ctx, go, dir=dir, keys=keys, port=port)


def pair(ctx, seconds, port):
    def go(module, helper):
        ctx.info("Waiting for PURR Studio to ask (this computer is %s). In the Studio, choose this computer to pair." % helper.link.me()[1])
        if helper.pair(seconds):
            return 0
        ctx.error("nothing was paired")
        return 1
    return _run(ctx, go, port=port)


def devices(ctx, port):
    def go(module, helper):
        for p in helper.link.paired():
            ctx.info("%s  %s" % (p.label, p.ident.hex()))
        return 0
    return _run(ctx, go, port=port)


def forget(ctx, name, port):
    def go(module, helper):
        found = helper.link.find(name)
        if found is None or not helper.link.call("pxs_forget", found.ident):
            ctx.error("no paired device called '%s'" % name)
            return 1
        ctx.ok("forgot %s" % name)
        return 0
    return _run(ctx, go, port=port)


_PORT = Param("port", "int", default=PORT, help="the port the Studio dials (TCP, and UDP for pairing)")

SCRIPT = Script(
    name="studio",
    title="PURR Studio",
    description="PURR Studio: its machine in the emulator, and the host helper that builds, signs and publishes when the paired Studio asks.",
    requires=("cryptography",),
    actions=(
        Action("vm", "Run the Studio", vm, help="build the Studio's machine if there is none, and run it in the emulator with its helper",
               params=(Param("build", "bool", default=False, help="build the system again; the machine keeps its account and pairing (asks for the passphrases)"),
                       Param("test_keys", "bool", default=False, help="a separate test machine with throwaway keys and a ready account; nothing real is used"),
                       Param("fresh", "bool", default=False, help="forget the machine first: its account, files and pairing"),
                       Param("pair", "bool", default=False, help="offer pairing again"),
                       Param("run", "bool", default=True, help="open the window when ready (--no-run only builds)"),
                       Param("keys", "path", default="", help="the folder of signing keys (default: signing_keys)"),
                       Param("dir", "path", default="", help="the dev server folder publishing goes to (default: rel/devrepo; test machines have their own)"),
                       Param("emulator", "path", default="", help="the ESP32-Emulator folder (default: $PURR_EMULATOR, else ~/Projects/ESP32-Emulator)"),
                       Param("version", "str", default="1.3", help="the version the system is signed as"))),
        Action("serve", "Serve", serve, help="answer the paired Studio (this computer only) until stopped",
               params=(Param("dir", "path", default="rel/devrepo", help="the dev server folder publishing goes to"),
                       Param("keys", "path", default="", help="the folder of signing keys (default: signing_keys)"),
                       _PORT)),
        Action("pair", "Pair a Studio", pair, help="let one Studio pair, with six digits to compare",
               params=(Param("seconds", "int", default=120, help="how long to wait for it"), _PORT)),
        Action("devices", "Paired Studios", devices, help="list what may use this helper", params=(_PORT,)),
        Action("forget", "Forget a Studio", forget, help="stop trusting one",
               params=(Param("name", "str", required=True, help="its name, as listed by devices"), _PORT)),
    ),
)
