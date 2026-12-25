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
VERSION = 1                      # a description without a form screen is still written as version 1 (byte for byte as before)
VERSION_FORM = 2                 # version 2: header 24 bytes (+ elements offset u32, elements count u16, pad u16), screen records 34 bytes (+ first element u16, element count u16), then the element table
HDR = 16
REC = 30
HDR2 = 24
REC2 = 34
EREC = 16
MAX_ELEMS = 64                   # all elements of one description
NONE = 0xFFFF
MAX_SCREENS = 32
KINDS = {"list": 1, "detail": 2, "compose": 3, "chat": 4, "form": 5}
# The elements of a form screen (plan6.md, "Every app provides elements, the shell paints them"), their kind byte and the keys each takes.
ELEMS = {"section": 1, "info": 2, "link": 3, "toggle": 4, "choice": 5, "slider": 6, "field": 7, "button": 8, "progress": 9, "status": 10, "list": 11}
ELEM_KEYS = {
    "section": {"label"},
    "info": {"label", "key", "value"},
    "link": {"label", "key", "value", "tap"},
    "toggle": {"label", "key"},
    "choice": {"label", "key", "options"},
    "slider": {"label", "key", "min", "max", "step"},
    "field": {"label", "key", "hint", "secret", "max"},
    "button": {"label", "tap", "style"},
    "progress": {"label", "key"},
    "status": {"label", "key"},
    "list": {"label", "source", "row_title", "row_sub", "row_value", "row_badge", "tap"},
}
ELEM_NEEDS = {"section": ("label",), "info": ("label",), "link": ("label", "tap"), "toggle": ("label", "key"), "choice": ("label", "key", "options"), "slider": ("label", "key", "min", "max"),
              "field": ("label", "key"), "button": ("label", "tap"), "progress": ("key",), "status": ("key",), "list": ("source", "row_title")}
BUTTON_STYLES = ("normal", "primary", "danger")
SYS_KEY_PREFIX = "sys."          # a key the system serves (net.wifi.enabled, theme.look ...): not declared by the app, checked by the shell at run time

# the twelve string fields of a screen record, in the order the reader expects them
# row_icon = "none": a list without pictures or rules. links: "Label|tap" rows above the list; a label starting with "+" is a button under it.
FIELDS = ("title", "source", "row_title", "row_sub", "row_badge", "row_icon", "row_value", "tap", "actions", "send", "hint", "back", "links")
# The accent names a screen may ask for (`accent = "Teal"`): the order of the shell's accent table (purr_ui_theme.c), stored in the record's flags byte as index + 1 (0 = the system accent).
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
    unknown = set(doc) - {"view", "action", "key"}
    if unknown:
        raise UiDescError("views.toml: unknown table(s) %s" % ", ".join(sorted(unknown)))
    return views, actions


def load_keys(text):
    """The bound keys an app serves ([key.<name>] tables of views.toml; the table may be empty): {name: {"type": ...}}."""
    keys = {}
    for name, k in (tomllib.loads(text).get("key") or {}).items():
        t = k.get("type", "text")
        if t not in ("bool", "int", "text"):
            raise UiDescError("key %s: type %r is not bool, int or text" % (name, t))
        keys[name] = {"type": t}
    return keys


def _check_tap(where, what, tap, screens, actions, errs):
    kt, _, rest = str(tap).partition(":")
    target = rest.split("?")[0]
    if kt == "open" and target not in screens:
        errs.append("%s: %s opens %r, which is not a screen" % (where, what, target))
    elif kt == "action" and target not in actions:
        errs.append("%s: %s runs %r, which is not a declared action" % (where, what, target))
    elif kt not in ("open", "action"):
        errs.append("%s: %s %r must start with open: or action:" % (where, what, tap))


def check_form(views, actions, keys, screens, sid, s, where, errs):
    """The elements of a form screen."""
    elems = s.get("element")
    if not isinstance(elems, list) or not elems:
        errs.append("%s: a form screen needs at least one [[screen.%s.element]]" % (where, sid))
        return
    for n, e in enumerate(elems, 1):
        ew = "%s, element %d" % (where, n)
        t = e.get("type")
        if t not in ELEMS:
            errs.append("%s: type %r is not one of %s" % (ew, t, ", ".join(ELEMS)))
            continue
        extra = set(e) - ELEM_KEYS[t] - {"type"}
        if extra:
            errs.append("%s (%s): unknown key(s) %s" % (ew, t, ", ".join(sorted(extra))))
        for need in ELEM_NEEDS[t]:
            if need not in e:
                errs.append("%s (%s): needs %s" % (ew, t, need))
        key = e.get("key")
        if key is not None and not key.startswith(SYS_KEY_PREFIX) and key not in keys:
            errs.append("%s (%s): key %r is not declared ([key.%s] in views.toml) and does not start with %s" % (ew, t, key, key, SYS_KEY_PREFIX))
        if t == "choice":
            o = e.get("options")
            if not isinstance(o, list) or len(o) < 2 or any(not isinstance(x, str) or not x or "|" in x for x in o):
                errs.append("%s (choice): options is a list of at least two texts without |" % ew)
        if t == "slider":
            lo, hi, st = e.get("min"), e.get("max"), e.get("step", 1)
            if not all(isinstance(x, int) and not isinstance(x, bool) for x in (lo, hi, st)) or not lo < hi or st < 1:
                errs.append("%s (slider): min < max and step >= 1, all whole numbers" % ew)
        if t == "field":
            if "secret" in e and not isinstance(e["secret"], bool):
                errs.append("%s (field): secret is true or false" % ew)
            if "max" in e and (not isinstance(e["max"], int) or not 1 <= e["max"] <= 255):
                errs.append("%s (field): max is 1 to 255" % ew)
        if t == "button" and e.get("style", "normal") not in BUTTON_STYLES:
            errs.append("%s (button): style is one of %s" % (ew, ", ".join(BUTTON_STYLES)))
        if "tap" in e and t != "list":
            _check_tap(ew, "tap", e["tap"], screens, actions, errs)
        if t == "list":
            src = str(e.get("source", ""))
            if src.split("?")[0] not in views:
                errs.append("%s (list): source %r is not a view of this app" % (ew, src))
            else:
                fields = set(views[src.split("?")[0]]["fields"]) | set(views[src.split("?")[0]]["args"])
                for f in ("row_title", "row_sub", "row_value", "row_badge", "tap", "label"):
                    if f in e and not (f == "tap" and str(e[f]).startswith(("open:", "action:")) and "{" not in e[f]):
                        try:
                            for m in _marks(str(e[f])):
                                if m not in fields:
                                    errs.append("%s (list): %s uses {%s}, which the view does not give" % (ew, f, m))
                        except UiDescError as x:
                            errs.append("%s (list): %s: %s" % (ew, f, x))
            if "tap" in e and str(e["tap"]).startswith(("open:", "action:")):
                _check_tap(ew, "tap", e["tap"], screens, actions, errs)


