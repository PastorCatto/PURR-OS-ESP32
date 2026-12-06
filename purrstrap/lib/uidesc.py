"""Compile an app's UI descriptions into the binary PurrOS/components/coreos/include/purr_uidesc.h reads (plan6.md, "apps as daemons with a UI description").

An app project has a `ui/` folder:
  ui/views.toml     what the daemon serves (the same for every UI):
                      [view.threads]   fields = ["id", "name", "last"]      args = ["thread"]   (args optional: what the view needs to be asked for)
                      [action.send]    args = ["thread", "text"]
  ui/<profile>.toml one file per UI profile ("default", "ipod", "ipod-mini", ...): screens, in the roles every UI knows (title, row text, badge, tap);
                      [screen.home]  kind = "list"  title = "Messages"  source = "threads"  row_title = "{name}"  row_sub = "{last}"  tap = "open:thread?id={id}"
A UI that has no file of its own for its profile takes "default". Templates may name only fields the view declares; a tap may open only a screen that exists or run an action that is declared.
"""
import struct

import tomllib

MAGIC = 0x44495550
VERSION = 1
HDR = 16
REC = 30
NONE = 0xFFFF
MAX_SCREENS = 32
KINDS = {"list": 1, "detail": 2, "compose": 3, "chat": 4}
# the twelve string fields of a screen record, in the order the reader expects them
FIELDS = ("title", "source", "row_title", "row_sub", "row_badge", "row_icon", "row_value", "tap", "actions", "send", "hint", "back", "links")
# The accent names a screen may ask for (`accent = "Teal"`): the order of the shell's accent table (purr_w10m_theme.c), stored in the record's flags byte as index + 1 (0 = the system accent).
ACCENTS = ("Lime", "Green", "Emerald", "Teal", "Cyan", "Cobalt", "Indigo", "Violet", "Pink", "Magenta", "Crimson", "Red", "Orange", "Amber", "Yellow", "Brown", "Olive", "Steel", "Mauve", "Taupe")
TEMPLATE_FIELDS = ("title", "row_title", "row_sub", "row_badge", "row_icon", "row_value", "hint", "back")


class UiDescError(Exception):
    pass


def _marks(tpl):
    """The names between {braces} of a template ("{{" and "}}" are literal)."""
    names, i = [], 0
    while i < len(tpl):
        if tpl.startswith("{{", i) or tpl.startswith("}}", i):
            i += 2
        elif tpl[i] == "{":
            e = tpl.find("}", i)
            if e < 0:
                raise UiDescError("an unclosed { in %r" % tpl)
            names.append(tpl[i + 1:e])
            i = e + 1
        else:
            i += 1
    return names


def load_views(text):
    doc = tomllib.loads(text)
    views = {}
    for name, v in (doc.get("view") or {}).items():
        fields = v.get("fields")
        if not isinstance(fields, list) or not fields:
            raise UiDescError("view %s needs a list of fields" % name)
        views[name] = {"fields": [str(f) for f in fields], "args": [str(a) for a in v.get("args", [])]}
    actions = {}
    for name, a in (doc.get("action") or {}).items():
        actions[name] = {"args": [str(x) for x in a.get("args", [])]}
    unknown = set(doc) - {"view", "action"}
    if unknown:
        raise UiDescError("views.toml: unknown table(s) %s" % ", ".join(sorted(unknown)))
    return views, actions


