#!/usr/bin/env python3
"""Map tiles for the PURR Maps app (Apps/maps), made from OpenStreetMap data. Standard library only.

    maps.py build --bbox SOUTH WEST NORTH EAST [--out DIR]   tiles for an area, ready to copy to the SD card as /sd/purr/maps/
    maps.py serve [--dir DIR] [--port 47802]                 serves tiles to the device over Wi-Fi, making each missing one when it is first asked for

Map data (c) OpenStreetMap contributors, Open Database Licence (https://www.openstreetmap.org/copyright). The tiles keep that licence; the app shows the
credit. Data comes from an Overpass API server: what is sent is only the rectangle asked for, with a generic client name. The tile format is in
Apps/maps/map_draw.h.
"""
import argparse
import json
import math
import os
import re
import socket
import struct
import sys
import threading
import time
import unicodedata
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

OVERPASS = "https://overpass-api.de/api/interpreter"
AGENT = "purr-maps/1.0"
EXTENT = 4096
TILE_MAX = 150 * 1024          # the app's slot is 160 KB
WATER, GREEN, ROAD, RAIL, BUILDING, ISLAND = 1, 2, 3, 4, 5, 6
ROAD_CLASS = {"motorway": 4, "motorway_link": 3, "trunk": 4, "trunk_link": 3, "primary": 3, "primary_link": 3, "secondary": 2, "secondary_link": 2,
              "tertiary": 2, "tertiary_link": 2, "residential": 1, "unclassified": 1, "living_street": 1, "service": 1, "road": 1,
              "pedestrian": 0, "footway": 0, "path": 0, "cycleway": 0, "track": 0, "steps": 0, "bridleway": 0}
GREEN_TAGS = {"leisure": {"park", "garden", "pitch", "golf_course", "playground", "nature_reserve"},
              "landuse": {"grass", "forest", "meadow", "recreation_ground", "cemetery", "village_green"},
              "natural": {"wood", "scrub", "grassland"}}
PLACES = {"city", "town", "village", "suburb", "quarter", "neighbourhood"}


# ------------------------------------------------------------------ positions

def world(lat, lon, z):
    """Latitude and longitude to Web Mercator tile units at zoom z (x east, y south)."""
    n = 2.0 ** z
    return (lon + 180.0) / 360.0 * n, (1.0 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2.0 * n


def latlon(x, y, z):
    n = 2.0 ** z
    return math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n)))), x / n * 360.0 - 180.0


def tile_bbox(z, x, y, margin=0.03):
    north, west = latlon(x - margin, y - margin, z)
    south, east = latlon(x + 1 + margin, y + 1 + margin, z)
    return south, west, north, east


# ------------------------------------------------------------------ data

def query(bbox, overview):
    """The Overpass query for a rectangle; overview leaves out what zoom 12 does not draw."""
    b = "%.6f,%.6f,%.6f,%.6f" % bbox
    wide = "%.6f,%.6f,%.6f,%.6f" % (bbox[0] - 0.05, bbox[1] - 0.07, bbox[2] + 0.05, bbox[3] + 0.07)    # open sea has its coast elsewhere
    roads = '["highway"~"^(motorway|motorway_link|trunk|trunk_link|primary|primary_link|secondary|tertiary)$"]' if overview else '["highway"]'
    parts = ['way%s(%s);' % (roads, b),
             'way["natural"="coastline"](%s);' % wide,
             'way["natural"~"^(water|wood|scrub|grassland)$"](%s);' % b,
             'relation["natural"~"^(water|wood)$"](%s);' % b,
             'way["waterway"="riverbank"](%s);' % b,
             'way["landuse"~"^(grass|forest|meadow|recreation_ground|cemetery|village_green|reservoir|basin)$"](%s);' % b,
             'way["leisure"~"^(park|garden|pitch|golf_course|playground|nature_reserve)$"](%s);' % b,
             'relation["leisure"~"^(park|nature_reserve)$"](%s);' % b,
             'node["place"~"^(city|town|village|suburb|quarter|neighbourhood)$"](%s);' % b]
    if not overview:
        parts += ['way["building"](%s);' % b, 'relation["building"](%s);' % b, 'way["railway"~"^(rail|light_rail|tram)$"](%s);' % b]
    else:
        parts += ['way["railway"="rail"](%s);' % b]
    return "[out:json][timeout:180];(%s);out geom;" % "".join(parts)


