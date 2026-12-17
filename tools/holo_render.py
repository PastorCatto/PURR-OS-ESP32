#!/usr/bin/env python3
"""holo_render.py: a draft render of every screen of the 4.4-style shell (plan1.md D20) as one HTML page of SVGs: UI/holo-444-preview.html.

    python3 tools/holo_render.py            write the page

No emulator, no firmware. Every size is a number from UI/holo-444-spec.md (tools/holo_spec.py); the pictures are drawn here from plain shapes
(the icons are the official 4.4.4 pictures from UI/holo-assets, owner decision 2026-12-17; the rest is drawn here). The SVGs are in dp: the page scales them to the board (0.75 px per dp at 1x on the
T-Deck Plus, which is a 320x240 screen = 427x320 dp; the UI scale in quarters multiplies that). The 0.75 px/dp is our assumption (ldpi), not a source value.
"""
import base64, math, os, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

# ---- numbers (dp), each from the spec sheet ----
W, H = 427, 320                  # 320x240 px at 0.75 px/dp, landscape
STATUS_H, NAV_H = 25, 48         # status_bar_height, navigation_bar_height (the bar is at the bottom, as on 4.4 tablets and phones)
ACTION_H = 48                    # action_bar_default_height
BLUE, BLUE_D = "#33b5e5", "#0099cc"
GREEN, RED, ORANGE, PURPLE = "#99cc00", "#ff4444", "#ffbb33", "#aa66cc"
BG_DARK, BG_LIGHT = "#000000", "#f3f3f3"
DIM_DARK = "#bebebe"
BAR_TRANS = "#000000"            # 66 alpha = 40% black over content
CW, CH = W, H - STATUS_H - NAV_H # the content rectangle an app gets (427 x 247 dp)
B = H - NAV_H                    # the bottom edge of the content

PROFILES = [  # DynamicGrid.java: (minW, minH, rows, cols, icon dp, text sp, hotseat n, hotseat icon dp)
    (255, 300, 2, 3, 48, 13, 5, 48), (255, 400, 3, 3, 48, 13, 5, 48), (275, 420, 3, 4, 48, 13, 5, 48), (255, 450, 3, 4, 48, 13, 5, 48),
    (296, 491.33, 4, 4, 48, 13, 5, 48), (335, 567, 4, 4, 60, 13, 5, 56), (359, 567, 4, 4, 60, 13, 5, 56), (406, 694, 5, 5, 64, 14.4, 5, 56),
    (575, 904, 5, 6, 72, 14.4, 7, 60), (727, 1207, 5, 6, 76, 14.4, 7, 64), (1527, 2527, 7, 7, 100, 20, 7, 72),
]

def interp(w, h, col, k=3, pw=5):
    """invDistWeightedInterpolate of DeviceProfile.java: the 3 nearest profiles, weight 1/d^5."""
    pts = sorted(((math.hypot(w - p[0], h - p[1]), p[col]) for p in PROFILES))
    for d, v in pts[:k]:
        if d == 0:
            return v
    wt = [(1.0 / d ** pw, v) for d, v in pts[:k]]
    s = sum(a for a, _ in wt)
    return sum(a * v / s for a, v in wt)

# the grid for this screen: the launcher's short side is 295 dp
G_ROWS = round(interp(CH, CW, 2)); G_COLS = round(interp(CH, CW, 3)); G_ICON = interp(CH, CW, 4); G_TEXT = interp(CH, CW, 5)
G_HOT = round(interp(CH, CW, 6)); G_HICON = interp(CH, CW, 7)
EDGE = 6

APPS = [("Messages", "messages", BLUE), ("Contacts", "contacts", GREEN), ("Notes", "notes", ORANGE), ("Photos", "photos", PURPLE),
        ("Music", "music", RED), ("Files", "files", BLUE_D), ("Clock", "clock", GREEN), ("Calculator", "calculator", ORANGE),
        ("Terminal", "terminal", "#555555"), ("Store", "store", BLUE), ("Devices", "devices", PURPLE), ("Settings", "settings", "#777777"),
        ("Network", "network", BLUE_D), ("Games", "games", RED), ("Tools", "tools", GREEN)]

def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")

