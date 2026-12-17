"""Build romfs-patches-pc for Splatoon Raiders: the button prompts drawn as the keyboard keys and mouse buttons that press
each Switch button.

prompts = pc (runtime/input_map.c input_prompts_pick) shows the key or mouse button the keyboard bindings put on each
Switch button. runtime/romfs.c overlay_init loads this folder in place of romfs-patches; the game reads these files
once at boot, so the prompts change at the next start.

The icons are those of TotK Recomp's PC prompts (tools/button_icons.py, pc_icons: a key is a rounded square with its
label cut out in the game's own text font, a mouse button is a mouse with that button filled), coloured as SPR
draws its buttons: a light cap with dark letters and a darker lip under it. Nothing of the game is in the repository.

SPR draws its prompts from two sets of pictures, and both are redrawn:
- The pictogram font font/SpPictogram.bffnt of every Font/Font*.Nin_Ounce_NVN2.bfarc.zs, for prompts inside text.
  Its sheets are one BNTX (a 2D array texture, RGBA8 block-linear) stored bottom row first: glyph n sits in cell
  (n % 5, n // 5) counted from the bottom left, the picture upside down. U+E301 to U+E312 (GLYPHS) are the buttons
  (U+E300 is an empty glyph, CWDH width 0, which gives the order away). Each glyph keeps its CWDH widths, so the
  text around it does not move; the icon fills the box the game's own picture filled.
- The key guide textures of the layout archives (KEY_TEXTURES: KeyGuide_00 to _07, _15 and _16, CrossKey_00), in
  ASTC 4x4, 5x4 or 6x6 (sRGB), each copy redrawn in place: same format, size and tiling (astc_encode).
Prompts the game draws from other pictures (the sticks' tutorial images, the blank L/R/ZL/ZR caps under a text pane,
Home and Capture) keep the Switch icons. Names, glyph indices and formats are checked before anything is written:
another game version stops the tool. Decompressed files keep their sizes.

Input: the loose RomFS folder the game runs from (--romfs), optionally the install's dkb.ini (--binds: the first key
of each bind_ line, as tools/button_icons.py pc_binds reads it, over the keyboard defaults of runtime/input_map.c).
Output: <out>/<path> for each rewritten archive, <out>/manifest.tsv as runtime/romfs.c overlay_load reads it, and
<out>/binds.txt: the bindings drawn (binds_text). Run with .venv-py314 (compression.zstd) and fontTools.

Without arguments it draws for the game (runtime/romfs.c romfs_pc_prompts_follow, which starts it after a binding
changed and writes the install folder and the RomFS folder on its stdin, a line each): see follow.
"""
import argparse
import compression.zstd as zstd
import hashlib
import json
import os
import re
import shutil
import struct
import sys
from pathlib import Path

import button_icons as icons
import raiders_xbox_prompts as rx

FONT = rx.FONT
# The keyboard defaults of runtime/input_map.c DEFAULT_KEYS (the first key of each button), which tools/button_icons.py
# has as TotK's.
icons.PC_BINDS = dict(icons.PC_BINDS, B='space', X='lshift', Y='f', ZR='mouse_l')
# The letters on the keys come from the default font archive: the chunky face of the game's own button letters, then
# the main text font for anything it lacks.
TEXT_FONTS = ('scft/NinDev-Treasure_00.bfotf', 'scft/SpMain.bfotf')
# SPR's pictogram code point -> (glyph index in update 65536, TotK Recomp button-font code point whose pc_icons
# drawing it gets). The glyph indices were found by decoding the sheets; the code point names the Switch button.
GLYPHS = {
    0xE301: (1, 0xE040), 0xE302: (2, 0xE041), 0xE303: (3, 0xE042), 0xE304: (4, 0xE043),    # A B X Y
    0xE305: (5, 0xE04B), 0xE306: (6, 0xE04C),                                              # Plus, Minus
    0xE307: (7, 0xE044), 0xE308: (8, 0xE045), 0xE309: (9, 0xE046), 0xE30A: (10, 0xE047),  # L R ZL ZR
    0xE30B: (11, 0xE05E), 0xE30C: (12, 0xE05F),                                            # left, right stick
    0xE30D: (13, 0xE049), 0xE30E: (14, 0xE049),                                            # d-pad, d-pad with arrows
    0xE30F: (15, 0xE060), 0xE310: (16, 0xE061), 0xE311: (17, 0xE062), 0xE312: (18, 0xE063),  # up down left right
}
# TotK code point of a single button -> its name in tools/button_icons.py pc_binds.
BUTTONS = {0xE040: 'A', 0xE041: 'B', 0xE042: 'X', 0xE043: 'Y', 0xE044: 'L', 0xE045: 'R', 0xE046: 'ZL', 0xE047: 'ZR',
           0xE04B: 'PLUS', 0xE04C: 'MINUS', 0xE060: 'UP', 0xE061: 'DOWN', 0xE062: 'LEFT', 0xE063: 'RIGHT'}