_overpass_lock = threading.Lock()


def fetch(bbox, overview):
    with _overpass_lock:                       # one request at a time, as the public server asks
        data = urllib.parse.urlencode({"data": query(bbox, overview)}).encode()
        for attempt in range(4):
            try:
                req = urllib.request.Request(OVERPASS, data=data, headers={"User-Agent": AGENT})
                with urllib.request.urlopen(req, timeout=240) as r:
                    return json.load(r)["elements"]
            except Exception as e:             # busy server (429/504) or a dropped connection: wait and try again
                if attempt == 3:
                    raise
                print("  overpass: %s; trying again" % e, file=sys.stderr)
                time.sleep(10 * (attempt + 1))


# ------------------------------------------------------------------ geometry (tile units, y down)

def simplify(pts, tol):
    if len(pts) <= 2:
        return pts
    if pts[0] == pts[-1]:                      # a ring: cut it at its far point, so both halves have ends to keep
        far = max(range(len(pts)), key=lambda i: (pts[i][0] - pts[0][0]) ** 2 + (pts[i][1] - pts[0][1]) ** 2)
        if 0 < far < len(pts) - 1:
            return simplify(pts[:far + 1], tol)[:-1] + simplify(pts[far:], tol)
    keep = [False] * len(pts)
    keep[0] = keep[-1] = True
    stack = [(0, len(pts) - 1)]
    while stack:
        a, b = stack.pop()
        ax, ay = pts[a]
        dx, dy = pts[b][0] - ax, pts[b][1] - ay
        length = math.hypot(dx, dy) or 1e-9
        best, at = 0.0, None
        for i in range(a + 1, b):
            d = abs(dy * (pts[i][0] - ax) - dx * (pts[i][1] - ay)) / length
            if d > best:
                best, at = d, i
        if at is not None and best > tol:
            keep[at] = True
            stack += [(a, at), (at, b)]
    return [p for p, k in zip(pts, keep) if k]


def simplify_to(pts, tol, cap):
    out = simplify(pts, tol)
    while len(out) > cap:
        tol *= 1.6
        out = simplify(pts, tol)
    return out


def area(pts):
    return sum(pts[i - 1][0] * pts[i][1] - pts[i][0] * pts[i - 1][1] for i in range(len(pts))) / 2.0


def clip_ring(pts, lo, hi):
    """Sutherland-Hodgman against the square lo..hi."""
    for axis, limit, sign in ((0, lo, 1), (0, hi, -1), (1, lo, 1), (1, hi, -1)):
        out = []
        for i in range(len(pts)):
            p, q = pts[i - 1], pts[i]
            pin, qin = (p[axis] - limit) * sign >= 0, (q[axis] - limit) * sign >= 0
            if pin != qin:
                t = (limit - p[axis]) / (q[axis] - p[axis])
                out.append((p[0] + (q[0] - p[0]) * t, p[1] + (q[1] - p[1]) * t))
            if qin:
                out.append(q)
        pts = out
        if not pts:
            break
    return pts


def clip_segment(p, q, lo, hi):
    t0, t1 = 0.0, 1.0
    dx, dy = q[0] - p[0], q[1] - p[1]
    for num, den in ((p[0] - lo, -dx), (hi - p[0], dx), (p[1] - lo, -dy), (hi - p[1], dy)):
        if den == 0:
            if num < 0:
                return None
            continue
        t = num / den
        if den < 0:
            t0 = max(t0, t)
        else:
            t1 = min(t1, t)
    if t0 > t1:
        return None
    a = p if t0 == 0 else (p[0] + dx * t0, p[1] + dy * t0)
    b = q if t1 == 1 else (p[0] + dx * t1, p[1] + dy * t1)
    return a, b, t0 > 0, t1 < 1


