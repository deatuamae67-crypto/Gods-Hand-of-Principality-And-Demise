#!/usr/bin/env python3
# God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
# All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
"""Makes the game's own note skins (issue #104): Options > Note skin.

    python3 tools/make_noteskins.py [preview.png]   (needs Pillow and numpy)

writes assets/images/noteSkins/NOTE_assets-<name>.png and .xml for each skin,
and list.txt with their names, as Psych Engine 0.7 and later keep theirs:
the same frame names (purple0000, arrowLEFT0000, left press0000, left
confirm0000, purple hold piece0000, purple hold end0000...) and the same
colour template. In a note, red is its colour, green is white and blue is its
outline colour; the game (or Psych) paints them with the note colours.
Receptors at rest are grey, as they are.

The files are ordinary pictures: change them in any paint program, or copy
one into a Psych Engine mod's images/noteSkins/ (with list.txt) to use it
there. Running this again draws them anew. With a file name, it also draws
every skin in Psych's colours into it, to look at.
"""
import math
import os
import sys

import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets", "images", "noteSkins")

NOTE = 160      # note, receptor and press frames (Psych's are about 155)
CONFIRM = 232   # the receptor's hit, with its glow
HOLD_W = 52     # hold pieces (Psych's: 50 for a 154 note)
PIECE_H = 44
END_H = 64

DIRS = ["left", "down", "up", "right"]
ARROWS = ["arrowLEFT", "arrowDOWN", "arrowUP", "arrowRIGHT"]
COLOURS = ["purple", "blue", "green", "red"]

# Psych's note colours, for the preview: colour, white, outline.
PSYCH = [(0xC24B99, 0xFFFFFF, 0x3C1F56), (0x00FFFF, 0xFFFFFF, 0x1542B7),
         (0x12FA05, 0xFFFFFF, 0x0A4447), (0xF9393F, 0xFFFFFF, 0x651038)]

# Receptors at rest are drawn as they are (no note colours): grey, white
# and a dark outline.
REST = ((146, 164, 178), (236, 242, 247), (22, 24, 32))


# ------------------------------------------------------------ shapes --
# Signed distances in pixels (negative inside), from the frame's centre.

def grid(size):
    y, x = np.mgrid[0:size, 0:size].astype(np.float64)
    c = size / 2.0
    return x + 0.5 - c, y + 0.5 - c


def turned(x, y, d):
    """The coordinates seen by a shape drawn pointing up, for direction d."""
    if d == 0:   # left
        return -y, x
    if d == 1:   # down
        return -x, -y
    if d == 3:   # right
        return y, -x
    return x, y


