#!/usr/bin/env python3
"""Pixel-style SNES preset for OBS input-overlay (snes9x-like look).

Every shape is defined as a filled mask on a small native pixel grid.
Unpressed = 1-px outline of the mask, pressed = mask filled.
Everything is scaled up with nearest neighbour, so it stays crisp pixel art.
Run: python3 make_preset_pixel.py
"""
import json
from PIL import Image

SCALE = 6          # size of one "pixel" in the overlay
ALPHA = 255        # opacity of outlines and fill (0-255)
GAP = 3            # input-overlay CFG_INNER_BORDER
IDLE_WIDTH = 2     # outline width (native px) of unpressed buttons
LABEL = (255, 255, 255)  # letter colour on pressed ABXY, None = cut out (transparent)

DPAD = (70, 140, 235)
X_COL = (50, 95, 225)
Y_COL = (60, 165, 85)
A_COL = (225, 50, 55)
B_COL = (245, 200, 40)
SHOULDER = (60, 160, 140)
SYS = (150, 150, 165)

B, A, Y, X, SELECT, START, L, R, UP, DOWN, LEFT, RIGHT = 0, 1, 2, 3, 4, 6, 9, 10, 11, 12, 13, 14


def from_rows(rows):
    return {(x, y) for y, r in enumerate(rows) for x, c in enumerate(r) if c == "#"}


def rect(w, h, cut=1):
    m = {(x, y) for x in range(w) for y in range(h)}
    if cut:
        m -= {(0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)}
    return m


OVAL = from_rows([
    "..#######..",
    ".#########.",
    "###########",
    "###########",
    "###########",
    "###########",
    "###########",
    ".#########.",
    "..#######..",
])

SHOULDER_R = from_rows([
    "##########..",
    "###########.",
    "############",
    "############",
    "############",
    "......######",
    "......######",
    "......######",
    "......######",
    "......######",
])
SHOULDER_L = {(11 - x, y) for x, y in SHOULDER_R}

ARM_V, ARM_H = rect(7, 10), rect(10, 7)
PILL = rect(8, 5)


def erode(m):
    return {(x, y) for x, y in m
            if all((x + dx, y + dy) in m for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)))}


def outline(mask, width=1):
    # falls back to thinner only if the shape would otherwise be completely filled
    for w in range(width, 0, -1):
        inner = set(mask)
        for _ in range(w):
            inner = erode(inner)
        if w == 1 or inner:  # never fill a shape completely
            return set(mask) - inner


# 4x5, blocky SNES-font style
GLYPHS = {
    "A": [".##.", "#..#", "####", "#..#", "#..#"],
    "B": ["###.", "#..#", "###.", "#..#", "###."],
    "X": ["#..#", "#..#", ".##.", "#..#", "#..#"],
    "Y": ["#..#", "#..#", ".###", "...#", "###."],  # y-Form wie im SNES-Font
}


def render(mask, color, filled, label=None):
    pts = mask if filled else outline(mask, IDLE_WIDTH)
    letter = set()
    if filled and label:  # letter on the filled button
        g = from_rows(GLYPHS[label])
        ox = (max(x for x, _ in mask) + 1 - 4) // 2
        oy = (max(y for _, y in mask) + 1 - 5) // 2
        letter = {(x + ox, y + oy) for x, y in g}
        pts = pts - letter
        if LABEL is None:
            letter = set()
    w = max(x for x, _ in mask) + 1
    h = max(y for _, y in mask) + 1
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    for p in pts:
        img.putpixel(p, color + (ALPHA,))
    for p in letter:
        img.putpixel(p, LABEL + (ALPHA,))
    return img.resize((w * SCALE, h * SCALE), Image.NEAREST)


# native layout -----------------------------------------------------------
dcx, dcy = 22, 24      # d-pad centre
fcx, fcy = 72, 24      # face button centre
ELEMENTS = [  # id, code, mask, colour, native x, native y
    ("L", L, SHOULDER_L, SHOULDER, 1, 3),
    ("R", R, SHOULDER_R, SHOULDER, 83, 3),
    ("up", UP, ARM_V, DPAD, dcx - 3, dcy - 14),
    ("down", DOWN, ARM_V, DPAD, dcx - 3, dcy + 5),
    ("left", LEFT, ARM_H, DPAD, dcx - 14, dcy - 3),
    ("right", RIGHT, ARM_H, DPAD, dcx + 5, dcy - 3),
    ("X", X, OVAL, X_COL, fcx - 5, fcy - 15),
    ("Y", Y, OVAL, Y_COL, fcx - 17, fcy - 4),
    ("A", A, OVAL, A_COL, fcx + 7, fcy - 4),
    ("B", B, OVAL, B_COL, fcx - 5, fcy + 7),
]
NW, NH = 96, 42
W, H = NW * SCALE, NH * SCALE

sprites = [(e, render(e[2], e[3], False), render(e[2], e[3], True, e[0] if e[0] in GLYPHS else None)) for e in ELEMENTS]
sheet_w = sum(s[1].width for s in sprites) + GAP * (len(sprites) + 1)
sheet_h = max(s[1].height for s in sprites) * 2 + GAP * 3
sheet = Image.new("RGBA", (sheet_w, sheet_h), (0, 0, 0, 0))

idle_view = Image.new("RGBA", (W, H), (0, 0, 0, 0))
demo_view = Image.new("RGBA", (W, H), (0, 0, 0, 0))
demo_pressed = {"right", "A", "R"}

elems, cx = [], GAP
for (eid, code, _, _, nx, ny), idle, prs in sprites:
    w, h = idle.size
    sheet.paste(idle, (cx, GAP))
    sheet.paste(prs, (cx, GAP + h + GAP))
    pos = (nx * SCALE, ny * SCALE)
    elems.append({"type": 2, "pos": list(pos), "id": eid, "z_level": 1,
                  "mapping": [cx, GAP, w, h], "code": code})
    idle_view.alpha_composite(idle, pos)
    demo_view.alpha_composite(prs if eid in demo_pressed else idle, pos)
    cx += w + GAP

sheet.save("snes-pixel.png")
with open("snes-pixel.json", "w") as f:
    json.dump({"default_width": 0, "default_height": 0, "space_h": 0, "space_v": 0,
               "flags": 4, "overlay_width": W, "overlay_height": H, "elements": elems}, f, indent=4)

pv = Image.new("RGBA", (W, H * 2 + 12), (0, 0, 0, 255))
for i, view in enumerate((idle_view, demo_view)):
    bg = Image.new("RGBA", (W, H), (52, 56, 62, 255))
    pv.paste(Image.alpha_composite(bg, view), (0, i * (H + 12)))
pv.convert("RGB").save("preview-pixel.png")
print("ok", W, H, sheet.size)