def clip_line(pts, lo, hi):
    """The pieces of a line inside the square."""
    pieces, cur = [], []
    for i in range(len(pts) - 1):
        c = clip_segment(pts[i], pts[i + 1], lo, hi)
        if c is None:
            continue
        a, b, entered, left = c
        if not cur or entered:
            if len(cur) > 1:
                pieces.append(cur)
            cur = [a]
        cur.append(b)
        if left:
            pieces.append(cur)
            cur = []
    if len(cur) > 1:
        pieces.append(cur)
    return pieces


def join_ways(ways):
    """Ways (lists of points) joined end to start into the longest chains, keeping their direction."""
    starts = {}
    for i, w in enumerate(ways):
        starts.setdefault(w[0], []).append(i)
    ends = {w[-1] for w in ways}
    used, chains = [False] * len(ways), []
    order = sorted(range(len(ways)), key=lambda i: ways[i][0] in ends)      # true beginnings first
    for i in order:
        if used[i]:
            continue
        used[i] = True
        chain = list(ways[i])
        while chain[0] != chain[-1]:
            nxt = next((j for j in starts.get(chain[-1], []) if not used[j]), None)
            if nxt is None:
                break
            used[nxt] = True
            chain += ways[nxt][1:]
        chains.append(chain)
    return chains


def sea(chains, lo, hi):
    """Water and island polygons for one tile from the coastline chains (land on the left of their direction, as OpenStreetMap draws them)."""
    side = hi - lo

    def along(p):                              # distance round the square, clockwise on screen
        x, y = p
        d = (abs(y - lo), abs(x - hi), abs(y - hi), abs(x - lo))
        e = d.index(min(d))
        return (x - lo, side + (y - lo), 2 * side + (hi - x), 3 * side + (hi - y))[e]

    pieces, rings = [], []
    for chain in chains:
        if chain[0] == chain[-1] and all(lo < x < hi and lo < y < hi for x, y in chain):
            rings.append(chain)
            continue
        for piece in clip_line(chain, lo, hi):
            on_edge = lambda p: min(abs(p[0] - lo), abs(p[0] - hi), abs(p[1] - lo), abs(p[1] - hi)) < 0.01
            if on_edge(piece[0]) and on_edge(piece[-1]):
                pieces.append(piece)
    out, used = [], [False] * len(pieces)
    corners = [(side * k, c) for k, c in enumerate([(lo, lo), (hi, lo), (hi, hi), (lo, hi)])]
    for i in range(len(pieces)):
        if used[i]:
            continue
        ring, k = [], i
        while not used[k]:
            used[k] = True
            ring += pieces[k]
            t = along(pieces[k][-1])
            gap = lambda s: (s - t) % (4 * side)
            nxt = min(range(len(pieces)), key=lambda j: gap(along(pieces[j][0])))
            stop = gap(along(pieces[nxt][0]))
            ring += [c for d, c in sorted(corners, key=lambda dc: gap(dc[0])) if 0 < gap(d) < stop]
            k = nxt
        out.append((WATER, ring))
    islands = [r for r in rings if area(r) < 0]           # anticlockwise on the map (y runs down here)
    if not pieces:
        wet = bool(islands)
        if not wet and chains:
            mid = (lo + side / 2, lo + side / 2)
            best = None
            for chain in chains:
                for a, b in zip(chain, chain[1:]):
                    dx, dy = b[0] - a[0], b[1] - a[1]
                    t = max(0.0, min(1.0, ((mid[0] - a[0]) * dx + (mid[1] - a[1]) * dy) / ((dx * dx + dy * dy) or 1e-9)))
                    cx, cy = a[0] + dx * t, a[1] + dy * t
                    d = (mid[0] - cx) ** 2 + (mid[1] - cy) ** 2
                    if best is None or d < best[0]:
                        best = (d, (mid[0] - cx) * -dy + (mid[1] - cy) * dx > 0)
            wet = bool(best and best[1])
        if wet:
            out.append((WATER, [(lo, lo), (hi, lo), (hi, hi), (lo, hi)]))
    out += [(ISLAND, r) for r in islands]
    out += [(WATER, r) for r in rings if area(r) >= 0]
    return out