def sd_polygon(x, y, pts):
    d = np.full(x.shape, np.inf)
    s = np.ones(x.shape)
    n = len(pts)
    for i in range(n):
        ax, ay = pts[i]
        bx, by = pts[i - 1]
        ex, ey = bx - ax, by - ay
        wx, wy = x - ax, y - ay
        t = np.clip((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0, 1.0)
        dx, dy = wx - ex * t, wy - ey * t
        d = np.minimum(d, dx * dx + dy * dy)
        c1 = y >= ay
        c2 = y < by
        c3 = ex * wy > ey * wx
        flip = (c1 & c2 & c3) | (~c1 & ~c2 & ~c3)
        s = np.where(flip, -s, s)
    return s * np.sqrt(d)


def sd_box(x, y, hw, hh, r):
    qx = np.abs(x) - hw + r
    qy = np.abs(y) - hh + r
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


def sd_circle(x, y, r):
    return np.hypot(x, y) - r


def sd_segment(x, y, ax, ay, bx, by):
    ex, ey = bx - ax, by - ay
    wx, wy = x - ax, y - ay
    t = np.clip((wx * ex + wy * ey) / (ex * ex + ey * ey), 0.0, 1.0)
    return np.hypot(wx - ex * t, wy - ey * t)


def cover(d):
    """How much of a pixel is inside, from its signed distance."""
    return np.clip(0.5 - d, 0.0, 1.0)


def smooth(a, b, t):
    t = np.clip((t - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


# ------------------------------------------------------------ the look --
# A head is drawn from three things, each a picture of weights:
#   fill  the shape itself (signed distance), with an outline around it
#   shine where it turns white (0..1)
#   shade where its colour darkens toward the outline colour (0..1)

class Look:
    def __init__(self, shape, outline=8.0, shine=None, shade=None, hollow=0.0, turns=True):
        self.shape = shape        # (x, y, k) -> distance, pointing up; k: size factor
        self.outline = outline
        self.shine = shine        # (x, y, d, X, Y, k) -> 0..1 (X, Y: on screen, unturned)
        self.shade = shade
        self.hollow = hollow      # > 0: only a ring this wide, the middle see-through
        self.turns = turns        # False: the same picture for every direction


def call(fn, x, y, dist, X, Y, k, d):
    """A shine or shade; those that need the direction take it as d."""
    if fn.__code__.co_argcount > 6:
        return fn(x, y, dist, X, Y, k, d)
    return fn(x, y, dist, X, Y, k)


def weights(look, size, d, k=1.0):
    """Template weights (r: colour, g: white, b: outline) and alpha of a head."""
    X, Y = grid(size)
    x, y = turned(X, Y, d) if look.turns else (X, Y)
    dist = look.shape(x, y, k)
    ow = look.outline * k
    alpha = cover(dist - ow)
    inside = cover(dist)
    if look.hollow > 0:
        middle = cover(dist + look.hollow * k)        # cut out, an outline around it
        faint = cover(dist + look.hollow * k + ow)    # and a faint shadow inside
        alpha = alpha * (1 - faint) + faint * 0.18
        inside = inside * (1 - middle)
    shine = call(look.shine, x, y, dist, X, Y, k, d) if look.shine else np.zeros_like(dist)
    shade = call(look.shade, x, y, dist, X, Y, k, d) if look.shade else np.zeros_like(dist)
    shine = np.clip(shine, 0, 1) * inside
    shade = np.clip(shade, 0, 1) * inside * (1 - shine)
    r = inside - shine - shade
    g = shine
    b = 1.0 - inside + shade
    return np.clip(r, 0, 1), np.clip(g, 0, 1), np.clip(b, 0, 1), np.clip(alpha, 0, 1), dist, ow


def rgba(r, g, b, a):
    out = np.stack([r, g, b, a], axis=-1)
    return Image.fromarray(np.clip(np.round(out * 255), 0, 255).astype(np.uint8), "RGBA")


def head(look, d):
    r, g, b, a, _, _ = weights(look, NOTE, d)
    return rgba(r, g, b, a)


def rest(look, d):
    """A receptor at rest: grey, in its own colours (not painted)."""
    r, g, b, a, _, _ = weights(look, NOTE, d)
    col = [r * REST[0][i] + g * REST[1][i] + b * REST[2][i] for i in range(3)]
    return rgba(col[0] / 255, col[1] / 255, col[2] / 255, a)


def press(look, d, k):
    """A key held down: smaller and dull (the note colours, darkened)."""
    r, g, b, a, _, _ = weights(look, NOTE, d, k)
    return rgba(0.42 * r + 0.12 * b + 0.78 * g, 0.22 * r + 0.10 * b + 1.0 * g, 0.24 * r + 0.30 * b + 0.78 * g, a)


def confirm(look, d, k, glow):
    """A note hit: bright, with a glow around it."""
    r, g, b, a, dist, ow = weights(look, CONFIRM, d, k)
    cr = 1.0 * r + 0.62 * b + 1.0 * g
    cg = 0.5 * r + 0.62 * b + 1.0 * g
    cb = 0.35 * r + 0.30 * b + 1.0 * g
    out = np.maximum(dist - ow, 0)
    ga = glow * np.exp(-out / 15.0) * (1 - a)
    A = a + ga
    safe = np.maximum(A, 1e-6)
    R = (cr * a + 1.0 * ga) / safe
    G = (cg * a + 0.42 * ga) / safe
    B = (cb * a + 0.0 * ga) / safe
    return rgba(R, G, B, np.clip(A, 0, 1))


# Holds: a band down the middle, the end with the skin's tip.
def hold_band(look_hold, height, end):
    y, x = np.mgrid[0:height, 0:HOLD_W].astype(np.float64)
    x = x + 0.5 - HOLD_W / 2.0
    y = y + 0.5
    ow = look_hold["outline"]
    half = HOLD_W / 2.0
    if end:
        dist = look_hold["end"](x, y, half - ow, height - ow)
    else:
        dist = np.abs(x) - (half - ow)
    alpha = cover(dist - ow)
    inside = cover(dist)
    shine = look_hold["shine"](x, y, dist) * inside if look_hold.get("shine") else np.zeros_like(dist)
    if look_hold.get("hollow"):
        middle = cover(dist + look_hold["hollow"])
        faint = cover(dist + look_hold["hollow"] + ow)
        alpha = alpha * (1 - faint) + faint * 0.18
        inside = inside * (1 - middle)
        shine = shine * (1 - middle)
    r = inside - shine
    b = 1 - inside
    return rgba(np.clip(r, 0, 1), np.clip(shine, 0, 1), np.clip(b, 0, 1), alpha)


def round_end(x, y, hw, bottom):
    """A band that ends in a half circle at the bottom."""
    cy = bottom - hw
    return np.where(y < cy, np.abs(x) - hw, np.hypot(x, y - cy) - hw)


def flat_end(x, y, hw, bottom):
    return np.maximum(np.abs(x) - hw, y - bottom)


def point_end(x, y, hw, bottom):
    """A band that ends in a point."""
    tip = bottom
    top = bottom - hw * 1.3
    pts = [(-hw, -10.0), (hw, -10.0), (hw, top), (0.0, tip), (-hw, top)]
    return sd_polygon(x, y, pts)


def left_stripe(x, y, dist):
    return smooth(-HOLD_W / 2 + 9, -HOLD_W / 2 + 12, x) * (1 - smooth(-HOLD_W / 2 + 14, -HOLD_W / 2 + 17, x)) * 0.9


# ---------------------------------------------------------- the skins --

def arrow_pts(head_w, head_y, stem_w, stem_end, tip):
    """An arrow pointing up: the tip, the head's corners and the stem."""
    return [(0.0, -tip), (head_w, head_y), (stem_w, head_y), (stem_w, stem_end),
            (-stem_w, stem_end), (-stem_w, head_y), (-head_w, head_y)]


def light_from_top_left(X, Y, dist, k, band=7.0, strength=1.0):
    """A thin white edge on the side the light comes from."""
    near = smooth(-band * k - 3.0, -band * k, dist) * (1 - smooth(-3.0, -1.0, dist))
    facing = np.clip((-X - Y) / (np.hypot(X, Y) + 1e-6) * 0.9 + 0.2, 0, 1)
    return near * facing * strength


# Bubble: a round, chunky arrow with a shine on it.
def bubble_shape(x, y, k):
    pts = [(px * 70 * k, py * 70 * k) for px, py in arrow_pts(0.78, 0.02, 0.33, 0.70, 0.80)]
    return sd_polygon(x, y, pts) - 9.0 * k


def bubble_shine(x, y, dist, X, Y, k, d=2):
    # The shape again, smaller and moved up and to the left: a shine that
    # follows its outline, brightest at the top.
    sx, sy = turned(X + 5 * k, Y + 8 * k, d)
    gloss = cover(bubble_shape(sx, sy, k) + 15 * k) * (1 - smooth(-40 * k, 25 * k, Y)) * 0.62
    return np.maximum(gloss, light_from_top_left(X, Y, dist, k, 6.0, 0.55))


def bubble_shade(x, y, dist, X, Y, k):
    return smooth(-30.0 * k, 50.0 * k, X + Y) * 0.22


# Sharp: a dart, its two halves lit differently.
def sharp_shape(x, y, k):
    pts = [(0.0, -70 * k), (64 * k, 52 * k), (0.0, 22 * k), (-64 * k, 52 * k)]
    return sd_polygon(x, y, pts)


def sharp_shine(x, y, dist, X, Y, k):
    left = smooth(-1.5, 1.5, -x) * 0.36       # the left half catches the light
    return left + light_from_top_left(X, Y, dist, k, 4.0, 0.5)


def sharp_shade(x, y, dist, X, Y, k):
    return smooth(-1.5, 1.5, x) * 0.16


# Outline: only the arrow's edge, the middle see-through.
def outline_shape(x, y, k):
    pts = [(px * 70 * k, py * 70 * k) for px, py in arrow_pts(0.80, 0.04, 0.34, 0.74, 0.84)]
    return sd_polygon(x, y, pts) - 4.0 * k


def outline_shine(x, y, dist, X, Y, k):
    mid = (1 - smooth(1.0, 2.5, np.abs(dist + 7.0 * k))) * 0.55
    return mid


# Circles: a disc with a white chevron showing the way.
def circle_shape(x, y, k):
    return sd_circle(x, y, 64 * k)


def chevron(x, y, k):
    a = sd_segment(x, y, -24 * k, 14 * k, 0.0, -16 * k)
    b = sd_segment(x, y, 24 * k, 14 * k, 0.0, -16 * k)
    return np.minimum(a, b) - 8.0 * k


def circle_shine(x, y, dist, X, Y, k):
    return np.maximum(cover(chevron(x, y, k)), light_from_top_left(X, Y, dist, k, 6.0, 0.5))


def circle_shade(x, y, dist, X, Y, k):
    return smooth(20 * k, 70 * k, np.hypot(X + 14 * k, Y + 14 * k)) * 0.25


# Bars: flat, as the keys of a piano roll.
def bar_shape(x, y, k):
    return sd_box(x, y, 66 * k, 22 * k, 9 * k)


def bar_shine(x, y, dist, X, Y, k):
    top = smooth(-22 * k, -10 * k, Y) * (1 - smooth(-10 * k, -4 * k, Y)) * 0.55
    return top * cover(dist + 6 * k)


def bar_shade(x, y, dist, X, Y, k):
    return smooth(0.0, 20 * k, Y) * 0.25


# Diamonds: a square on its corner, a white arrowhead in it.
def diamond_shape(x, y, k):
    u, v = (x + y) / math.sqrt(2), (y - x) / math.sqrt(2)
    return sd_box(u, v, 49 * k, 49 * k, 6 * k)


def diamond_shine(x, y, dist, X, Y, k):
    tri = sd_polygon(x, y, [(0.0, -30 * k), (24 * k, 4 * k), (-24 * k, 4 * k)]) - 3 * k
    ring = (1 - smooth(1.0, 2.5, np.abs(dist + 13 * k))) * 0.45
    return np.maximum(cover(tri), ring)


def diamond_shade(x, y, dist, X, Y, k):
    return smooth(-10 * k, 40 * k, X + Y) * 0.2


SKINS = [
    ("Bubble", Look(bubble_shape, 8.0, bubble_shine, bubble_shade),
     {"outline": 5.0, "end": round_end, "shine": left_stripe}),
    ("Sharp", Look(sharp_shape, 7.0, sharp_shine, sharp_shade),
     {"outline": 5.0, "end": point_end, "shine": left_stripe}),
    ("Outline", Look(outline_shape, 7.0, outline_shine, None, hollow=15.0),
     {"outline": 5.0, "end": round_end, "hollow": 6.0}),
    ("Circles", Look(circle_shape, 8.0, circle_shine, circle_shade),
     {"outline": 5.0, "end": round_end, "shine": left_stripe}),
    ("Bars", Look(bar_shape, 7.0, bar_shine, bar_shade, turns=False),
     {"outline": 5.0, "end": flat_end, "shine": left_stripe}),
    ("Diamonds", Look(diamond_shape, 8.0, diamond_shine, diamond_shade),
     {"outline": 5.0, "end": point_end, "shine": left_stripe}),
]

# Pixel: drawn on a grid of 16 by 16 and made ten times bigger, squares kept.
# o: outline, f: colour, h: white, s: colour darkened; pointing up.
PIXEL_ARROW = [
    "................",
    ".......oo.......",
    "......ohfo......",
    ".....ohfffo.....",
    "....ohfffffo....",
    "...ohfffffffo...",
    "..ohfffffffffo..",
    ".ohffffffffffso.",
    ".oooooffffooooo.",
    ".....ohffso.....",
    ".....ohffso.....",
    ".....ohffso.....",
    ".....ohffso.....",
    ".....offsso.....",
    ".....oooooo.....",
    "................",
]
PIXEL_HOLD = ["ohfso", "ohfso"]
PIXEL_END = ["ohfso", "ohfso", "ohfso", "offso", ".ooo."]


def pixel_grid(rows, d):
    g = [list(r.ljust(16, ".")) for r in rows]
    n = len(g)
    out = [["."] * n for _ in range(n)]
    for y in range(n):
        for x in range(n):
            # the cell drawn at (x, y) for direction d
            if d == 2:
                sx, sy = x, y
            elif d == 1:
                sx, sy = n - 1 - x, n - 1 - y
            elif d == 0:   # left: the up picture turned a quarter left
                sx, sy = n - 1 - y, x
            else:          # right
                sx, sy = y, n - 1 - x
            out[y][x] = g[sy][sx]
    return out


def pixel_image(cells, scale, colours):
    h = len(cells)
    w = len(cells[0])
    img = np.zeros((h * scale, w * scale, 4), dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            c = cells[y][x]
            if c == ".":
                continue
            img[y * scale:(y + 1) * scale, x * scale:(x + 1) * scale] = colours[c]
    return Image.fromarray(img, "RGBA")


TEMPLATE_CELLS = {"o": (0, 0, 255, 255), "f": (255, 0, 0, 255), "h": (0, 255, 0, 255), "s": (190, 0, 65, 255)}
REST_CELLS = {"o": REST[2] + (255,), "f": REST[0] + (255,), "h": REST[1] + (255,), "s": (118, 134, 148, 255)}
PRESS_CELLS = {"o": (31, 26, 77, 255), "f": (107, 56, 61, 255), "h": (199, 255, 199, 255), "s": (92, 46, 60, 255)}
CONFIRM_CELLS = {"o": (158, 158, 77, 255), "f": (255, 128, 89, 255), "h": (255, 255, 255, 255), "s": (255, 140, 110, 255)}


def centred(img, size):
    out = Image.new("RGBA", (size, size))
    out.alpha_composite(img, ((size - img.width) // 2, (size - img.height) // 2))
    return out


def pixel_halo(cells, scale, strength):
    """Light around a hit, a square at a time, fading out in steps: cells next
    to the arrow, then the ones next to those."""
    n = len(cells)
    filled = np.array([[c != "." for c in row] for row in cells])
    pad = 3
    grid_ = np.zeros((n + 2 * pad, n + 2 * pad), dtype=bool)
    grid_[pad:pad + n, pad:pad + n] = filled
    ring = np.zeros(grid_.shape)
    grown = grid_.copy()
    for step in range(1, pad + 1):
        nxt = grown.copy()
        nxt[1:, :] |= grown[:-1, :]
        nxt[:-1, :] |= grown[1:, :]
        nxt[:, 1:] |= grown[:, :-1]
        nxt[:, :-1] |= grown[:, 1:]
        ring[nxt & ~grown] = max(0.0, strength - 0.22 * (step - 1))
        grown = nxt
    h = grid_.shape[0] * scale
    halo = np.zeros((h, h, 4), dtype=np.uint8)
    alpha = np.kron(ring, np.ones((scale, scale)))
    halo[..., 0] = 255
    halo[..., 1] = 107
    halo[..., 3] = (alpha * 255).astype(np.uint8)
    return centred(Image.fromarray(halo, "RGBA"), max(CONFIRM, h)).crop(
        ((max(CONFIRM, h) - CONFIRM) // 2, (max(CONFIRM, h) - CONFIRM) // 2,
         (max(CONFIRM, h) + CONFIRM) // 2, (max(CONFIRM, h) + CONFIRM) // 2))


def pixel_frames():
    frames = {}
    for d in range(4):
        cells = pixel_grid(PIXEL_ARROW, d)
        frames[COLOURS[d] + "0000"] = pixel_image(cells, 10, TEMPLATE_CELLS)
        frames[ARROWS[d] + "0000"] = pixel_image(cells, 10, REST_CELLS)
        small = centred(pixel_image(cells, 9, PRESS_CELLS), NOTE)
        held = pixel_image(cells, 10, PRESS_CELLS)
        for i in range(4):
            frames["%s press%04d" % (DIRS[d], i)] = small if i < 2 else held
        flash = pixel_halo(cells, 11, 0.7)
        flash.alpha_composite(centred(pixel_image(cells, 11, CONFIRM_CELLS), CONFIRM))
        settle = pixel_halo(cells, 10, 0.5)
        settle.alpha_composite(centred(pixel_image(cells, 10, CONFIRM_CELLS), CONFIRM))
        for i in range(4):
            frames["%s confirm%04d" % (DIRS[d], i)] = flash if i < 2 else settle
    piece = pixel_image([list(r) for r in PIXEL_HOLD], 10, TEMPLATE_CELLS)
    end = pixel_image([list(r) for r in PIXEL_END], 10, TEMPLATE_CELLS)
    for c in COLOURS:
        frames[c + " hold piece0000"] = piece
        frames[c + " hold end0000"] = end
    return frames


def skin_frames(look, hold):
    frames = {}
    piece = hold_band(hold, PIECE_H, False)
    end = hold_band(hold, END_H, True)
    for d in range(4):
        frames[COLOURS[d] + "0000"] = head(look, d)
        frames[ARROWS[d] + "0000"] = rest(look, d)
        small, held = press(look, d, 0.88), press(look, d, 0.93)
        for i in range(4):
            frames["%s press%04d" % (DIRS[d], i)] = small if i < 2 else held
        flash, settle = confirm(look, d, 1.05, 0.9), confirm(look, d, 1.0, 0.6)
        for i in range(4):
            frames["%s confirm%04d" % (DIRS[d], i)] = flash if i < 2 else settle
    for c in COLOURS:
        frames[c + " hold piece0000"] = piece
        frames[c + " hold end0000"] = end
    return frames


# ------------------------------------------------------------ the atlas --

def pack(frames, width=1024, pad=2):
    """Shelves, tallest first; the same picture shared by several names is
    stored once."""
    unique = []
    ids = {}
    for name, img in frames.items():
        key = (img.size, img.tobytes())
        if key not in ids:
            ids[key] = len(unique)
            unique.append(img)
    order = sorted(range(len(unique)), key=lambda i: (-unique[i].height, -unique[i].width))
    place = {}
    x = y = shelf = 0
    for i in order:
        w, h = unique[i].size
        if x + w > width:
            x, y, shelf = 0, y + shelf + pad, 0
        place[i] = (x, y)
        x += w + pad
        shelf = max(shelf, h)
    height = y + shelf
    sheet = Image.new("RGBA", (width, height))
    for i, (px, py) in place.items():
        sheet.paste(unique[i], (px, py))
    rects = {}
    for name, img in frames.items():
        i = ids[(img.size, img.tobytes())]
        rects[name] = (place[i][0], place[i][1], img.width, img.height)
    return sheet, rects


def write_xml(path, image_name, rects):
    def key(n):
        return n.lower()
    lines = ['<?xml version="1.0" encoding="utf-8"?>',
             '<TextureAtlas imagePath="%s">' % image_name,
             "\t<!-- Pulseforge Rewrite's own note skin: tools/make_noteskins.py -->"]
    for name in sorted(rects, key=key):
        x, y, w, h = rects[name]
        lines.append('\t<SubTexture name="%s" x="%d" y="%d" width="%d" height="%d"/>' % (name, x, y, w, h))
    lines.append("</TextureAtlas>")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def file_key(name):
    return name.strip().lower().replace(" ", "_")


def painted(img, palette):
    """A template frame in a note's colours, as the game's shader paints it."""
    a = np.asarray(img).astype(np.float64) / 255.0
    cols = [np.array([(c >> 16) & 255, (c >> 8) & 255, c & 255], dtype=np.float64) / 255.0 for c in palette]
    rgb = np.clip(a[..., 0:1] * cols[0] + a[..., 1:2] * cols[1] + a[..., 2:3] * cols[2], 0, 1)
    out = np.concatenate([rgb, a[..., 3:4]], axis=-1)
    return Image.fromarray((out * 255).round().astype(np.uint8), "RGBA")


def preview(all_frames, path):
    rows = []
    for name, frames in all_frames:
        row = Image.new("RGBA", (NOTE * 4 * 3 + CONFIRM * 2 + HOLD_W * 2 + 80, CONFIRM), (30, 28, 44, 255))
        x = 10
        for d in range(4):
            row.alpha_composite(frames[ARROWS[d] + "0000"], (x, 36))
            x += NOTE
        for d in range(4):
            row.alpha_composite(painted(frames[COLOURS[d] + "0000"], PSYCH[d]), (x, 36))
            x += NOTE
        for d in range(4):
            row.alpha_composite(painted(frames["%s press0003" % DIRS[d]], PSYCH[d]), (x, 36))
            x += NOTE
        for d in (0, 3):
            row.alpha_composite(painted(frames["%s confirm0000" % DIRS[d]], PSYCH[d]), (x, 0))
            x += CONFIRM
        piece, end = frames["purple hold piece0000"], frames["purple hold end0000"]
        hold = Image.new("RGBA", (max(piece.width, end.width), 150 + end.height))
        hold.alpha_composite(piece.resize((piece.width, 150), Image.NEAREST), (0, 0))
        hold.alpha_composite(end, (0, 150))
        row.alpha_composite(painted(hold, PSYCH[0]), (x + 10, 4))
        rows.append(row)
    sheet = Image.new("RGBA", (rows[0].width, sum(r.height for r in rows)))
    y = 0
    for r in rows:
        sheet.paste(r, (0, y))
        y += r.height
    sheet.save(path)


def main():
    os.makedirs(OUT, exist_ok=True)
    made = []
    for name, look, hold in SKINS:
        made.append((name, skin_frames(look, hold)))
    made.append(("Pixel", pixel_frames()))
    for name, frames in made:
        stem = "NOTE_assets-" + file_key(name)
        sheet, rects = pack(frames)
        sheet.save(os.path.join(OUT, stem + ".png"), optimize=True)
        write_xml(os.path.join(OUT, stem + ".xml"), stem + ".png", rects)
        print("%-9s %4dx%-4d %d frames" % (name, sheet.width, sheet.height, len(rects)))
    with open(os.path.join(OUT, "list.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(n for n, _ in made) + "\n")
    if len(sys.argv) > 1:
        preview(made, sys.argv[1])


if __name__ == "__main__":
    main()
