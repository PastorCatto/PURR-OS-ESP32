#!/usr/bin/env python3
"""holo_render.py: a draft render of every screen of the 4.4-style shell (plan1.md D20) as one HTML page of SVGs: UI/holo-444-preview.html.

    python3 tools/holo_render.py            write the page

No emulator, no firmware. Every size is a number from UI/holo-444-spec.md (tools/holo_spec.py); the pictures are drawn here from plain shapes
(original art, no AOSP bitmaps, no Android name or robot). The SVGs are in dp: the page scales them to the board (0.75 px per dp at 1x on the
T-Deck Plus, which is a 320x240 screen = 427x320 dp; the UI scale in quarters multiplies that). The 0.75 px/dp is our assumption (ldpi), not a source value.
"""
import math, os, sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")

# ---- numbers (dp), each from the spec sheet ----
W, H = 427, 320                  # 320x240 px at 0.75 px/dp, landscape
STATUS_H, NAV_W = 25, 42         # status_bar_height, navigation_bar_width (side bar in landscape)
ACTION_H = 48                    # action_bar_default_height
BLUE, BLUE_D = "#33b5e5", "#0099cc"
GREEN, RED, ORANGE, PURPLE = "#99cc00", "#ff4444", "#ffbb33", "#aa66cc"
BG_DARK, BG_LIGHT = "#000000", "#f3f3f3"
DIM_DARK = "#bebebe"
BAR_TRANS = "#000000"            # 66 alpha = 40% black over content
CW, CH = W - NAV_W, H - STATUS_H # the content rectangle an app gets (385 x 295 dp)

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

def app_icon(x, y, s, kind, col):
    """our own app icon: a rounded tile in the accent colour with a plain glyph."""
    return '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="%.1f" fill="%s"/>' % (x, y, s, s, s*.18, col) + glyph(kind, x, y, s)

def text(x, y, s, size, fill="#fff", anchor="start", weight="normal", extra=""):
    return '<text x="%.1f" y="%.1f" font-size="%.1f" fill="%s" text-anchor="%s" font-weight="%s" %s>%s</text>' % (x, y, size, fill, anchor, weight, extra, esc(s))

def status_bar(tint=False, clock="12:30"):
    o = '<rect x="0" y="0" width="%d" height="%d" fill="%s" fill-opacity="%s"/>' % (CW, STATUS_H, BAR_TRANS, ".4" if tint else "1")
    o += text(8, 17.5, clock, 14, anchor="start", weight="bold") if False else ""
    o += text(CW - 8, 18, clock, 16, anchor="end")                       # the clock (16 dp, TextAppearance.StatusBar.Clock) at the right
    bx = CW - 8 - 44 - 18
    o += '<rect x="%.1f" y="8" width="10.5" height="16" rx="1.5" transform="rotate(90 %.1f 16)" fill="none" stroke="#fff" stroke-opacity=".4"/>' % (bx - 3, bx + 2)
    o += '<rect x="%.1f" y="10" width="7" height="12" transform="rotate(90 %.1f 16)" fill="#fff"/>' % (bx - 1, bx + 2)
    for i in range(4):
        o += '<rect x="%.1f" y="%d" width="3" height="%d" fill="#fff" fill-opacity="%s"/>' % (bx - 28 + i*5, 20 - (i+1)*3, (i+1)*3, ".95" if i < 3 else ".35")
    o += text(6, 17, "Notes", 12, "#fff", extra='fill-opacity=".0"')
    o += '<circle cx="14" cy="12.5" r="4.5" fill="%s"/><circle cx="30" cy="12.5" r="4.5" fill="%s"/>' % (BLUE, GREEN)
    return o