def glyph(kind, x, y, s, col="#fff"):
    """an original glyph in a square of side s at x,y (drawn from plain shapes)."""
    c = s / 2; cx, cy = x + c, y + c; sw = max(1.2, s / 14)
    st = 'fill="none" stroke="%s" stroke-width="%.2f" stroke-linecap="round" stroke-linejoin="round"' % (col, sw)
    f = 'fill="%s"' % col
    if kind == "messages":
        return '<path d="M%.1f %.1f h%.1f v%.1f h-%.1f l-%.1f %.1f v-%.1f h-%.1f z" %s/>' % (x + s*.18, y + s*.22, s*.64, s*.4, s*.3, s*.12, s*.16, s*.16, s*.22, st)
    if kind == "contacts":
        return '<circle cx="%.1f" cy="%.1f" r="%.1f" %s/><path d="M%.1f %.1f q%.1f -%.1f %.1f 0" %s/>' % (cx, y + s*.36, s*.14, st, x + s*.22, y + s*.78, s*.28, s*.3, s*.56, st)
    if kind == "notes":
        return ''.join('<path d="M%.1f %.1f h%.1f" %s/>' % (x + s*.24, y + s*(.3 + i*.17), s*.52 if i < 3 else s*.3, st) for i in range(4))
    if kind == "photos":
        return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="1.5" %s/><path d="M%.1f %.1f l%.1f -%.1f l%.1f %.1f l%.1f -%.1f l%.1f %.1f" %s/>' % (x + s*.2, y + s*.24, s*.6, s*.52, st, x + s*.22, y + s*.7, s*.2, s*.22, s*.14, s*.12, s*.12, s*.1, s*.12, s*.1, st)
    if kind == "music":
        return '<path d="M%.1f %.1f v-%.1f l%.1f -%.1f v%.1f" %s/><circle cx="%.1f" cy="%.1f" r="%.1f" %s/><circle cx="%.1f" cy="%.1f" r="%.1f" %s/>' % (x + s*.4, y + s*.68, s*.36, s*.28, s*.07, s*.34, st, x + s*.34, y + s*.7, s*.08, f, x + s*.66, y + s*.64, s*.08, f)
    if kind == "files":
        return '<path d="M%.1f %.1f h%.1f l%.1f %.1f h%.1f v%.1f h-%.1f z" %s/>' % (x + s*.2, y + s*.3, s*.18, s*.08, s*.08, s*.34, s*.4, s*.6, st)
    if kind == "clock":
        return '<circle cx="%.1f" cy="%.1f" r="%.1f" %s/><path d="M%.1f %.1f v-%.1f M%.1f %.1f l%.1f %.1f" %s/>' % (cx, cy, s*.28, st, cx, cy, s*.18, cx, cy, s*.14, s*.08, st)
    if kind == "calculator":
        return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="2" %s/>' % (x + s*.28, y + s*.2, s*.44, s*.6, st) + ''.join('<circle cx="%.1f" cy="%.1f" r="%.1f" %s/>' % (x + s*(.38 + i*.12), y + s*(.5 + j*.13), s*.025, f) for i in range(3) for j in range(2))
    if kind == "terminal":
        return '<path d="M%.1f %.1f l%.1f %.1f l-%.1f %.1f M%.1f %.1f h%.1f" %s/>' % (x + s*.24, y + s*.32, s*.2, s*.18, s*.2, s*.18, x + s*.52, y + s*.7, s*.24, st)
    if kind == "store":
        return '<path d="M%.1f %.1f h%.1f l%.1f %.1f h-%.1f z M%.1f %.1f q%.1f -%.1f %.1f 0" %s/>' % (x + s*.24, y + s*.38, s*.52, s*.04, s*.4, s*.52, x + s*.36, y + s*.38, s*.14, s*.22, s*.28, st)
    if kind == "settings":
        return '<circle cx="%.1f" cy="%.1f" r="%.1f" %s/>' % (cx, cy, s*.12, st) + ''.join('<path d="M%.1f %.1f L%.1f %.1f" %s/>' % (cx + math.cos(a*math.pi/4)*s*.2, cy + math.sin(a*math.pi/4)*s*.2, cx + math.cos(a*math.pi/4)*s*.3, cy + math.sin(a*math.pi/4)*s*.3, st) for a in range(8))
    if kind == "network":
        return ''.join('<path d="M%.1f %.1f q%.1f -%.1f %.1f 0" %s/>' % (cx - r, y + s*.62, r, r*.9, 2*r, st) for r in (s*.1, s*.2, s*.3)) + '<circle cx="%.1f" cy="%.1f" r="%.1f" %s/>' % (cx, y + s*.7, s*.035, f)
    if kind == "devices":
        return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="2" %s/><path d="M%.1f %.1f h%.1f" %s/>' % (x + s*.2, y + s*.28, s*.6, s*.4, st, x + s*.34, y + s*.76, s*.32, st)
    if kind == "games":
        return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="%.1f" %s/><path d="M%.1f %.1f h%.1f M%.1f %.1f v%.1f" %s/>' % (x + s*.18, y + s*.36, s*.64, s*.32, s*.14, st, x + s*.3, y + s*.52, s*.14, x + s*.37, y + s*.45, s*.14, st)
    return '<path d="M%.1f %.1f l%.1f %.1f" %s/>' % (x + s*.3, y + s*.7, s*.4, -s*.4, st)  # tools

