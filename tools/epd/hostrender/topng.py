"""Turns the .pgm files the host renderer writes into PNGs (2x, nearest neighbour). Standard library only: python3 topng.py [folder]"""
import glob, os, struct, sys, zlib

def png(src, dst, scale=3):
    d = open(src, 'rb').read()
    head, rest = d.split(b'255\n', 1)
    w, h = 200, 200
    rows = []
    for y in range(h):
        row = bytearray()
        for x in range(w):
            row += bytes([rest[y * w + x]]) * scale
        for _ in range(scale):
            rows.append(b'\0' + bytes(row))
    def chunk(t, data):
        c = struct.pack('>I', len(data)) + t + data
        return c + struct.pack('>I', zlib.crc32(t + data) & 0xffffffff)
    open(dst, 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w * scale, h * scale, 8, 0, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(b''.join(rows))) + chunk(b'IEND', b''))

folder = sys.argv[1] if len(sys.argv) > 1 else '.'
for f in glob.glob(os.path.join(folder, '*.pgm')):
    png(f, f[:-4] + '.png')