# Key guide textures (name before the ^ suffix) -> (TotK code point, width, height, box the game's picture fills).
ROUND, WIDE_Z, WIDE = (45, 36, 147, 139), (14, 35, 186, 140), (33, 42, 167, 127)
KEY_TEXTURES = {
    'KeyGuide_00': (0xE040, 200, 180, ROUND), 'KeyGuide_01': (0xE041, 200, 180, ROUND),
    'KeyGuide_02': (0xE042, 200, 180, ROUND), 'KeyGuide_03': (0xE043, 200, 180, ROUND),
    'KeyGuide_04': (0xE046, 200, 180, WIDE_Z), 'KeyGuide_05': (0xE047, 200, 180, WIDE_Z),
    'KeyGuide_06': (0xE044, 200, 180, WIDE), 'KeyGuide_07': (0xE045, 200, 180, WIDE),
    'KeyGuide_15': (0xE04B, 200, 180, ROUND), 'KeyGuide_16': (0xE04C, 200, 180, ROUND),
    'CrossKey_00': (0xE049, 144, 152, (2, 2, 142, 148)),
}
# Pictogram glyph (TotK code point) -> the box its picture fills in the 201 x 201 cell, top down: the box of the game's
# own picture (50 to 151 for A), so the icon keeps its size and place next to the text.
CELL_BOXES = {0xE040: (50, 51, 151, 151), 0xE041: (50, 51, 151, 151), 0xE042: (50, 51, 151, 151),
              0xE043: (50, 51, 151, 151), 0xE04B: (50, 51, 151, 151), 0xE04C: (50, 51, 151, 151),
              0xE044: (23, 54, 179, 156), 0xE045: (23, 54, 179, 156), 0xE046: (17, 51, 188, 153),
              0xE047: (17, 51, 188, 153), 0xE05E: (42, 41, 161, 163), 0xE05F: (53, 41, 152, 166),
              0xE049: (42, 38, 161, 163), 0xE060: (50, 51, 151, 151), 0xE061: (50, 51, 151, 151),
              0xE062: (50, 51, 151, 151), 0xE063: (50, 51, 151, 151)}
# BNTX formats of the key guides -> ASTC block size (all sRGB).
ASTC_FORMATS = {0x2d06: (4, 4), 0x2e06: (5, 4), 0x3106: (6, 6)}
# The colours of SPR's button caps (sampled from the A button's picture): cap, letters, the lip under the cap.
FACE, INK, LIP = (235, 235, 224), (79, 90, 84), (182, 182, 170)
SUPERSAMPLE = 4


# ---- drawing --------------------------------------------------------------------------------------------------------