ASSETS = os.path.join(ROOT, "UI", "holo-assets")
_uri = {}
def uri(name):
    if name not in _uri:
        _uri[name] = "data:image/png;base64," + base64.b64encode(open(os.path.join(ASSETS, name + ".png"), "rb").read()).decode()
    return _uri[name]

def img(name, x, y, w, h, extra=""):
    """an official 4.4.4 picture at x,y in dp (w,h in dp)."""
    return '<image href="%s" x="%.1f" y="%.1f" width="%.1f" height="%.1f" %s/>' % (uri(name), x, y, w, h, extra)

OFFICIAL = {"messages": "app_messages", "contacts": "app_contacts", "photos": "app_photos", "camera": "app_camera", "video": "app_video",
            "settings": "app_settings", "calculator": "app_calculator", "clock": "app_clock", "browser": "app_browser"}
def app_icon(x, y, s, kind, col):
    """an app icon: the official picture when the 4.4.4 source has one, else a tile with a plain glyph that we draw (files, music, store, devices, network, notes, games, maps, tools, terminal)."""
    if kind in OFFICIAL:
        return img(OFFICIAL[kind], x, y, s, s)
    return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="%.1f" fill="%s"/>' % (x + s*.08, y + s*.08, s*.84, s*.84, s*.14, col) + glyph(kind, x, y, s)

def text(x, y, s, size, fill="#fff", anchor="start", weight="normal", extra=""):
    return '<text x="%.1f" y="%.1f" font-size="%.1f" fill="%s" text-anchor="%s" font-weight="%s" %s>%s</text>' % (x, y, size, fill, anchor, weight, extra, esc(s))

def status_bar(tint=False, clock="12:30"):
    """25 dp; icons are the official ones (signal, Wi-Fi); the battery is code-drawn in 4.4 too (10.5 x 16 dp meter)."""
    o = '<rect x="0" y="0" width="%d" height="%d" fill="%s" fill-opacity="%s"/>' % (W, STATUS_H, BAR_TRANS, ".4" if tint else "1")
    o += text(W - 8, 18, clock, 16, anchor="end")                       # the clock (16 dp, TextAppearance.StatusBar.Clock)
    bx = W - 8 - 44 - 28
    o += '<rect x="%.1f" y="5" width="10.5" height="16" rx="1" fill="none" stroke="#fff" stroke-opacity=".4"/><rect x="%.1f" y="11" width="8.5" height="9" fill="#fff"/>' % (bx + 12, bx + 13)
    o += img("st_wifi", bx - 22, 4, 19.5, 18, "") + img("st_signal", bx - 44, 4, 19.5, 18)
    o += '<circle cx="14" cy="12.5" r="4.5" fill="%s"/><circle cx="30" cy="12.5" r="4.5" fill="%s"/>' % (BLUE, GREEN)
    return o

def nav_bar(tint=False):
    """the 4.4 navigation bar at the bottom: 48 dp tall, Back, Home and Recents of 80 x 48 dp each (the official key pictures), centred."""
    o = '<rect x="0" y="%d" width="%d" height="%d" fill="%s" fill-opacity="%s"/>' % (B, W, NAV_H, BAR_TRANS, ".4" if tint else "1")
    x0 = (W - 240) / 2
    for i, n in enumerate(("nav_back", "nav_home", "nav_recent")):
        o += img(n, x0 + i * 80, B, 80, 48)
    return o

def svg(inner, w=W, h=H, bg=BG_DARK):
    return '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" class="scr" font-family="Roboto, \'Helvetica Neue\', Arial, sans-serif"><rect width="%d" height="%d" fill="%s"/>%s</svg>' % (w, h, w, h, bg, inner)

def wallpaper():
    """our own wallpaper: soft blue light on black (not the stock one)."""
    return ('<defs><radialGradient id="wp" cx="35%%" cy="75%%" r="80%%"><stop offset="0" stop-color="#0a4a66"/><stop offset=".5" stop-color="#06202e"/><stop offset="1" stop-color="#000"/></radialGradient>'
            '<linearGradient id="wp2" x1="0" y1="1" x2="1" y2="0"><stop offset="0" stop-color="#33b5e5" stop-opacity=".25"/><stop offset="1" stop-color="#33b5e5" stop-opacity="0"/></linearGradient></defs>'
            '<rect width="%d" height="%d" fill="url(#wp)"/><path d="M0 %d C %d %d, %d %d, %d %d L%d %d L0 %d Z" fill="url(#wp2)"/>' % (W, H, H*.78, W*.3, H*.55, W*.55, H*.95, W, H*.6, W, H, H))

