#!/usr/bin/env python3
"""Turn src/assets/cursor.png into src/assets/cursor.rgba, the texture the menu cursor is drawn from.

Needs Pillow (pip install pillow). Only run this when you change cursor.png: the generated
cursor.rgba is committed, so building the port does not need Python imaging.

File layout (little endian): int32 width, height, hot_x, hot_y, then width*height RGBA8
pixels with premultiplied alpha. The hotspot is the arrow's tip.
"""
import struct
import sys
from pathlib import Path

from PIL import Image

HEIGHT = 20  # pixels tall on a 480-line screen (was 40); the game scales it with the screen height

root = Path(__file__).resolve().parent.parent
src = Path(sys.argv[1]) if len(sys.argv) > 1 else root / "src/assets/cursor.png"
dst = root / "src/assets/cursor.rgba"

im = Image.open(src).convert("RGBA")
im = im.crop(im.getchannel("A").getbbox())            # trim the empty margin
w = round(im.width * HEIGHT / im.height)
im = im.resize((w, HEIGHT), Image.LANCZOS)

px = im.load()
hot = min(((x, y) for y in range(HEIGHT) for x in range(w) if px[x, y][3] >= 200),
          key=lambda p: p[0] + p[1])                  # the corner nearest the top-left

out = bytearray(struct.pack("<4i", w, HEIGHT, hot[0], hot[1]))
for y in range(HEIGHT):
    for x in range(w):
        r, g, b, a = px[x, y]
        out += bytes((r * a // 255, g * a // 255, b * a // 255, a))
dst.write_bytes(out)
print(f"{dst.relative_to(root)}: {w}x{HEIGHT}, hotspot {hot}, {len(out)} bytes")