# ------------------------------------------------------------------ elements

def height(tags):
    def number(key):
        m = re.match(r"\s*(\d+(\.\d+)?)", tags.get(key, ""))
        return float(m.group(1)) if m else None
    h = number("height")
    if h is None:
        levels = number("building:levels")
        if levels is not None:
            h = levels * 3 + 1
        else:
            h = {"garage": 3, "garages": 3, "shed": 3, "roof": 3, "house": 7, "detached": 7, "semidetached_house": 7, "terrace": 7,
                 "apartments": 14, "commercial": 10, "office": 14, "church": 14, "cathedral": 30}.get(tags.get("building"), 8)
    return int(max(3, min(250, round(h))))


def ascii_name(text):
    t = unicodedata.normalize("NFKD", text)
    t = "".join(c for c in t if 32 <= ord(c) < 127)
    return t.strip()[:30]


def rings_of(element, role):
    """The closed outlines of a way, or of a relation's members with this role."""
    def points(g):
        return [(p["lat"], p["lon"]) for p in g if p]
    if element["type"] == "way":
        g = points(element.get("geometry", []))
        return [g] if role == "outer" and len(g) > 3 and g[0] == g[-1] else []
    ways = [points(m.get("geometry", [])) for m in element.get("members", [])
            if m.get("type") == "way" and (m.get("role") or "outer") == role]
    ways = [w for w in ways if len(w) > 1]
    for i in range(len(ways)):                 # members may run either way round: turn each to follow the one before
        if i and ways[i - 1][-1] != ways[i][0] and ways[i - 1][-1] == ways[i][-1]:
            ways[i] = ways[i][::-1]
    return [r for r in join_ways(ways) if len(r) > 3 and r[0] == r[-1]] if ways else []