# ---- screens ----
SCREENS = []
def screen(title, note, body):
    SCREENS.append((title, note, body))

def boot_frame(t, shine=True):
    """Our current boot screen (bootpkg, plan3 W8): pure black, the wordmark of the OS that is starting in brushed silver with its faint reflection, a padlock below.
    The animation is the 4.4 mechanism: a band of light scrolls through the wordmark (the mask), looping, 12 frames a second.  The wordmark here is drawn with a bold monospace face standing in for the boot font."""
    n = int(t * 100)
    cx, base = W / 2, 150
    word = '<text x="%.1f" y="%d" font-size="62" font-weight="900" text-anchor="middle" font-family="\'DejaVu Sans Mono\', Consolas, monospace" letter-spacing="7">PURR OS</text>' % (cx, base)
    silver = '<linearGradient id="sv" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#f4f4f8"/><stop offset=".48" stop-color="#cfcfd8"/><stop offset=".5" stop-color="#8d8d96"/><stop offset="1" stop-color="#e6e6ec"/></linearGradient>'
    refl = '<linearGradient id="rf" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity=".16"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>'
    clip = '<clipPath id="m%d"><text x="%.1f" y="%d" font-size="62" font-weight="900" text-anchor="middle" font-family="\'DejaVu Sans Mono\', Consolas, monospace" letter-spacing="7">PURR OS</text></clipPath>' % (n, cx, base)
    shine_w = 120; x0 = cx - 210 + (t - math.floor(t)) * 420 - shine_w / 2
    off = 0
    bandg = '<linearGradient id="sh%d" x1="0" x2="1"><stop offset="0" stop-color="#fff" stop-opacity="0"/><stop offset=".5" stop-color="#fff" stop-opacity=".95"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>' % n
    band = ''
    if shine:
        band = '<g clip-path="url(#m%d)"><rect x="%.1f" y="60" width="%d" height="110" fill="url(#sh%d)"/><rect x="%.1f" y="60" width="%d" height="110" fill="url(#sh%d)"/></g>' % (n, x0 - off, shine_w, n, x0 - off + shine_w, shine_w, n)
    lock = '<rect x="%.1f" y="228" width="14" height="10" fill="#8a8a8a"/><path d="M%.1f 228 v-4 a5 5 0 0 1 10 0 v4" fill="none" stroke="#8a8a8a" stroke-width="2"/>' % (cx - 7, cx - 5)
    return svg('<defs>%s%s%s%s</defs><text x="%.1f" y="%d" font-size="62" font-weight="900" text-anchor="middle" font-family="\'DejaVu Sans Mono\', Consolas, monospace" letter-spacing="7" fill="url(#sv)">PURR OS</text><g transform="translate(0 %d) scale(1 -1)" opacity=".5"><text x="%.1f" y="%d" font-size="62" font-weight="900" text-anchor="middle" font-family="\'DejaVu Sans Mono\', Consolas, monospace" letter-spacing="7" fill="url(#rf)">PURR OS</text></g>%s%s' % (silver, refl, clip, bandg, cx, base, base * 2 + 6, cx, base, band, lock))

for i, t in enumerate((0.2, 0.5, 0.8)):
    screen("Boot, frame %d of 3" % (i + 1), "Our current boot look kept (black, the wordmark of the OS that starts in brushed silver with its reflection, the padlock) with the 4.4 animation: a band of light moves through the wordmark as through a mask, looping at 12 frames a second (our present one sweeps once across, driven by the verify progress). The face here is a stand-in for the boot font." if i == 0 else "", boot_frame(t))

CX = W / 2
def lock():
    o = wallpaper() + status_bar(True, "12:30")
    o += text(CX, 112, "12:30", 75 * .72, "#fff", "middle", extra='font-weight="300"')
    o += text(CX, 134, "Wednesday, 17 December", 12, "#fff", "middle", extra='fill-opacity=".8"')
    cy = B - 52; r = 46
    o += '<circle cx="%.1f" cy="%d" r="%d" fill="none" stroke="#fff" stroke-opacity=".25" stroke-width="2"/><circle cx="%.1f" cy="%d" r="11" fill="%s" fill-opacity=".9"/><circle cx="%.1f" cy="%d" r="20" fill="none" stroke="%s" stroke-opacity=".5"/>' % (CX, cy, r, CX, cy, BLUE, CX, cy, BLUE)
    o += img("app_settings", CX - r - 14, cy - 14, 28, 28, 'opacity=".85"') + img("app_messages", CX + r - 14, cy - 14, 28, 28, 'opacity=".85"')
    return svg(o + nav_bar(True))