def coverage(draw, w, h, box):
    """A w x h coverage mask (0..255, rows top down) of draw's outline (font units, y up), fitted into box (x0, y0,
    x1, y1) and centred there, nonzero winding. After tools/button_icons.py rasterize, for a box that is not square."""
    rec = icons.RecordingPen(); draw(rec)
    bounds = icons.BoundsPen(None); rec.replay(bounds); x0, y0, x1, y1 = bounds.bounds
    bw, bh = box[2] - box[0], box[3] - box[1]
    scale = min(bw / (x1 - x0), bh / (y1 - y0))
    ox = box[0] + (bw - (x1 - x0) * scale) / 2 - x0 * scale
    oy = box[1] + (bh - (y1 - y0) * scale) / 2 + y1 * scale
    flat = icons.PolygonPen(); rec.replay(icons.TransformPen(flat, (scale, 0, 0, -scale, ox, oy)))
    edges = [(a, b) for poly in flat.polygons for a, b in zip(poly, poly[1:] + poly[:1]) if a[1] != b[1]]
    cover = [0] * (w * h)
    for row in range(h * SUPERSAMPLE):
        y = (row + 0.5) / SUPERSAMPLE
        crossings = sorted((a[0] + (y - a[1]) * (b[0] - a[0]) / (b[1] - a[1]), 1 if b[1] > a[1] else -1)
                           for a, b in edges if min(a[1], b[1]) <= y < max(a[1], b[1]))
        winding, start = 0, None
        for x, d in crossings:
            if winding == 0:
                start = x
            winding += d
            if winding == 0:
                for col in range(max(0, round(start * SUPERSAMPLE)), min(w * SUPERSAMPLE, round(x * SUPERSAMPLE))):
                    cover[(row // SUPERSAMPLE) * w + col // SUPERSAMPLE] += 1
    return [min(255, c * 255 // (SUPERSAMPLE * SUPERSAMPLE)) for c in cover]


def colour(mask, w, h, lip, mouse=False):
    """RGBA rows (bytes, straight alpha) of a mask drawn as an SPR button: the shape in the cap colour, its holes
    (the letters) in the letter colour, and the shape's outline repeated lip pixels lower in the lip colour behind it.
    The holes are the pixels outside the shape that the outside cannot reach. mouse: the other way round, so the
    pressed button (filled in the drawing) is dark and the others (holes) light, as on the game's lit buttons."""
    outside = [False] * (w * h)
    todo = [i for i in range(w * h) if (i < w or i >= w * (h - 1) or i % w in (0, w - 1)) and mask[i] < 128]
    for i in todo:
        outside[i] = True
    while todo:
        i = todo.pop()
        x, y = i % w, i // w
        for j in (i - 1 if x else -1, i + 1 if x < w - 1 else -1, i - w if y else -1, i + w if y < h - 1 else -1):
            if j >= 0 and not outside[j] and mask[j] < 128:
                outside[j] = True
                todo.append(j)
    # The filled shape: inside every pixel is opaque; at the outer edge the mask's own coverage is the alpha.
    alpha = [mask[i] if outside[i] else 255 for i in range(w * h)]
    out = bytearray(w * h * 4)
    for i in range(w * h):
        a = alpha[i]
        k = mask[i] / 255 if not outside[i] else 1.0                       # cap where covered, letter in the holes
        k = 1 - k if mouse else k
        top = [round(INK[c] + (FACE[c] - INK[c]) * k) for c in range(3)]
        under = alpha[i - lip * w] if i >= lip * w else 0                   # the lip: the shape moved down
        if a >= 255 or not under:
            out[4 * i:4 * i + 4] = bytes(top + [a])
            continue
        fa, ua = a / 255, under / 255                                       # cap over lip (straight alpha)
        oa = fa + ua * (1 - fa)
        rgb = [round((top[c] * fa + LIP[c] * ua * (1 - fa)) / oa) for c in range(3)]
        out[4 * i:4 * i + 4] = bytes(rgb + [round(oa * 255)])
    for i in range(w * h):                                                  # transparent pixels: cap colour, no fringe
        if not out[4 * i + 3]:
            out[4 * i:4 * i + 3] = bytes(INK if mouse else FACE)
    return bytes(out)


def picture(draw, w, h, box, mouse=False):
    """RGBA rows of draw as an SPR button in a w x h image, filling box with room for the lip under it (mouse:
    colour)."""
    lip = max(2, round((box[3] - box[1]) * 0.05))
    inner = (box[0], box[1], box[2], box[3] - lip)
    return colour(coverage(draw, w, h, inner), w, h, lip, mouse)


def drawing(glyphs, binds, totk, box):
    """draw(pen) of TotK code point totk in tools/button_icons.py pc_icons, with an advance that gives it the shape of
    box (glyphs: the key labels' Glyphs)."""
    advance = (icons.Y1 - icons.Y0) * (box[2] - box[0]) / (box[3] - box[1]) + 80
    draw = icons.pc_icons(glyphs, {cp: advance for cp in range(0xE040, 0xE070)}, binds)[totk][1]
    click = binds.get('RCLICK')
    if totk != 0xE05F or not click or click in icons.PC_MOUSE:
        return draw

    def mouse_and_click(pen):
        """SPR's plain right stick also stands for clicking it ("Press" next to it in the tutorial): the mouse, with the
        right stick click's key cut into its lower half (mouse_move's mouse, h high)."""
        draw(pen)
        h = icons.Y1 - icons.Y0 - 60
        label = icons.PC_LABELS.get(click, click.upper())
        cap = h * (0.22 if len(label) == 1 else 0.12)
        glyphs.hole(pen, label, advance / 2, icons.Y0 + 30 + h * 0.26, cap, h * 0.46)
    return mouse_and_click


def pictures(text_archive, binds):
    """(GLYPHS code point -> RGBA rows of its 201 x 201 sheet cell, top down; KEY_TEXTURES name -> RGBA rows), drawn
    with the key labels of the default font archive (decompressed) and the keys of binds."""
    members = rx.sarc_members(text_archive)
    glyphs = icons.text_glyphs([text_archive[slice(*members[name])] for name in TEXT_FONTS])
    def mouse(totk):   # the right stick, or a button bound to a mouse button
        return totk == 0xE05F or binds.get(BUTTONS.get(totk)) in icons.PC_MOUSE

    cells = {code: picture(drawing(glyphs, binds, totk, CELL_BOXES[totk]), 201, 201, CELL_BOXES[totk], mouse(totk))
             for code, (_, totk) in GLYPHS.items()}
    textures = {name: picture(drawing(glyphs, binds, totk, box), w, h, box, mouse(totk))
                for name, (totk, w, h, box) in KEY_TEXTURES.items()}
    return cells, textures


# ---- ASTC -----------------------------------------------------------------------------------------------------------
# A small LDR encoder, enough for flat icons: every block is one partition with RGBA endpoints at 8 bits (colour
# endpoint mode 12) and a 4 x 4 grid of 2-bit weights, which fits every block size here (17 + 64 + 32 bits of 128); a
# block of one colour is a void-extent block. Arm's ASTC specification, sections "Block mode", "Color endpoint
# mode", "Weight infill" and "Void-extent blocks".
BLOCK_MODE = 0x42           # 4 x 4 weights (B = 0, A = 2), range 0..3 (R = 100), one plane, low precision
WEIGHTS = (0, 21, 43, 64)   # the four weights, unquantised


def infill(bw, bh):
    """For each texel of a bw x bh block, [(grid index, factor of 16)] of the 4 x 4 weight grid, as the decoder
    interpolates it."""
    ds, dt = (1024 + bw // 2) // (bw - 1), (1024 + bh // 2) // (bh - 1)
    out = []
    for t in range(bh):
        for s in range(bw):
            gs, gt = (ds * s * 3 + 32) >> 6, (dt * t * 3 + 32) >> 6
            js, fs, jt, ft = gs >> 4, gs & 15, gt >> 4, gt & 15
            w11 = (fs * ft + 8) >> 4
            v = js + jt * 4
            parts = [(v, 16 - fs - ft + w11), (v + 1, fs - w11), (v + 4, ft - w11), (v + 5, w11)]
            out.append([(g, f) for g, f in parts if f])
    return out


def astc_block(texels, grid):
    """16 bytes: one ASTC block of texels (RGBA tuples, row by row); grid: infill() of its block size."""
    if all(t == texels[0] for t in texels):                                  # void extent, extents unused
        bits = 0x1FC | 3 << 10 | ((1 << 52) - 1) << 12
        for c, v in enumerate(texels[0]):
            bits |= (v * 257) << (64 + 16 * c)
        return bits.to_bytes(16, 'little')
    n = len(texels)
    mean = [sum(t[c] for t in texels) / n for c in range(4)]
    axis = [max(t[c] for t in texels) - min(t[c] for t in texels) + 1e-3 for c in range(4)]
    for _ in range(8):                                                       # principal axis by power iteration
        nxt = [0.0] * 4
        for t in texels:
            d = [t[c] - mean[c] for c in range(4)]
            k = sum(d[c] * axis[c] for c in range(4))
            for c in range(4):
                nxt[c] += k * d[c]
        size = sum(v * v for v in nxt) ** 0.5
        if size < 1e-9:
            break
        axis = [v / size for v in nxt]
    proj = [sum((t[c] - mean[c]) * axis[c] for c in range(4)) for t in texels]
    e0, e1 = list(texels[proj.index(min(proj))]), list(texels[proj.index(max(proj))])
    if sum(e1[:3]) < sum(e0[:3]):                                            # the decoder's blue contraction otherwise
        e0, e1 = e1, e0
    span = [e1[c] - e0[c] for c in range(4)]
    length = sum(v * v for v in span) or 1
    ideal = [min(1.0, max(0.0, sum((t[c] - e0[c]) * span[c] for c in range(4)) / length)) for t in texels]
    total, weight = [0.0] * 16, [0.0] * 16                                   # grid weights from the texels they reach
    for texel, parts in zip(ideal, grid):
        for g, f in parts:
            total[g] += texel * f
            weight[g] += f
    q = [min(range(4), key=lambda k: abs(WEIGHTS[k] / 64 - (total[g] / weight[g] if weight[g] else 0)))
         for g in range(16)]
    bits = BLOCK_MODE | 12 << 13                                             # one partition, endpoint mode 12
    for k, v in enumerate((e0[0], e1[0], e0[1], e1[1], e0[2], e1[2], e0[3], e1[3])):
        bits |= v << (17 + 8 * k)
    for g, v in enumerate(q):                                                # weights from the top bit down
        for b in range(2):
            if v >> b & 1:
                bits |= 1 << (127 - (2 * g + b))
    return bits.to_bytes(16, 'little')


def astc_encode(rgba, w, h, block, tiling, size):
    """The block-linear ASTC image (size bytes) of w x h RGBA rows, block (bw, bh), tiling the BRTI's block height
    (log2 GOBs). Texels past the edge repeat the last row and column."""
    bw, bh = block
    cols, rows = (w + bw - 1) // bw, (h + bh - 1) // bh
    row_bytes, gobs = cols * 16, 1 << tiling
    out, grid = bytearray(size), infill(bw, bh)
    for by in range(rows):
        for bx in range(cols):
            texels = []
            for y in range(by * bh, by * bh + bh):
                for x in range(bx * bw, bx * bw + bw):
                    i = 4 * (min(y, h - 1) * w + min(x, w - 1))
                    texels.append(tuple(rgba[i:i + 4]))
            xb = bx * 16
            at = ((by // (8 * gobs)) * ((row_bytes + 63) // 64) * 512 * gobs + (xb // 64) * 512 * gobs +
                  ((by % (8 * gobs)) // 8) * 512 + rx.gob_offset(xb, by))
            assert at + 16 <= size, 'block past the image'
            out[at:at + 16] = astc_block(texels, grid)
    return bytes(out)


# ---- the files ------------------------------------------------------------------------------------------------------

def redraw_font(archive, cells):
    """The decompressed font archive with every GLYPHS picture redrawn (cells: pictures()). The CMAP and the CWDH
    widths stay. Changed in place."""
    data = archive
    lo, hi = rx.sarc_members(data)[FONT]
    at = rx.cmap_entries(data, lo, hi)
    glyphs = {code: struct.unpack_from('<H', data, at[code])[0] for code in GLYPHS if code in at}
    expected = {code: index for code, (index, _) in GLYPHS.items()}
    assert glyphs == expected, f'{FONT}: button glyphs {glyphs}, expected {expected} (another game version?)'
    found = rx.sections(data, lo, hi)
    tglp = found[b'TGLP'][0]
    cell_w, cell_h, sheets = data[tglp + 8], data[tglp + 9], data[tglp + 10]
    fmt, cols, rows, width, height, bntx_at = struct.unpack_from('<HHHHHI', data, tglp + 0x12)
    assert fmt == 14 and (cell_w, cell_h, cols, rows, width, height) == (200, 200, 5, 5, 1024, 1024), \
        (fmt, cell_w, cell_h, cols, rows, width, height)
    for cwdh in found[b'CWDH']:                                              # U+E300: the empty glyph, width 0
        first = struct.unpack_from('<H', data, cwdh + 8)[0]
        if first == 0:
            assert data[cwdh + 0x11] == 0, 'glyph 0 is not empty: the sheet order is not the one this tool knows'
    bntx = lo + bntx_at
    count, table = struct.unpack_from('<IQ', data, bntx + 0x24)
    info = bntx + struct.unpack_from('<Q', data, bntx + table)[0]
    w, h, depth, layers, th = struct.unpack_from('<5I', data, info + 0x24)
    assert count == 1 and (w, h, depth, layers) == (width, height, 1, sheets)
    image_size = struct.unpack_from('<I', data, info + 0x50)[0]
    pixels = bntx + struct.unpack_from('<Q', data, bntx + struct.unpack_from('<Q', data, info + 0x70)[0])[0]
    layer, row_bytes, gobs = image_size // layers, width * 4, 1 << th

    def offset(x, y):
        xb = x * 4
        return ((y // (8 * gobs)) * (row_bytes // 64) * 512 * gobs + (xb // 64) * 512 * gobs +
                ((y % (8 * gobs)) // 8) * 512 + rx.gob_offset(xb, y))

    stride = cell_w + 1
    for code, (index, totk) in GLYPHS.items():
        sheet, cell = divmod(index, cols * rows)
        x0, y0 = cell % cols * stride, cell // cols * stride                # counted from the bottom of the sheet
        rgba = cells[code]
        base = pixels + sheet * layer
        for dy in range(stride):
            y = height - 1 - (y0 + dy)                                      # the sheet is stored bottom row first
            if y < 0:
                continue
            for dx in range(stride):
                if x0 + dx >= width:
                    continue
                p = base + offset(x0 + dx, y)
                data[p:p + 4] = rgba[4 * (dy * stride + dx):4 * (dy * stride + dx) + 4]
    return bytes(data)


ENCODED = {}   # (name, format, tiling, size) -> the encoded image, for redraw_key_textures


def redraw_key_textures(archive, art):
    """The decompressed layout archive with every KEY_TEXTURES picture redrawn (art: pictures()); returns (archive,
    the texture names redrawn). Changed in place."""
    data, changed = archive, []
    for member, (lo, hi) in rx.sarc_members(data).items():
        if not member.endswith('.bntx'):
            continue
        count, table = struct.unpack_from('<IQ', data, lo + 0x24)
        for k in range(count):
            info = lo + struct.unpack_from('<Q', data, lo + table + 8 * k)[0]
            at = lo + struct.unpack_from('<Q', data, info + 0x60)[0]
            full = bytes(data[at + 2:at + 2 + struct.unpack_from('<H', data, at)[0]]).decode()
            name = full.split('^')[0]
            if name not in KEY_TEXTURES:
                continue
            totk, w, h, box = KEY_TEXTURES[name]
            mips, fmt = struct.unpack_from('<H', data, info + 0x16)[0], struct.unpack_from('<I', data, info + 0x1c)[0]
            tw, th_, depth, layers, tiling = struct.unpack_from('<5I', data, info + 0x24)
            assert fmt in ASTC_FORMATS and (tw, th_, depth, layers, mips) == (w, h, 1, 1, 1), \
                f'{member}: {full}: format {fmt:#x}, {tw}x{th_}x{depth}, {layers} layers, {mips} mips'
            size = struct.unpack_from('<I', data, info + 0x50)[0]
            start = lo + struct.unpack_from('<Q', data, lo + struct.unpack_from('<Q', data, info + 0x70)[0])[0]
            key = (name, fmt, tiling, size)
            if key not in ENCODED:   # the same picture sits in many archives
                ENCODED[key] = astc_encode(art[name], w, h, ASTC_FORMATS[fmt], tiling, size)
            data[start:start + size] = ENCODED[key]
            changed.append(full)
    return data, changed


def binds_text(ini_text):
    """The bind_ settings of an ini text as runtime/romfs.c pc_binds_text writes those in effect: "BIND_<button>=<value>"
    lines sorted by name, the last nonempty value of each (quotes removed, as cfg.c and button_icons.pc_binds read it).
    The game compares it with <folder>/binds.txt to see whether the prompts show the bindings in use."""
    values = {}
    for line in (ini_text or '').lstrip('\ufeff').split('\n'):
        m = re.match(r'^\s*(?:totk_)?bind_(\w+)\s*=(.*)$', line, re.IGNORECASE)
        if not m:
            continue
        value = m.group(2).strip()
        if len(value) >= 2 and value[0] == value[-1] == '"':
            value = value[1:-1]
        if value:
            values[m.group(1).upper()] = value
    return ''.join(f'BIND_{k}={values[k]}\n' for k in sorted(values))


CHUNK = 1 << 20


def read(path):
    """(SHA-256 of the file, its archive decompressed into a bytearray), streamed: the largest layout archive is
    over 300 MiB decompressed, and one copy of it is all the memory this takes."""
    digest, d = hashlib.sha256(), zstd.ZstdDecompressor()
    with open(path, 'rb') as f:
        head = f.read(CHUNK)
        info = zstd.get_frame_info(head)
        assert not info.dictionary_id and info.decompressed_size, f'{path}: not a plain zstd frame with its size'
        data, at = bytearray(info.decompressed_size), 0
        while head:
            digest.update(head)
            while True:   # at most CHUNK out at a time
                piece = d.decompress(head, max_length=CHUNK)
                head = b''
                data[at:at + len(piece)] = piece
                at += len(piece)
                if d.eof or d.needs_input:
                    break
            head = f.read(CHUNK)
    assert at == len(data) and d.eof, f'{path}: decompressed to {at} bytes, its header says {len(data)}'
    return digest.hexdigest(), data


def draw(romfs, out, ini_text, level=12):
    """Writes the prompts folder out for the bind_ lines of ini_text (None: the defaults); returns the summary."""

    ENCODED.clear()   # drawn for other bindings
    _, text = read(romfs / 'Font/Font.Nin_Ounce_NVN2.bfarc.zs')
    binds = icons.pc_binds(ini_text)
    cells, textures_art = pictures(text, binds)

    # Each archive is written as soon as it is redrawn, so only one is in memory: the game may be running meanwhile.
    lines = []

    def write(path, original, contents):   # streamed too: compressed a slice at a time
        target, digest, size = out / path, hashlib.sha256(), 0
        target.parent.mkdir(parents=True, exist_ok=True)
        c, view = zstd.ZstdCompressor(level=level), memoryview(contents)
        c.set_pledged_input_size(len(contents))   # the size goes into the frame header, as the game's files have it
        with open(target, 'wb') as f:
            for at in range(0, len(contents) + 1, CHUNK):
                last = at + CHUNK > len(contents)
                piece = c.compress(view[at:at + CHUNK], c.FLUSH_FRAME if last else c.CONTINUE)
                f.write(piece)
                digest.update(piece)
                size += len(piece)
                if last:
                    break
        view.release()
        lines.append('\t'.join([path, str(size), digest.hexdigest(), original]))

    fonts = sorted(p.relative_to(romfs).as_posix() for p in (romfs / 'Font').glob('*.bfarc.zs')
                   if re.fullmatch(r'Font(_\w+)?\.Nin_Ounce_NVN2\.bfarc\.zs', p.name))
    assert fonts, f'no Font/Font*.Nin_Ounce_NVN2.bfarc.zs in {romfs}'
    for path in fonts:
        original, archive = read(romfs / path)
        write(path, original, redraw_font(archive, cells))

    textures = {}
    needles = [name.encode() for name in KEY_TEXTURES]
    for p in sorted(romfs.rglob('*.blarc.zs')):
        path = p.relative_to(romfs).as_posix()
        original, archive = read(p)
        if not any(n in archive for n in needles):
            del archive
            continue
        patched, changed = redraw_key_textures(archive, textures_art)
        if changed:
            write(path, original, patched)
            textures[path] = changed
        del archive, patched   # before the next one is read
    found = {name.split('^')[0] for names in textures.values() for name in names}
    assert found == set(KEY_TEXTURES), f'key guide pictures found: {sorted(found)}'

    (out / 'binds.txt').write_text(binds_text(ini_text), encoding='utf-8', newline='\n')
    (out / 'manifest.tsv').write_text('# path\tsize\tsha256\toriginal_sha256 (tools/raiders_pc_prompts.py)\n'
                                      + ''.join(line + '\n' for line in lines), encoding='utf-8', newline='\n')
    return dict(status='pass', fonts=fonts, glyphs=len(GLYPHS), layouts=len(textures),
                textures=sum(len(v) for v in textures.values()))


def try_lock(path):
    """The open lock file once this process holds it, None while another one does. The OS frees it at exit."""
    f = open(path, 'a+b')
    try:
        if os.name == 'nt':
            import msvcrt
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        f.close()
        return None
    return f


def follow(install, romfs):
    """Draws the prompts for the game after a binding changed, for its next start. The game writes the bindings in use
    to romfs-patches-pc-binds.txt (binds_text lines); this draws them into romfs-patches-pc-next.tmp, which becomes
    romfs-patches-pc-next, and draws again when the file changed meanwhile. runtime/romfs.c overlay_init moves
    romfs-patches-pc-next in place of romfs-patches-pc at the next start. One at a time: a second one ends at once
    ("busy"), and the first reads the file again before it ends. At low priority, as the game is running."""
    if hasattr(os, 'nice'):
        os.nice(10)
    lock = try_lock(install / 'romfs-patches-pc.lock')
    if lock is None:
        return dict(status='busy')
    wanted, tmp = install / 'romfs-patches-pc-binds.txt', install / 'romfs-patches-pc-next.tmp'
    nxt, old = install / 'romfs-patches-pc-next', install / 'romfs-patches-pc-next.old'
    while True:
        text = wanted.read_text(encoding='utf-8') if wanted.is_file() else ''
        shutil.rmtree(tmp, ignore_errors=True)
        result = draw(romfs, tmp, text, level=3)   # quicker, and the size does not matter
        # The game takes romfs-patches-pc-next whole or not at all: the old one is renamed away before the new one
        # takes its name, so no start sees a folder half deleted.
        shutil.rmtree(old, ignore_errors=True)
        if nxt.exists():
            os.rename(nxt, old)
        os.rename(tmp, nxt)
        shutil.rmtree(old, ignore_errors=True)
        if (wanted.read_text(encoding='utf-8') if wanted.is_file() else '') == text:
            return result


def main():
    if len(sys.argv) == 1:   # started by the game: the install and RomFS folders on stdin
        install = Path(sys.stdin.readline().strip())
        romfs = sys.stdin.readline().strip()
        result = follow(install, install / romfs if romfs else install / 'romfs')
        try:
            print(json.dumps(result), flush=True)
        except OSError:   # the game ended meanwhile
            pass
        return
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--romfs', type=Path, required=True, help='the loose RomFS folder the game runs from')
    ap.add_argument('--out', type=Path, required=True, help='the romfs-patches-pc folder to write')
    ap.add_argument('--binds', type=Path, help="the install's dkb.ini: its bind_ lines choose the keys drawn")
    ap.add_argument('--level', type=int, default=12, help='zstd level of the rewritten archives (default 12)')
    args = ap.parse_args()
    ini_text = args.binds.read_text(encoding='utf-8', errors='replace') if args.binds else None
    print(json.dumps(draw(args.romfs, args.out, ini_text, args.level)))


if __name__ == '__main__':
    main()