def make_tile(elements, z, tx, ty):
    """One tile's bytes from the elements that may touch it."""
    scale = EXTENT
    detail = z == 15
    tol_line, tol_build = (7.0, 6.0) if detail else (9.0, 9.0)

    def local(g):
        out = []
        for lat, lon in g:
            x, y = world(lat, lon, z)
            out.append(((x - tx) * scale, (y - ty) * scale))
        return out

    feats, buildings, labels, coast, streets = [], [], [], [], {}

    def polygon(kind, ring):
        ring = clip_ring(ring, -48, EXTENT + 48)
        if len(ring) < 3:
            return
        ring = simplify_to(ring + ring[:1], tol_line, 300)[:-1]
        if len(ring) >= 3 and abs(area(ring)) > 2000:
            feats.append((kind, 0, ring))

    for el in elements:
        tags = el.get("tags", {})
        if el["type"] == "node":
            if tags.get("place") in PLACES and tags.get("name"):
                x, y = local([(el["lat"], el["lon"])])[0]
                if 0 <= x < EXTENT and 0 <= y < EXTENT:
                    name = ascii_name(tags.get("name:en") or tags["name"])
                    if name:
                        labels.append((x, y, 0, name))
            continue
        geom = [(p["lat"], p["lon"]) for p in el.get("geometry", []) if p] if el["type"] == "way" else None
        if tags.get("natural") == "coastline" and geom and len(geom) > 1:
            coast.append(geom)
            continue
        if "building" in tags and detail:
            for ring in rings_of(el, "outer"):
                pts = local(ring)
                cx = sum(p[0] for p in pts[:-1]) / (len(pts) - 1)
                cy = sum(p[1] for p in pts[:-1]) / (len(pts) - 1)
                if not (0 <= cx < EXTENT and 0 <= cy < EXTENT):
                    continue                   # a building belongs to the tile its middle is in
                pts = simplify_to(pts, tol_build, 64)[:-1]
                if len(pts) >= 3 and abs(area(pts)) > 600:
                    buildings.append((abs(area(pts)), (BUILDING, height(tags), pts)))
            continue
        water = tags.get("natural") == "water" or tags.get("waterway") == "riverbank" or tags.get("landuse") in ("reservoir", "basin")
        green = any(tags.get(k) in v for k, v in GREEN_TAGS.items())
        if water or green:
            for ring in rings_of(el, "outer"):
                polygon(WATER if water else GREEN, local(ring)[:-1])
            if water and el["type"] == "relation":
                for ring in rings_of(el, "inner"):
                    polygon(ISLAND, local(ring)[:-1])
            continue
        if not geom or len(geom) < 2 or tags.get("tunnel") not in (None, "no") or tags.get("area") == "yes":
            continue
        if tags.get("highway") in ROAD_CLASS:
            kind, attr = ROAD, ROAD_CLASS[tags["highway"]]
            if not detail and attr < 2:
                continue
        elif tags.get("railway") in ("rail", "light_rail", "tram"):
            kind, attr = RAIL, 0
        else:
            continue
        for piece in clip_line(local(geom), -200, EXTENT + 200):
            piece = simplify(piece, tol_line)
            for i in range(0, len(piece) - 1, 199):
                feats.append((kind, attr, piece[i:i + 200]))
        if kind == ROAD and attr >= 1 and tags.get("name"):
            name = ascii_name(tags.get("name:en") or tags["name"])
            for piece in clip_line(local(geom), 0, EXTENT):
                for a, b in zip(piece, piece[1:]):
                    length = math.hypot(b[0] - a[0], b[1] - a[1])
                    if name and length > streets.get(name, (0,))[0]:
                        streets[name] = (length, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2, attr)

    if coast:
        chains = join_ways(coast)
        for kind, ring in sea([local(c) for c in chains], -48, EXTENT + 48):
            ring = simplify_to(ring + ring[:1], tol_line, 500)[:-1]
            if len(ring) >= 3:
                feats.append((kind, 0, ring))
    for name, (length, x, y, attr) in sorted(streets.items(), key=lambda s: (-s[1][3], -s[1][0]))[:24]:
        labels.append((x, y, 1, name))

    def pack(f):
        kind, attr, pts = f
        flat = [int(max(-32768, min(32767, round(v)))) for p in pts for v in p]
        return struct.pack("<BBH%dh" % len(flat), kind, attr, len(pts), *flat)

    tail = b"".join(struct.pack("<hhBB", int(round(x)), int(round(y)), kind, len(n)) + n.encode("ascii") for x, y, kind, n in labels)
    # When a tile is too big the end is cut off: water and parks go first in the file, then roads from the largest, rail last.
    feats.sort(key=lambda f: {WATER: 0, ISLAND: 0, GREEN: 1, RAIL: 7}.get(f[0], 6 - f[1]))
    body = [pack(f) for f in feats]
    used = 20 + len(tail) + sum(map(len, body))
    buildings.sort(key=lambda b: -b[0])        # the largest first: the small ones go when a tile is too big
    kept = []
    for _, f in buildings:
        p = pack(f)
        if used + len(p) > TILE_MAX:
            break
        used += len(p)
        kept.append(p)
    body += kept
    while used > TILE_MAX and body:            # very dense without buildings: drop from the end
        used -= len(body.pop())
    head = struct.pack("<4sBBHIIHH", b"PMT1", z, 0, EXTENT, tx, ty, len(body), len(labels))
    return head + b"".join(body) + tail