screen("Lock screen", "Clock, date and the glow ring (270 dp in the source; drawn smaller so the ring fits above the navigation bar: the metric table decides the real size). The unlock targets use the official icons.", lock())

def home():
    o = wallpaper() + status_bar(True)
    sx, sw = EDGE * 2, CW - EDGE * 4
    o += '<rect x="%d" y="%d" width="%d" height="38" rx="2" fill="#ffffff" fill-opacity=".15"/>' % (sx, STATUS_H + 4, sw)
    o += img("home_search", sx + 6, STATUS_H + 9, 28, 28) + text(sx + 44, STATUS_H + 28, "Search", 14, "#fff", extra='fill-opacity=".7"')
    cols, rows = 5, 3                                    # owner: five across (the 4.4 profile for this size gives %d x %d)
    top = STATUS_H + 48; hot_h = 54
    gh = B - top - hot_h - 10; gw = CW - 2 * EDGE
    cw_, ch_ = gw / cols, gh / rows
    for r in range(rows):
        for c in range(cols):
            i = r * cols + c
            if i >= len(APPS): continue
            n, k, col = APPS[i]
            s = 34
            x = EDGE + c * cw_ + (cw_ - s) / 2; y = top + r * ch_ + 1
            o += app_icon(x, y, s, k, col) + text(x + s / 2, y + s + 10, n, 9.5, "#fff", "middle", extra='style="paint-order:stroke" stroke="#000" stroke-opacity=".5" stroke-width="1.5"')
    o += ''.join('<circle cx="%.1f" cy="%.1f" r="2.6" fill="#fff" fill-opacity="%s"/>' % (CX - 9 + i * 9, B - hot_h - 5, "1" if i == 1 else ".4") for i in range(3))
    o += '<rect x="0" y="%.1f" width="%d" height="%d" fill="#000" fill-opacity=".25"/>' % (B - hot_h, W, hot_h)
    hs = 38; order = ("contacts", "messages", None, "browser", "camera")
    for i, k in enumerate(order):
        x = (CW - 5 * (hs + 26)) / 2 + i * (hs + 26) + 13; y = B - hot_h + (hot_h - hs) / 2
        o += img("home_allapps", x - 2, y - 2, hs + 4, hs + 4) if k is None else app_icon(x, y, hs, k, "#888")
    return svg(o + nav_bar(True))
screen("Home", "Five icons across (owner's request; the 4.4 profile for this size would give %d x %d), three rows, the search bar with the official magnifier, page dots, and the hotseat with the official all-apps key in the middle. Icons are the official 4.4.4 pictures where the source has one; the grey-tile ones (Files, Music, Store, Devices, Network, Notes, Games, Tools, Terminal) have no official icon in 4.4.4 and are ours for now." % (G_COLS, G_ROWS), home())

def drawer():
    o = '<rect width="%d" height="%d" fill="#000" fill-opacity=".85"/>' % (W, H) + status_bar(True)
    tx = 12
    for i, t in enumerate(("Apps", "Widgets")):
        o += text(tx, STATUS_H + 26, t.upper(), 12, BLUE if i == 0 else "#999", weight="bold"); tx += 70
    o += '<rect x="8" y="%d" width="52" height="2.5" fill="%s"/><rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".15"/>' % (STATUS_H + 36, BLUE, STATUS_H + 38, CW)
    cols = 6; cw_ = (CW - 16) / cols; s = 34
    for i, (n, k, col) in enumerate(APPS):
        r, c = divmod(i, cols); x = 8 + c * cw_ + (cw_ - s) / 2; y = STATUS_H + 46 + r * 62
        o += app_icon(x, y, s, k, col) + text(x + s / 2, y + s + 11, n, 9.5, "#fff", "middle")
    o += ''.join('<circle cx="%.1f" cy="%.1f" r="2.4" fill="#fff" fill-opacity="%s"/>' % (CX - 9 + i * 9, B - 8, "1" if i == 0 else ".4") for i in range(3))
    return svg(wallpaper() + o + nav_bar(True))
screen("App drawer", "The tab strip (52 dp in the source, 36 here), the blue active tab, a translucent pane, six columns of apps, page dots. Opens in 350 ms, closes in 600 ms.", drawer())