def nav_bar(tint=False):
    """landscape: a vertical bar at the right, 42 dp wide, three keys of 80 dp (we have 295+25=320 dp of height: keys scaled to fit)."""
    o = '<rect x="%d" y="0" width="%d" height="%d" fill="%s" fill-opacity="%s"/>' % (W - NAV_W, NAV_W, H, BAR_TRANS, ".4" if tint else "1")
    cx = W - NAV_W / 2; ys = (H * .22, H * .5, H * .78)
    o += '<path d="M%.1f %.1f l-5 5 l5 5 M%.1f %.1f h-9" fill="none" stroke="#fff" stroke-width="1.6" stroke-linecap="round" transform="rotate(-90 %.1f %.1f)"/>' % (cx + 3, ys[2] - 5, cx + 3, ys[2], cx, ys[2]) if False else ""
    o += '<path d="M%.1f %.1f l8 -6 v12 z" fill="none" stroke="#fff" stroke-width="1.6" stroke-linejoin="round" transform="rotate(0)"/>' % (cx - 4, ys[2])        # back: a triangle
    o += '<circle cx="%.1f" cy="%.1f" r="6" fill="none" stroke="#fff" stroke-width="1.6"/>' % (cx, ys[1])                                                    # home: a ring
    o += '<rect x="%.1f" y="%.1f" width="11" height="11" rx="1" fill="none" stroke="#fff" stroke-width="1.6"/>' % (cx - 5.5, ys[0] - 5.5)                   # recents: a square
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

def boot_frame(t):
    """android(): black; a scrolling "shine" seen through a mask, centred. Ours: a 'PURR' wordmark mask with a moving band (original)."""
    mw, mh = 220, 70; mx, my = (W - mw) / 2, (H - mh) / 2
    shine_w = mw
    off = (1 - (t - math.floor(t))) * shine_w
    clip = '<clipPath id="m%d"><text x="%.1f" y="%.1f" font-size="64" font-weight="bold" text-anchor="middle" font-family="Roboto, Arial, sans-serif" letter-spacing="4">PURR</text></clipPath>' % (int(t*100), W / 2, my + mh * .86)
    grad = '<linearGradient id="sh%d" x1="0" x2="1"><stop offset="0" stop-color="#1a1a1a"/><stop offset=".45" stop-color="#33b5e5"/><stop offset=".55" stop-color="#bff1ff"/><stop offset="1" stop-color="#1a1a1a"/></linearGradient>' % int(t*100)
    band = '<g clip-path="url(#m%d)"><rect x="%.1f" y="%.1f" width="%.1f" height="%d" fill="url(#sh%d)"/><rect x="%.1f" y="%.1f" width="%.1f" height="%d" fill="url(#sh%d)"/></g>' % (
        int(t*100), mx - off, my, shine_w, mh, int(t*100), mx - off + shine_w, my, shine_w, mh, int(t*100))
    return svg("<defs>%s%s</defs>%s" % (clip, grad, band) + text(W / 2, H - 22, "starting", 11, "#666", "middle"))

for i, t in enumerate((0.0, 0.33, 0.66)):
    screen("Boot, frame %d of 3" % (i + 1), "A black screen; a band of light scrolls across our wordmark (a mask), 12 frames a second, about 4 mask-widths per second of scroll: the same mechanism as the 4.4 boot animation, with our own mask and no Android name or robot." if i == 0 else "", boot_frame(t))

# lock screen
def lock():
    o = wallpaper() + status_bar(True, "12:30")
    o += text((W - NAV_W) / 2, 120, "12:30", 75 * .72, "#fff", "middle", extra='font-weight="300"')            # 75 dp clock (drawn smaller to fit: see note)
    o += text((W - NAV_W) / 2, 142, "Wednesday, 17 December", 12, "#fff", "middle", extra='fill-opacity=".8"')
    cx, cy = (W - NAV_W) / 2, 262; r = 270 / 2 * .42
    o += '<circle cx="%.1f" cy="%.1f" r="%.1f" fill="none" stroke="#fff" stroke-opacity=".25" stroke-width="2"/><circle cx="%.1f" cy="%.1f" r="12" fill="#33b5e5" fill-opacity=".9"/><circle cx="%.1f" cy="%.1f" r="22" fill="none" stroke="#33b5e5" stroke-opacity=".5"/>' % (cx, cy, r, cx, cy, cx, cy)
    o += app_icon(cx - r - 14, cy - 14, 28, "settings", "#ffffff22") + app_icon(cx + r - 14, cy - 14, 28, "messages", "#ffffff22")
    return svg(o + nav_bar(True))
screen("Lock screen", "Clock, date, and the glow ring (270 dp in the source; drawn at about 40% here so it fits a 295 dp-tall screen: the real size needs the 1x layout to drop the ring radius, a decision for the metric table).", lock())