def check_profile(views, actions, doc, profile):
    """Every problem of a profile file, as a list of sentences (empty when it is sound)."""
    errs = []
    screens = doc.get("screen") or {}
    if not screens:
        return ["%s: no screens" % profile]
    if "home" not in screens:
        errs.append("%s: there is no screen called home (the screen a UI opens first)" % profile)
    if len(screens) > MAX_SCREENS:
        errs.append("%s: %d screens, at most %d" % (profile, len(screens), MAX_SCREENS))
    unknown_top = set(doc) - {"screen"}
    if unknown_top:
        errs.append("%s: unknown table(s) %s" % (profile, ", ".join(sorted(unknown_top))))
    for sid, s in screens.items():
        where = "%s: screen %s" % (profile, sid)
        extra = set(s) - set(FIELDS) - {"kind", "accent"}
        if extra:
            errs.append("%s: unknown key(s) %s" % (where, ", ".join(sorted(extra))))
        kind = s.get("kind", "list")
        if kind not in KINDS:
            errs.append("%s: kind %r is not one of %s" % (where, kind, ", ".join(KINDS)))
            continue
        src = s.get("source")
        fields = set()
        if kind in ("list", "detail", "chat"):
            if src is None:
                errs.append("%s: a %s screen needs a source (a view)" % (where, kind))
            elif src.split("?")[0] not in views:
                errs.append("%s: source %r is not a view of this app" % (where, src))
            else:
                fields = set(views[src.split("?")[0]]["fields"])
        args = set()
        for a in (list(views.get(src.split("?")[0], {}).get("args", [])) if src else []):
            args.add(a)
        for f in TEMPLATE_FIELDS:
            if f in s:
                try:
                    for n in _marks(str(s[f])):
                        if n not in fields and n not in args:
                            errs.append("%s: %s uses {%s}, which the view does not give" % (where, f, n))
                except UiDescError as e:
                    errs.append("%s: %s: %s" % (where, f, e))
        tap = s.get("tap")
        if tap and tap.startswith("{"):                       # a tap given by a field of the row ("{go}": the app says where): only that the field exists is checked
            try:
                for n in _marks(tap):
                    if n not in fields and n not in args:
                        errs.append("%s: tap uses {%s}, which the view does not give" % (where, n))
            except UiDescError as e:
                errs.append("%s: tap: %s" % (where, e))
            tap = None
        if tap:
            kind_t, _, rest = tap.partition(":")
            target = rest.split("?")[0]
            if kind_t == "open" and target not in screens:
                errs.append("%s: tap opens %r, which is not a screen" % (where, target))
            elif kind_t == "action" and target not in actions:
                errs.append("%s: tap runs %r, which is not a declared action" % (where, target))
            elif kind_t not in ("open", "action"):
                errs.append("%s: tap %r must start with open: or action:" % (where, tap))
            else:
                try:
                    for n in _marks(rest.partition("?")[2]):
                        if n not in fields and n not in args:
                            errs.append("%s: tap uses {%s}, which the view does not give" % (where, n))
                except UiDescError as e:
                    errs.append("%s: tap: %s" % (where, e))
        for a in s.get("actions", []):
            if a not in actions:
                errs.append("%s: actions names %r, which is not a declared action" % (where, a))
        for link in s.get("links", []):
            label, _, ltap = str(link).partition("|")
            lk, _, lrest = ltap.partition(":")
            lt = lrest.split("?")[0]
            if label and ltap.startswith("{"):
                try:
                    for n in _marks(ltap):
                        if n not in fields and n not in args:
                            errs.append("%s: link %r uses {%s}, which the view does not give" % (where, label, n))
                except UiDescError as e:
                    errs.append("%s: link %r: %s" % (where, label, e))
                continue
            if not label or lk not in ("open", "action"):
                errs.append("%s: link %r must be \"Label|open:screen\" or \"Label|action:id\"" % (where, link))
            elif lk == "open" and lt not in screens:
                errs.append("%s: link %r opens %r, which is not a screen" % (where, label, lt))
            elif lk == "action" and lt not in actions:
                errs.append("%s: link %r runs %r, which is not a declared action" % (where, label, lt))
        if "accent" in s and s["accent"] not in ACCENTS:
            errs.append("%s: accent %r is not one of %s" % (where, s["accent"], ", ".join(ACCENTS)))
        if kind == "compose":
            if s.get("send") not in actions:
                errs.append("%s: a compose screen needs send = a declared action" % where)
    return errs


def compile_profile(views, actions, doc, profile):
    """The binary for one profile. Raises UiDescError listing every problem if the description is not sound."""
    errs = check_profile(views, actions, doc, profile)
    if errs:
        raise UiDescError("\n".join(errs))
    screens = doc["screen"]
    order = ["home"] + [s for s in screens if s != "home"]          # home first: the entry
    table = bytearray()
    offs = {}

    def intern(text):
        if text is None:
            return NONE
        if text not in offs:
            offs[text] = len(table)
            table.extend(text.encode("utf-8") + b"\0")
        return offs[text]

    recs = bytearray()
    for sid in order:
        s = screens[sid]
        vals = []
        for f in FIELDS:
            v = s.get(f)
            if f == "actions" and v is not None:
                v = ",".join(v)
            if f == "links" and v is not None:
                v = ";".join(v)
            vals.append(intern(None if v is None else str(v)))
        flags = ACCENTS.index(s["accent"]) + 1 if "accent" in s else 0
        recs += struct.pack("<HBB13H", intern(sid), KINDS[s.get("kind", "list")], flags, *vals)
    if len(table) >= NONE:
        raise UiDescError("%s: the strings are too long (%d bytes)" % (profile, len(table)))
    soff = HDR + len(recs)
    return struct.pack("<IHHII", MAGIC, VERSION, len(order), soff, len(table)) + bytes(recs) + bytes(table)


def compile_project(views_text, profile_texts):
    """{profile: blob} for every profile file of a project; one error for the whole project when any is unsound."""
    views, actions = load_views(views_text)
    blobs, errs = {}, []
    for profile, text in sorted(profile_texts.items()):
        try:
            blobs[profile] = compile_profile(views, actions, tomllib.loads(text), profile)
        except UiDescError as e:
            errs.append(str(e))
    if errs:
        raise UiDescError("\n".join(errs))
    return blobs


def c_source(blobs):
    """C source that carries the blobs inside the app (the table the runtime reads is purr_app_ui_descs)."""
    out = ["/* generated by purrstrap uidesc: do not edit */", "#include <stdint.h>",
           "typedef struct { const char *profile; const uint8_t *blob; uint32_t len; } purr_app_uidesc_t;"]
    names = []
    for i, (profile, blob) in enumerate(sorted(blobs.items())):
        rows = ["    " + ", ".join("0x%02x" % b for b in blob[k:k + 16]) + "," for k in range(0, len(blob), 16)]
        out.append("static const uint8_t ui_blob_%d[] = {\n%s\n};" % (i, "\n".join(rows)))
        names.append('{"%s", ui_blob_%d, %d}' % (profile, i, len(blob)))
    out.append("const purr_app_uidesc_t purr_app_ui_descs[] = {%s};" % ", ".join(names))
    out.append("const unsigned purr_app_ui_desc_count = %d;" % len(blobs))
    return "\n".join(out) + "\n"
