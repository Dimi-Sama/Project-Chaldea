#!/usr/bin/env python3
"""Writes the launcher icon (256x256 PNG): the launcher's own concentric-ring emblem on its dark navy. Own artwork, no game
image. Standard library only:  python packaging/linux/make_icon.py packaging/linux/fgo-arcade.png"""
import math, struct, sys, zlib
N = 256
def px(x, y):
    cx = cy = (N - 1) / 2; r = math.hypot(x - cx, y - cy)
    bg = (10, 17, 32)
    if r > 124: return (0, 0, 0, 0)
    def ring(r0, w, col, a=1.0):
        d = abs(r - r0)
        return max(0.0, min(1.0, (w - d) / 1.2)) * a, col
    out = list(bg)
    for r0, w, col, a in ((118, 3.0, (176, 138, 62), 1.0), (92, 1.6, (86, 130, 190), 0.8), (64, 2.0, (212, 175, 86), 0.55)):
        k, c = ring(r0, w, col, a)
        out = [o * (1 - k) + cc * k for o, cc in zip(out, c)]
    # a rising diamond (the "arcade card") in the middle
    dx, dy = abs(x - cx), abs(y - cy)
    if dx + dy < 30:
        k = min(1.0, (30 - (dx + dy)) / 1.5); c = (232, 232, 244)
        out = [o * (1 - k) + cc * k for o, cc in zip(out, c)]
    return (*[int(round(v)) for v in out], 255)
rows = b''.join(b'\0' + b''.join(bytes(px(x, y)) for x in range(N)) for y in range(N))
def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
open(sys.argv[1], 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', N, N, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))
