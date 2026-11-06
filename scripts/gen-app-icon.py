#!/usr/bin/env python3
"""Generate a Mozhi app launcher icon (rounded-square, dark gradient,
cyan ring, bold monogram).

Usage:
    python3 scripts/gen-app-icon.py LETTER OUT.png [LABEL]

Examples:
    python3 scripts/gen-app-icon.py M npm/lib/app-template/assets/icon.png
    python3 scripts/gen-app-icon.py C examples/counter-app/assets/icon.png

Requires Pillow. The generated PNGs are committed; rerun only when
changing the template artwork.
"""

import sys

from PIL import Image, ImageDraw, ImageFont

SIZE = 512
RADIUS = 112
BG_TOP = (11, 18, 32)      # #0B1220
BG_BOTTOM = (18, 35, 58)   # #12233A
RING = (34, 211, 238)      # #22D3EE
RING_DIM = (24, 120, 148)
MONO = (230, 247, 255)     # #E6F7FF
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    letter = sys.argv[1][:2]
    out = sys.argv[2]

    img = Image.new("RGB", (SIZE, SIZE), BG_TOP)
    d = ImageDraw.Draw(img)

    # vertical gradient background
    for y in range(SIZE):
        d.line([(0, y), (SIZE, y)], fill=lerp(BG_TOP, BG_BOTTOM, y / (SIZE - 1)))

    # rounded-rect mask so the outside corners stay flat dark
    mask = Image.new("L", (SIZE, SIZE), 0)
    ImageDraw.Draw(mask).rounded_rectangle(
        [0, 0, SIZE - 1, SIZE - 1], radius=RADIUS, fill=255
    )
    flat = Image.new("RGB", (SIZE, SIZE), (7, 10, 16))
    img = Image.composite(img, flat, mask)
    d = ImageDraw.Draw(img)

    # inner ring (two strokes for a soft double edge)
    d.rounded_rectangle(
        [46, 46, SIZE - 46, SIZE - 46], radius=RADIUS - 40,
        outline=RING_DIM, width=8,
    )
    d.rounded_rectangle(
        [58, 58, SIZE - 58, SIZE - 58], radius=RADIUS - 50,
        outline=RING, width=6,
    )

    # monogram
    font = ImageFont.truetype(FONT, 264 if len(letter) == 1 else 196)
    bbox = d.textbbox((0, 0), letter, font=font)
    w, h = bbox[2] - bbox[0], bbox[3] - bbox[1]
    d.text(((SIZE - w) / 2 - bbox[0], (SIZE - h) / 2 - bbox[1] - 6),
           letter, font=font, fill=MONO)

    img.save(out, compress_level=9)
    print(f"wrote {out} ({SIZE}x{SIZE})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
