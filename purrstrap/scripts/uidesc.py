"""Compile an app's UI descriptions (lib/uidesc.py): `check` tells every problem, `build` writes one .pui per profile and the C file that carries them inside the app."""

import os

from lib import uidesc
from lib.model import Action, Param, Script


def _read_project(project):
    ui = os.path.join(project, "ui")
    if not os.path.isdir(ui):
        raise uidesc.UiDescError("%s: no ui/ folder" % project)
    views_path = os.path.join(ui, "views.toml")
    if not os.path.isfile(views_path):
        raise uidesc.UiDescError("%s: no ui/views.toml (what the app serves)" % project)
    profiles = {}
    for f in sorted(os.listdir(ui)):
        if f.endswith(".toml") and f != "views.toml":
            with open(os.path.join(ui, f), encoding="utf-8") as fh:
                profiles[f[:-5]] = fh.read()
    if not profiles:
        raise uidesc.UiDescError("%s: no profile file in ui/ (default.toml at least)" % project)
    with open(views_path, encoding="utf-8") as fh:
        return fh.read(), profiles


def check(ctx, project):
    try:
        views, profiles = _read_project(project)
        blobs = uidesc.compile_project(views, profiles)
    except (uidesc.UiDescError, OSError) as e:
        ctx.error(str(e))
        return 1
    ctx.ok("%d profile(s) are sound: %s" % (len(blobs), ", ".join("%s (%d bytes)" % (p, len(b)) for p, b in sorted(blobs.items()))))
    return 0


def build(ctx, project, out):
    try:
        views, profiles = _read_project(project)
        blobs = uidesc.compile_project(views, profiles)
    except (uidesc.UiDescError, OSError) as e:
        ctx.error(str(e))
        return 1
    out = out or os.path.join(project, "build")
    os.makedirs(out, exist_ok=True)
    for p, b in blobs.items():
        with open(os.path.join(out, p + ".pui"), "wb") as fh:
            fh.write(b)
    with open(os.path.join(out, "ui_blobs.c"), "w", encoding="utf-8") as fh:
        fh.write(uidesc.c_source(blobs))
    ctx.ok("wrote %s (%d profile(s)) and ui_blobs.c" % (out, len(blobs)))
    return 0


SCRIPT = Script(
    name="uidesc",
    title="App UI descriptions",
    description="Check and compile the ui/ folder of an app: one description per UI profile, painted by whichever shell runs.",
    actions=(
        Action("check", "Check", check, help="read ui/views.toml and ui/*.toml and report every problem",
               params=(Param("project", "path", required=True, help="the app's folder (it holds ui/)"),)),
        Action("build", "Build", build, help="write <profile>.pui for each profile and ui_blobs.c, the C file that carries them inside the app",
               params=(Param("project", "path", required=True, help="the app's folder"),
                       Param("out", "path", default="", help="where to write (default: <project>/build)"))),
    ),
)