# home
def home():
    o = wallpaper() + status_bar(True)
    # search bar: 48 dp (dynamic_grid_search_bar_height), top, an original pill, within the content width
    sx, sw = EDGE * 2, CW - EDGE * 4
    o += '<rect x="%d" y="%d" width="%d" height="38" rx="2" fill="#ffffff" fill-opacity=".15"/>' % (sx, STATUS_H + 4, sw)
    o += text(sx + 12, STATUS_H + 28, "Search", 14, "#fff", extra='fill-opacity=".7"')
    # grid
    top = STATUS_H + 48 + 4; hot_h = G_HICON + 4 * EDGE
    gh = H - top - hot_h - 24; gw = CW - 2 * EDGE
    cw_, ch_ = gw / G_COLS, gh / G_ROWS
    for r in range(G_ROWS):
        for c in range(G_COLS):
            i = r * G_COLS + c
            if i >= len(APPS): continue
            n, k, col = APPS[i]
            s = min(G_ICON * .75, ch_ - 18)
            x = EDGE + c * cw_ + (cw_ - s) / 2; y = top + r * ch_ + 2
            o += app_icon(x, y, s, k, col) + text(x + s / 2, y + s + 11, n, min(10, G_TEXT * .75), "#fff", "middle")
    # page dots
    o += ''.join('<circle cx="%.1f" cy="%.1f" r="2.4" fill="#fff" fill-opacity="%s"/>' % ((CW - 3 * 9) / 2 + i * 9, H - hot_h - 8, "1" if i == 0 else ".4") for i in range(3))
    # hotseat
    o += '<rect x="0" y="%.1f" width="%d" height="%.1f" fill="#000" fill-opacity=".25"/>' % (H - hot_h, CW, hot_h)
    hs = min(G_HICON * .75, hot_h - 14); hn = G_HOT
    for i in range(hn):
        x = (CW - hn * (hs + 14)) / 2 + i * (hs + 14) + 7
        if i == hn // 2:
            o += '<g>' + ''.join('<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="1.5" fill="#fff"/>' % (x + (j % 3) * hs / 3 + 3, H - hot_h + (hot_h - hs) / 2 + (j // 3) * hs / 3 + 3, hs / 3 - 5, hs / 3 - 5) for j in range(9)) + '</g>'
        else:
            n, k, col = [APPS[0], APPS[1], None, APPS[3], APPS[11]][i % 5] if i != hn // 2 else APPS[0]
            o += app_icon(x, H - hot_h + (hot_h - hs) / 2, hs, k, col)
    return svg(o + nav_bar(True))
screen("Home", "Grid: %d rows x %d columns, icons %.0f dp, labels %.1f sp, %d hotseat slots: worked out from the profile table by the same 3-nearest inverse-distance rule as DeviceProfile.java, for this 295 dp short side. Search bar, page dots, hotseat with the all-apps key in the middle. (Icons are our own; labels drawn a little smaller than 13 sp to fit.)" % (G_ROWS, G_COLS, G_ICON, G_TEXT, G_HOT), home())

# app drawer
def drawer():
    o = '<rect width="%d" height="%d" fill="#000" fill-opacity=".85"/>' % (W, H) + status_bar(True)
    tabs = ("Apps", "Widgets"); tx = 12
    for i, t in enumerate(tabs):
        o += text(tx, STATUS_H + 26, t.upper(), 12, BLUE if i == 0 else "#999", weight="bold")
        tx += 70
    o += '<rect x="0" y="%d" width="%d" height="2" fill="%s" fill-opacity=".9"/>' % (STATUS_H + 36, 70, BLUE) if False else '<rect x="8" y="%d" width="52" height="2.5" fill="%s"/>' % (STATUS_H + 36, BLUE)
    o += '<rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".15"/>' % (STATUS_H + 38, CW)
    cols = 6; cw_ = (CW - 16) / cols; s = 36
    for i, (n, k, col) in enumerate(APPS):
        r, c = divmod(i, cols); x = 8 + c * cw_ + (cw_ - s) / 2; y = STATUS_H + 52 + r * 64
        o += app_icon(x, y, s, k, col) + text(x + s / 2, y + s + 11, n, 9.5, "#fff", "middle")
    o += ''.join('<circle cx="%.1f" cy="%.1f" r="2.4" fill="#fff" fill-opacity="%s"/>' % ((CW - 18) / 2 + i * 9, H - 10, "1" if i == 0 else ".4") for i in range(3))
    return svg(wallpaper() + o + nav_bar(True))
screen("App drawer", "The tab strip (52 dp tall in the source; 36 here to give the grid room) with the blue active tab, the translucent pane over the wallpaper (white 50% in the source; we use black 85% for legibility on a small panel), six columns of apps, page dots. Opens in 350 ms, closes in 600 ms.", drawer())

# recents
def recents():
    o = wallpaper() + '<rect width="%d" height="%d" fill="#000" fill-opacity=".7"/>' % (W, H) + status_bar(True)
    cw_, ch_ = 164 * .62, 145 * .62
    for i, (n, k, col) in enumerate((APPS[0], APPS[2], APPS[5])):
        x = 20 + i * (cw_ + 22); y = 90
        o += app_icon(x, y - 30, 24, k, col) + text(x + 30, y - 12, n, 12, "#fff")
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" fill="#222" stroke="#fff" stroke-opacity=".25"/>' % (x, y, cw_, ch_)
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="12" fill="%s" fill-opacity=".9"/>' % (x, y, cw_, col)
        o += ''.join('<rect x="%.1f" y="%.1f" width="%.1f" height="4" fill="#fff" fill-opacity=".2"/>' % (x + 6, y + 22 + j * 12, cw_ - 12 - j * 10) for j in range(5))
    return svg(o + nav_bar(True))
screen("Recents", "Cards are 164 x 145 dp in the source (drawn at 62% so three fit on 385 dp); the app icon and label above each card; swipe up or away to dismiss.", recents())

# notification shade
def shade():
    o = '<rect width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False, "12:30")
    y = STATUS_H
    o += text(12, y + 42, "12:30", 32 * .8, "#fff", extra='font-weight="300"') + text(12, y + 58, "WEDNESDAY, 17 DECEMBER", 12 * .85, "#ccc")
    o += '<path d="M%d %d l5 5 l5 -5" fill="none" stroke="#fff" stroke-width="1.6"/>' % (CW - 30, y + 24) + '<circle cx="%d" cy="%d" r="2" fill="#fff"/>' % (CW - 60, y + 28)
    y += 66
    rows = (("Messages", "Anna: are you coming tonight?", "12:28", BLUE, "messages"), ("Store", "2 apps have updates", "11:50", GREEN, "store"), ("Network", "Connected, 192.168.1.20", "10:02", BLUE_D, "network"))
    for n, msg, t, col, k in rows:
        o += '<rect x="0" y="%d" width="%d" height="64" fill="#090909"/>' % (y, CW)
        o += app_icon(10, y + 10, 44, k, col) + text(64, y + 28, n, 18 * .78, "#fff") + text(64, y + 46, msg, 14 * .8, "#bebebe") + text(CW - 10, y + 18, t, 12 * .8, "#999", "end")
        o += '<rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".12"/>' % (y + 64, CW)
        y += 67
    o += '<rect x="%d" y="%d" width="70" height="3" rx="1.5" fill="%s"/>' % ((CW - 70) // 2, H - 12, BLUE)
    return svg(o + nav_bar(False))
screen("Notification shade", "Header 48 dp with the large light clock (32 sp) and the date in 12 sp capitals; rows 70 dp minimum on #090909; the grab handle at the bottom; the shade is solid black with a dim scrim behind it. (Rows drawn 64 dp so three fit.)", shade())

# quick settings
def quick():
    o = '<rect width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False, "12:30")
    gap = 4; cols = 4; tw = (CW - gap * (cols + 1)) / cols; th = 110 * .75
    tiles = (("Wi-Fi", "office", True, "network"), ("Display", "Auto", False, "devices"), ("Rotation", "Auto", False, "tools"), ("Sound", "On", True, "music"),
             ("Brightness", "70%", False, "settings"), ("Battery", "82%", False, "clock"), ("Airplane", "Off", False, "network"), ("Location", "Off", False, "maps"))
    for i, (n, sub, on, k) in enumerate(tiles):
        r, c = divmod(i, cols); x = gap + c * (tw + gap); y = STATUS_H + 8 + r * (th + gap)
        o += '<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" fill="%s"/>' % (x, y, tw, th, "#1d1d1d" if not on else "#0b3b4f")
        if on: o += '<rect x="%.1f" y="%.1f" width="%.1f" height="3" fill="%s"/>' % (x, y + th - 3, tw, BLUE)
        o += glyph(k if k != "maps" else "tools", x + tw / 2 - 12, y + 14, 24, BLUE if on else "#ddd") + text(x + tw / 2, y + 56, n.upper(), 12 * .72, "#ccc", "middle") + text(x + tw / 2, y + 70, sub, 10, "#999", "middle")
    return svg(o + nav_bar(False))
screen("Quick settings", "Tiles 110 dp tall with a 4 dp gap (drawn at 75% so two rows fit), the icon 32 dp, labels 12 dp capitals; an active tile gets the blue base line.", quick())

# settings
def settings():
    o = '<rect x="0" y="0" width="%d" height="%d" fill="#000"/>' % (W, H) + status_bar(False)
    o += '<rect x="0" y="%d" width="%d" height="%d" fill="#111"/><rect x="0" y="%d" width="%d" height="2" fill="%s"/>' % (STATUS_H, CW, ACTION_H, STATUS_H + ACTION_H - 2, CW, BLUE)
    o += '<path d="M24 %d l-5 5 l5 5" fill="none" stroke="#fff" stroke-width="1.8"/>' % (STATUS_H + 19) + app_icon(34, STATUS_H + 12, 24, "settings", "#777777") + text(68, STATUS_H + 30, "Settings", 18, "#fff")
    y = STATUS_H + ACTION_H
    rows = (("Wi-Fi", "Connected to office", "sw1"), ("Display", "Brightness 70%, scale 1.5x", None), ("Sound", "Volume, ringtones", None), ("Apps", "15 installed", None), ("Accounts", "admin", None), ("About", "PURR OS 1.2", None))
    for i, (n, sub, sw) in enumerate(rows):
        h = 56
        if y + h > H: break
        o += app_icon(12, y + 16, 24, ("network", "devices", "music", "files", "contacts", "settings")[i], ("#33b5e5", "#aa66cc", "#ff4444", "#99cc00", "#ffbb33", "#777")[i])
        o += text(48, y + 24, n, 18 * .8, "#fff") + text(48, y + 42, sub, 14 * .75, "#bebebe")
        if sw:
            o += '<rect x="%d" y="%d" width="46" height="20" fill="#222" stroke="#444"/><rect x="%d" y="%d" width="23" height="20" fill="%s"/>' % (CW - 62, y + 18, CW - 39, y + 18, BLUE) + text(CW - 51, y + 33, "ON", 9, "#fff", "middle")
        o += '<rect x="0" y="%d" width="%d" height="1" fill="#fff" fill-opacity=".12"/>' % (y + h - 1, CW)
        y += h
    return svg(o + nav_bar(False))
screen("Settings", "A form screen painted in the look (the form renderer's job): action bar 48 dp with the blue underline, rows of at least 56 dp (64 dip in the source), the switch at the end of the row (Holo on/off switch), summary text in grey.", settings())

# dialog
def dialog():
    o = wallpaper() + '<rect width="%d" height="%d" fill="#000" fill-opacity=".6"/>' % (W, H) + status_bar(True)
    dw, dh = 300, 150; x, y = (CW - dw) / 2, (H - dh) / 2 + 6
    o += '<rect x="%.1f" y="%.1f" width="%d" height="%d" fill="#282828" stroke="#000"/>' % (x, y, dw, dh)
    o += text(x + 16, y + 38, "Allow Messages to use the network?", 17 * .9, "#fff") + '<rect x="%.1f" y="%.1f" width="%d" height="2" fill="%s"/>' % (x, y + 52, dw, BLUE)
    o += text(x + 16, y + 78, "It will send and receive messages for you.", 14, "#ccc") + text(x + 16, y + 96, "You can change this in Settings, Apps.", 14, "#999")
    o += '<rect x="%.1f" y="%.1f" width="%d" height="1" fill="#fff" fill-opacity=".2"/><rect x="%.1f" y="%.1f" width="1" height="48" fill="#fff" fill-opacity=".2"/>' % (x, y + dh - 48, dw, x + dw / 2, y + dh - 48)
    o += text(x + dw / 4, y + dh - 18, "Don't allow", 14, "#fff", "middle") + text(x + dw * .75, y + dh - 18, "Allow", 14, "#fff", "middle")
    return svg(o + nav_bar(True))
screen("Dialog", "Title with the blue 2 dp rule, message, and a 48 dp button bar of two equal buttons; the dialog is 320 dp wide in the source (300 here); the dim behind is black 60%.", dialog())

# app window
def appwin():
    o = '<rect x="0" y="0" width="%d" height="%d" fill="%s"/>' % (W, H, BG_LIGHT) + status_bar(False)
    o += '<rect x="0" y="%d" width="%d" height="%d" fill="#fff"/><rect x="0" y="%d" width="%d" height="2" fill="%s"/>' % (STATUS_H, CW, ACTION_H, STATUS_H + ACTION_H - 2, CW, BLUE)
    o += '<path d="M22 %d l-5 5 l5 5" fill="none" stroke="#333" stroke-width="1.8"/>' % (STATUS_H + 19) + app_icon(30, STATUS_H + 12, 24, "notes", ORANGE) + text(62, STATUS_H + 30, "Notes", 18, "#333")
    o += glyph("tools", CW - 80, STATUS_H + 12, 24, "#555") + glyph("settings", CW - 44, STATUS_H + 12, 24, "#555")
    y = STATUS_H + ACTION_H + 8
    for i, (t, sub) in enumerate((("Shopping", "milk, bread, USB-C cable"), ("Ideas", "a shell that scales 1x to 3x"), ("To do", "flash the T-Deck"))):
        o += '<rect x="8" y="%d" width="%d" height="56" fill="#fff" stroke="#ddd"/>' % (y, CW - 16) + text(20, y + 24, t, 16, "#333") + text(20, y + 42, sub, 12, "#777")
        y += 62
    o += '<circle cx="%d" cy="%d" r="18" fill="%s"/><path d="M%d %d h14 M%d %d v14" stroke="#fff" stroke-width="2.4" stroke-linecap="round"/>' % (CW - 34, H - 34, BLUE, CW - 41, H - 34, CW - 34, H - 41) if False else ''
    return svg(o + nav_bar(False), bg=BG_LIGHT)
screen("An app window (light)", "The content rectangle is %d x %d dp (below the status bar, left of the navigation bar). The action bar is 48 dp with the app's own icon and title; the app's own icon is the one from its package. Light theme: #f3f3f3 behind white cards." % (CW, CH), appwin())

# toast
def toast():
    o = wallpaper() + status_bar(True) + '<rect x="%d" y="%d" width="190" height="34" rx="3" fill="#404040" fill-opacity=".95"/>' % ((CW - 190) // 2, H - 64 - 34) + text(CW / 2, H - 64 - 12, "Saved to Notes", 14, "#fff", "middle")
    return svg(o + nav_bar(True))
screen("Toast", "64 dp above the bottom edge, fades in over 500 ms.", toast())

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
<div class="sub">Generated by <code>tools/holo_render.py</code> from the numbers in <code>UI/holo-444-spec.md</code> (read from the public 4.4.4 source; 175 values, re-checked by <code>tools/holo_spec.py --check</code>). Every picture is drawn here from plain shapes: original art, no stock bitmaps, no Android name or robot. Not run on a device or in the emulator. Layout is landscape 320&times;240 px = 427&times;320 dp at 0.75 px/dp (our assumption, ldpi) with the navigation bar at the side (42 dp, full height) and the status bar on top of the rest (25 dp): content rectangle %d&times;%d dp.</div></header>
<div class="bar"><b>UI scale</b><input id="s" type="range" min="4" max="12" step="1" value="4"><span id="v"></span><span style="color:#889">(quarters, 4 = 1x ... 12 = 3x; the picture is vector, so this is how big a real screen would be shown)</span></div>
<div class="grid" id="g">%s</div>
<footer>Known gaps in this draft: fonts are the browser's sans-serif (the shell's font is not chosen: flash); the 1x layout of the lock screen ring, the app drawer and the shade rows is shrunk from the source sizes so they fit 295 dp tall, which the metric table has to decide properly; the status bar shows placeholder icons; sounds and transitions are not shown (durations are in the spec sheet).</footer>
<script>var s=document.getElementById('s'),v=document.getElementById('v'),g=document.getElementById('g');function u(){var q=+s.value,k=q/4;v.textContent=k.toFixed(2)+'x';g.style.setProperty('--w',(320*k)+'px');}s.oninput=u;u();</script>""" % (CSS, CW, CH, cards)

if __name__ == "__main__":
    out = os.path.join(ROOT, "UI", "holo-444-preview.html")
    open(out, "w").write(page())
    print("wrote UI/holo-444-preview.html: %d screens, grid %dx%d icon %.0f dp text %.1f sp hotseat %d" % (len(SCREENS), G_ROWS, G_COLS, G_ICON, G_TEXT, G_HOT))