def recents():
    o = wallpaper() + '<rect width="%d" height="%d" fill="#000" fill-opacity=".7"/>' % (W, H) + status_bar(True)
    cw_, ch_ = 164 * .62, 145 * .62
    for i, (n, k, col) in enumerate((APPS[0], APPS[2], APPS[5])):
        x = 40 + i * (cw_ + 26); y = 100
        o += app_icon(x, y - 30, 24, k, col) + text(x + 30, y - 12, n, 12, "#fff")
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" fill="#222" stroke="#fff" stroke-opacity=".25"/>' % (x, y, cw_, ch_)
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="12" fill="%s" fill-opacity=".9"/>' % (x, y, cw_, col)
        o += ''.join('<rect x="%.1f" y="%.1f" width="%.1f" height="4" fill="#fff" fill-opacity=".2"/>' % (x + 6, y + 22 + j * 12, cw_ - 12 - j * 10) for j in range(5))
    return svg(o + nav_bar(True))
screen("Recents", "Cards are 164 x 145 dp in the source (drawn at 62% so three fit); the app icon and label above each card; swipe away to dismiss. (Owner: looks good.)", recents())

def shade():
    o = '<rect width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False, "12:30")
    y = STATUS_H
    o += text(12, y + 38, "12:30", 32 * .8, "#fff", extra='font-weight="300"') + text(12, y + 54, "WEDNESDAY, 17 DECEMBER", 12 * .85, "#ccc")
    o += img("shade_settings", CW - 44, y + 8, 32, 32) + img("shade_quick", CW - 84, y + 8, 32, 32) + img("shade_clear", CW - 124, y + 8, 32, 32)
    y += 60
    rows = (("Messages", "Anna: are you coming tonight?", "12:28", BLUE, "messages"), ("Store", "2 apps have updates", "11:50", GREEN, "store"), ("Network", "Connected, 192.168.1.20", "10:02", BLUE_D, "network"))
    for n, msg, t, col, k in rows:
        o += '<rect x="0" y="%d" width="%d" height="52" fill="#090909"/>' % (y, CW)
        o += app_icon(8, y + 6, 40, k, col) + text(58, y + 22, n, 18 * .78, "#fff") + text(58, y + 40, msg, 14 * .8, "#bebebe") + text(CW - 10, y + 16, t, 12 * .8, "#999", "end")
        o += '<rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".12"/>' % (y + 52, CW)
        y += 54
    o += '<rect x="%d" y="%d" width="60" height="4" rx="2" fill="%s"/>' % ((CW - 60) // 2, B - 12, BLUE)
    return svg(o + nav_bar(False))
screen("Notification shade", "Header with the large light clock and the date in capitals, the three official header buttons (clear, quick settings, settings), rows on #090909, the grab handle at the bottom. (Owner: looks good.)", shade())

def quick():
    o = '<rect width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False, "12:30")
    gap = 4; cols = 4; tw = (CW - gap * (cols + 1)) / cols; th = 80
    tiles = (("Wi-Fi", "office", True, "qs_wifi"), ("Bluetooth", "Off", False, "qs_bluetooth"), ("Rotation", "Auto", False, "qs_rotate"), ("Airplane", "Off", False, "qs_airplane"),
             ("Brightness", "Auto", True, "qs_brightness"), ("Location", "Off", False, "qs_location"), ("Settings", "", False, "qs_settings"), ("Battery", "82%", False, None))
    for i, (n, sub, on, k) in enumerate(tiles):
        r, c = divmod(i, cols); x = gap + c * (tw + gap); y = STATUS_H + 8 + r * (th + gap)
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" fill="%s"/>' % (x, y, tw, th, "#1d1d1d" if not on else "#0b3b4f")
        if on: o += '<rect x="%.1f" y="%.1f" width="%.1f" height="3" fill="%s"/>' % (x, y + th - 3, tw, BLUE)
        if k: o += img(k, x + tw / 2 - 16, y + 12, 32, 32)
        o += text(x + tw / 2, y + 58, n.upper(), 12 * .72, "#ccc", "middle") + (text(x + tw / 2, y + 71, sub, 10, "#999", "middle") if sub else "")
    o += '<rect x="%d" y="%d" width="60" height="4" rx="2" fill="%s"/>' % ((CW - 60) // 2, B - 12, BLUE)          # the grab handle (owner request)
    return svg(o + nav_bar(False))
screen("Quick settings", "Tiles with the official quick-settings icons (32 dp), 12 dp capitals, the blue base line on an active tile, and now the grab handle at the bottom, as on the shade. (Owner: looks good.)", quick())

def settings():
    o = '<rect x="0" y="0" width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False)
    o += '<rect x="0" y="%d" width="%d" height="%d" fill="#111"/><rect x="0" y="%d" width="%d" height="2" fill="%s"/>' % (STATUS_H, CW, ACTION_H, STATUS_H + ACTION_H - 2, CW, BLUE)
    o += '<path d="M24 %d l-5 5 l5 5" fill="none" stroke="#fff" stroke-width="1.8"/>' % (STATUS_H + 19) + img("app_settings", 32, STATUS_H + 10, 28, 28) + text(68, STATUS_H + 30, "Settings", 18, "#fff")
    y = STATUS_H + ACTION_H
    rows = (("Wi-Fi", "Connected to office", "sw1", "qs_wifi"), ("Display", "Brightness 70%, scale 1.5x", None, "qs_brightness"), ("Location", "Off", None, "qs_location"), ("Bluetooth", "Off", None, "qs_bluetooth"))
    for n, sub, sw, ic in rows:
        h = 56
        if y + h > B: break
        o += img(ic, 10, y + 12, 32, 32) + text(52, y + 24, n, 18 * .8, "#fff") + text(52, y + 42, sub, 14 * .75, "#bebebe")
        if sw:
            o += '<rect x="%d" y="%d" width="46" height="20" fill="#222" stroke="#444"/><rect x="%d" y="%d" width="23" height="20" fill="%s"/>' % (CW - 62, y + 18, CW - 39, y + 18, BLUE) + text(CW - 51, y + 33, "ON", 9, "#fff", "middle")
        o += '<rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".12"/>' % (y + h - 1, CW)
        y += h
    return svg(o + nav_bar(False))
screen("Settings", "A form screen painted in the look: action bar 48 dp with the blue underline, rows of 56 dp with the official icons, the switch at the end of a row, summary text in grey.", settings())

def dialog():
    o = wallpaper() + '<rect width="%d" height="%d" fill="#000" fill-opacity=".6"/>' % (W, H) + status_bar(True)
    dw, dh = 300, 150; x, y = (CW - dw) / 2, (B - dh) / 2 + 8
    o += '<rect x="%.1f" y="%.1f" width="%d" height="%d" fill="#282828" stroke="#000"/>' % (x, y, dw, dh)
    o += text(x + 16, y + 38, "Allow Messages to use the network?", 17 * .9, "#fff") + '<rect x="%.1f" y="%.1f" width="%d" height="2" fill="%s"/>' % (x, y + 52, dw, BLUE)
    o += text(x + 16, y + 78, "It will send and receive messages for you.", 14, "#ccc") + text(x + 16, y + 96, "You can change this in Settings, Apps.", 14, "#999")
    o += '<rect x="%.1f" y="%.1f" width="%d" height="1" fill="#fff" fill-opacity=".2"/><rect x="%.1f" y="%.1f" width="1" height="48" fill="#fff" fill-opacity=".2"/>' % (x, y + dh - 48, dw, x + dw / 2, y + dh - 48)
    o += text(x + dw / 4, y + dh - 18, "Don't allow", 14, "#fff", "middle") + text(x + dw * .75, y + dh - 18, "Allow", 14, "#fff", "middle")
    return svg(o + nav_bar(True))
screen("Dialog", "Title with the blue 2 dp rule, message, and a 48 dp button bar of two equal buttons; 320 dp wide in the source (300 here); black 60% behind.", dialog())

def appwin():
    o = '<rect x="0" y="0" width="%d" height="%d" fill="%s"/>' % (W, H, BG_LIGHT) + status_bar(False)
    o += '<rect x="0" y="%d" width="%d" height="%d" fill="#fff"/><rect x="0" y="%d" width="%d" height="2" fill="%s"/>' % (STATUS_H, CW, ACTION_H, STATUS_H + ACTION_H - 2, CW, BLUE)
    o += '<path d="M22 %d l-5 5 l5 5" fill="none" stroke="#333" stroke-width="1.8"/>' % (STATUS_H + 19) + app_icon(30, STATUS_H + 10, 28, "notes", ORANGE) + text(66, STATUS_H + 30, "Notes", 18, "#333")
    o += '<g opacity=".55">' + glyph("tools", CW - 80, STATUS_H + 12, 24, "#333") + glyph("settings", CW - 44, STATUS_H + 12, 24, "#333") + '</g>'
    y = STATUS_H + ACTION_H + 8
    for t, sub in (("Shopping", "milk, bread, USB-C cable"), ("Ideas", "a shell that scales 1x to 3x"), ("To do", "flash the T-Deck")):
        o += '<rect x="8" y="%d" width="%d" height="56" fill="#fff" stroke="#ddd"/>' % (y, CW - 16) + text(20, y + 24, t, 16, "#333") + text(20, y + 42, sub, 12, "#777")
        y += 62
    return svg(o + nav_bar(False), bg=BG_LIGHT)
screen("An app window (light)", "The content rectangle is %d x %d dp (below the status bar, above the navigation bar). Action bar 48 dp with the app's own icon and title (the app's own picture from its package wins). Light theme: #f3f3f3 behind white cards. (Owner: looks good.)" % (CW, CH), appwin())

def toast():
    o = wallpaper() + status_bar(True) + '<rect x="%d" y="%d" width="190" height="34" fill="#404040" fill-opacity=".95"/>' % ((CW - 190) // 2, B - 64 - 34) + text(CW / 2, B - 64 - 12, "Saved to Notes", 14, "#fff", "middle")
    return svg(o + nav_bar(True))
screen("Toast", "64 dp above the bottom edge, fades in over 500 ms; square corners as is (owner liked it).", toast())

CSS = """body{margin:0;background:#1b1b1b;color:#ddd;font:14px/1.45 -apple-system,Segoe UI,Roboto,Arial,sans-serif}
header{padding:28px 32px 8px}h1{margin:0 0 6px;font-size:24px;font-weight:600;color:#fff}.sub{color:#9aa;max-width:900px}
.bar{padding:6px 32px 14px;position:sticky;top:0;background:#1b1b1bee;border-bottom:1px solid #333;z-index:5;display:flex;gap:14px;align-items:center}
.bar b{color:#fff}.bar input{width:220px;accent-color:#33b5e5}.grid{display:flex;flex-wrap:wrap;gap:26px;padding:20px 32px 40px}
.card{width:var(--w)}.card h2{margin:0 0 3px;font-size:15px;color:#fff;font-weight:600}.card p{margin:4px 0 0;color:#9aa;font-size:12.5px}
.scr{width:var(--w);height:auto;display:block;border:1px solid #444;border-radius:2px;image-rendering:auto}
footer{padding:0 32px 40px;color:#889;max-width:900px;font-size:12.5px}code{color:#9dd}"""

def page():
    cards = "".join('<div class="card"><h2>%d. %s</h2>%s<p>%s</p></div>' % (i + 1, esc(t), b, esc(n)) for i, (t, n, b) in enumerate(SCREENS))
    return """<!doctype html><meta charset="utf-8"><title>4.4-style shell: draft render</title><style>%s</style>
<header><h1>4.4-style shell: draft render of every screen</h1>
<div class="sub">Generated by <code>tools/holo_render.py</code> from the numbers in <code>UI/holo-444-spec.md</code> (read from the public 4.4.4 source; 175 values, re-checked by <code>tools/holo_spec.py --check</code>). The icons are the official 4.4.4 pictures (<code>UI/holo-assets</code>, <code>tools/holo_assets.py</code>); everything else is drawn here from plain shapes. Not run on a device or in the emulator. Layout is landscape 320&times;240 px = 427&times;320 dp at 0.75 px/dp (our assumption, ldpi) with the status bar on top (25 dp) and the navigation bar at the bottom (48 dp): content rectangle %d&times;%d dp.</div></header>
<div class="bar"><b>UI scale</b><input id="s" type="range" min="4" max="12" step="1" value="4"><span id="v"></span><span style="color:#889">(quarters, 4 = 1x ... 12 = 3x; the picture is vector, so this is how big a real screen would be shown)</span></div>
<div class="grid" id="g">%s</div>
<footer>Known gaps in this draft: fonts are the browser's sans-serif (the shell's font is not chosen: flash); the 1x layout of the lock screen ring, the drawer tab strip and the shade rows is shrunk from the source sizes so they fit 247 dp tall, which the metric table has to decide properly; the status bar shows placeholder icons; sounds and transitions are not shown (durations are in the spec sheet).</footer>
<script>var s=document.getElementById('s'),v=document.getElementById('v'),g=document.getElementById('g');function u(){var q=+s.value,k=q/4;v.textContent=k.toFixed(2)+'x';g.style.setProperty('--w',(320*k)+'px');}s.oninput=u;u();</script>""" % (CSS, CW, CH, cards)

if __name__ == "__main__":
    out = os.path.join(ROOT, "UI", "holo-444-preview.html")
    open(out, "w").write(page())
    print("wrote UI/holo-444-preview.html: %d screens, grid %dx%d icon %.0f dp text %.1f sp hotseat %d" % (len(SCREENS), G_ROWS, G_COLS, G_ICON, G_TEXT, G_HOT))