def write(path, data):
    with open(path + ".part", "wb") as fh:
        fh.write(data)
    os.replace(path + ".part", path)


def lan_address():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))       # sends nothing: it only picks the outgoing interface
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def build(args):
    south, west, north, east = args.bbox
    if not (-85 < south < north < 85 and -180 <= west < east <= 180):
        sys.exit("--bbox is SOUTH WEST NORTH EAST in degrees")
    km2 = (north - south) * 111.2 * (east - west) * 111.2 * math.cos(math.radians((north + south) / 2))
    if km2 > 150 and not args.json:
        sys.exit("that is %d km2: the public server is for small areas, build at most 150 km2 at a time" % km2)
    if args.json:
        with open(args.json) as fh:
            elements = json.load(fh)["elements"]
    else:
        print("asking %s for %.0f km2..." % (OVERPASS.split('/')[2], km2))
        elements = fetch(tuple(args.bbox), False)
    print("%d elements" % len(elements))
    os.makedirs(args.out, exist_ok=True)
    for z in (15, 12):
        x0, y0 = (int(v) for v in world(north, west, z))
        x1, y1 = (int(v) for v in world(south, east, z))
        total = 0
        for x in range(x0, x1 + 1):
            for y in range(y0, y1 + 1):
                # A zoom-12 tile reaches far past the rectangle: it gets its own, lighter, request, or its water would be wrong.
                data = make_tile(elements if z == 15 or args.json else fetch(tile_bbox(z, x, y), True), z, x, y)
                write(os.path.join(args.out, "z%d-%d-%d.pmt" % (z, x, y)), data)
                total += len(data)
        print("zoom %d: %d tiles, %d KB" % (z, (x1 - x0 + 1) * (y1 - y0 + 1), total // 1024))
    write(os.path.join(args.out, "start.txt"), ("%.5f %.5f\n" % ((south + north) / 2, (west + east) / 2)).encode())
    write(os.path.join(args.out, "server.txt"), ("http://%s:%d\n" % (lan_address(), args.port)).encode())
    print("copy the files in %s to the SD card's /purr/maps/ folder" % args.out)


TILE_NAME = re.compile(r"^/z(12|15)-(\d{1,5})-(\d{1,5})\.pmt$")


def serve(args):
    os.makedirs(args.dir, exist_ok=True)
    making = threading.Lock()

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            m = TILE_NAME.match(self.path)
            if not m:
                return self.send_error(404)
            z, x, y = (int(v) for v in m.groups())
            if x >= 2 ** z or y >= 2 ** z:
                return self.send_error(404)
            path = os.path.join(args.dir, self.path[1:])
            with making:
                if not os.path.isfile(path):
                    if args.offline:
                        return self.send_error(404)
                    try:
                        print("making %s" % self.path[1:])
                        write(path, make_tile(fetch(tile_bbox(z, x, y), z == 12), z, x, y))
                    except Exception as e:
                        print("  failed: %s" % e, file=sys.stderr)
                        return self.send_error(503)
            with open(path, "rb") as fh:
                data = fh.read()
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    print("map server: http://%s:%d  (tiles in %s)" % (lan_address(), args.port, args.dir))
    ThreadingHTTPServer(("", args.port), Handler).serve_forever()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="command", required=True)
    b = sub.add_parser("build")
    b.add_argument("--bbox", nargs=4, type=float, required=True, metavar=("SOUTH", "WEST", "NORTH", "EAST"))
    b.add_argument("--out", default="out/maps")
    b.add_argument("--json", help="use a saved Overpass answer instead of asking")
    b.add_argument("--port", type=int, default=47802, help="the port written into server.txt")
    s = sub.add_parser("serve")
    s.add_argument("--dir", default="out/maps")
    s.add_argument("--port", type=int, default=47802)
    s.add_argument("--offline", action="store_true", help="serve only the tiles already made")
    args = ap.parse_args()
    (build if args.command == "build" else serve)(args)


if __name__ == "__main__":
    main()