def check_profile(views, actions, doc, profile, keys=None):
    """Every problem of a profile file, as a list of sentences (empty when it is sound)."""
    errs = []
    keys = keys or {}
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
        extra = set(s) - set(FIELDS) - {"kind", "accent", "element"}
        if extra:
            errs.append("%s: unknown key(s) %s" % (where, ", ".join(sorted(extra))))
        kind = s.get("kind", "list")
        if kind not in KINDS:
            errs.append("%s: kind %r is not one of %s" % (where, kind, ", ".join(KINDS)))
            continue
        if kind == "form":
            check_form(views, actions, keys, screens, sid, s, where, errs)
            for f in ("title", "back"):
                if f in s and _marks(str(s[f])):
                    errs.append("%s: %s of a form screen takes no {marks}" % (where, f))
            if any(f in s for f in ("source", "row_title", "row_sub", "row_badge", "row_icon", "row_value", "tap", "send")):
                errs.append("%s: a form screen takes its rows from its elements, not from source/row_*/tap/send" % where)
            if "accent" in s and s["accent"] not in ACCENTS:
                errs.append("%s: accent %r is not one of %s" % (where, s["accent"], ", ".join(ACCENTS)))
            for a in s.get("actions", []):
                if a not in actions:
                    errs.append("%s: actions names %r, which is not a declared action" % (where, a))
            continue
        if "element" in s:
            errs.append("%s: elements belong to a form screen (kind = \"form\")" % where)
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


def _elem_fields(e):
    """(kind, flags, label, key, value, tap, opts, a1, a2) of one element; the slots are shared between kinds, documented in purr_uidesc.h."""
    t = e["type"]
    flags, key, value, tap, opts, a1, a2 = 0, e.get("key"), e.get("value"), e.get("tap"), None, None, None
    if t == "choice":
        opts = "|".join(e["options"])
    elif t == "slider":
        opts = "%d|%d|%d" % (e["min"], e["max"], e.get("step", 1))
    elif t == "field":
        flags = (1 if e.get("secret") else 0)
        value = e.get("hint")
        opts = str(e["max"]) if "max" in e else None
    elif t == "button":
        flags = BUTTON_STYLES.index(e.get("style", "normal")) << 1
    elif t == "list":
        key, value, a1, a2, opts = e["source"], e.get("row_title"), e.get("row_sub"), e.get("row_value"), e.get("row_badge")
    return ELEMS[t], flags, e.get("label"), key, value, tap, opts, a1, a2


def compile_profile(views, actions, doc, profile, keys=None):
    """The binary for one profile. Raises UiDescError listing every problem if the description is not sound."""
    errs = check_profile(views, actions, doc, profile, keys)
    if errs:
        raise UiDescError("\n".join(errs))
    screens = doc["screen"]
    order = ["home"] + [s for s in screens if s != "home"]          # home first: the entry
    form = any(screens[x].get("kind") == "form" for x in order)
    if form and sum(len(screens[x].get("element", [])) for x in order) > MAX_ELEMS:
        raise UiDescError("%s: more than %d elements" % (profile, MAX_ELEMS))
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
    erecs = bytearray()
    nelem = 0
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
        if form:
            elems = s.get("element", []) if s.get("kind") == "form" else []
            recs += struct.pack("<HH", nelem if elems else 0, len(elems))
            for e in elems:
                k, fl, *strs = _elem_fields(e)
                erecs += struct.pack("<BB7H", k, fl, *[intern(None if x is None else str(x)) for x in strs])
            nelem += len(elems)
    if len(table) >= NONE:
        raise UiDescError("%s: the strings are too long (%d bytes)" % (profile, len(table)))
    if not form:
        soff = HDR + len(recs)
        return struct.pack("<IHHII", MAGIC, VERSION, len(order), soff, len(table)) + bytes(recs) + bytes(table)
    eoff = HDR2 + len(recs)
    soff = eoff + len(erecs)
    return struct.pack("<IHHIIIHH", MAGIC, VERSION_FORM, len(order), soff, len(table), eoff, nelem, 0) + bytes(recs) + bytes(erecs) + bytes(table)


def compile_project(views_text, profile_texts):
    """{profile: blob} for every profile file of a project; one error for the whole project when any is unsound."""
    views, actions = load_views(views_text)
    keys = load_keys(views_text)
    blobs, errs = {}, []
    for profile, text in sorted(profile_texts.items()):
        try:
            blobs[profile] = compile_profile(views, actions, tomllib.loads(text), profile, keys)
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
