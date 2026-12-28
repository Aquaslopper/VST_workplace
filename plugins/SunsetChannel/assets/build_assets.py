#!/usr/bin/env python3
"""Build the runtime UI assets for Sunset Channel 84 from AI-generated art.

Inputs  (same folder): tv_chassis.png, sunset_backdrop.png, knob_face.png
Outputs:               tv_sprite.png       TV chassis, background removed (RGBA)
                       screen_pixel.png    backdrop composited into the glass (RGBA)
                       knob_face_128.png   knob face sprite with alpha (RGBA)
                       _preview.png        local mock of the editor layout (not shipped)

Needs: pillow + numpy  (pip install pillow numpy)
"""
from PIL import Image, ImageDraw, ImageFilter
import numpy as np

BG_SENTINEL = (255, 0, 254)

def remove_bg(path, corners, thresh):
    im = Image.open(path).convert('RGB')
    for xy in corners:
        ImageDraw.floodfill(im, xy, BG_SENTINEL, thresh=thresh)
    a = np.asarray(im).astype(np.int16)
    bg = (np.abs(a - np.array(BG_SENTINEL, dtype=np.int16)).sum(axis=2) < 10)
    alpha = np.where(bg, 0, 255).astype(np.uint8)
    rgba = np.dstack([np.asarray(im).astype(np.uint8), alpha])
    return Image.fromarray(rgba, 'RGBA')

def largest_dark_rect(im, box, lum_max, min_area):
    """bbox of the largest connected dark region inside box (seed-grown, numpy)."""
    a = np.asarray(im.convert('RGB')).astype(int)
    x0, y0, x1, y1 = box
    lum = a[y0:y1, x0:x1].mean(axis=2)
    mask = lum < lum_max
    ys, xs = np.where(mask)
    if len(xs) * 4 < min_area:  # generous seed sanity
        raise SystemExit('dark region too small')
    # largest component via seed growth (grid flood, iterative dilation from seeds)
    comp = np.zeros_like(mask)
    seed = np.zeros_like(mask)
    # seed: the densest dark row band centre
    cy = int(np.median(ys)); cx = int(np.median(xs))
    seed[cy, cx] = True
    prev = 0
    while True:
        comp = mask & (seed | np.roll(seed, 1, 0) | np.roll(seed, -1, 0)
                        | np.roll(seed, 1, 1) | np.roll(seed, -1, 1))
        n = comp.sum()
        if n == prev:
            break
        prev = n
        seed = comp
    ys, xs = np.where(comp)
    return (x0 + int(xs.min()), y0 + int(ys.min()), x0 + int(xs.max()) + 1, y0 + int(ys.max()) + 1)

# --- 1. TV chassis -----------------------------------------------------------
tv = remove_bg('tv_chassis.png', [(0, 0), (2047, 0), (0, 2047), (2047, 2047)], 20)
bbox = tv.getbbox()
tv = tv.crop(bbox)
tv.save('tv_sprite.png')
print('tv_sprite', tv.size, 'bbox', bbox)

TW, TH = tv.size
# Glass rect measured from the chassis probe (photo coords -> sprite coords)
GLASS = (413 - bbox[0], 584 - bbox[1], 1350 - bbox[0], 1401 - bbox[1])
print('glass in sprite:', GLASS)

# Control-panel LCD: largest dark blob in the right panel column, upper half
panel_x0 = int(TW * 0.72)
lcd = largest_dark_rect(tv, (panel_x0, 0, TW, TH // 2), lum_max=95, min_area=4000)
print('lcd in sprite:', lcd)

# --- 2. Screen content -------------------------------------------------------
backdrop = Image.open('sunset_backdrop.png').convert('RGB')
gw, gh = GLASS[2] - GLASS[0], GLASS[3] - GLASS[1]
scale = max(gw / backdrop.width, gh / backdrop.height)
bw, bh = int(backdrop.width * scale + 0.5), int(backdrop.height * scale + 0.5)
backdrop = backdrop.resize((bw, bh), Image.LANCZOS)
# keep the top (title card), crop the excess from the bottom (open sea)
bx = (bw - gw) // 2
screen = backdrop.crop((bx, 0, bx + gw, gh))

mask = Image.new('L', (gw, gh), 0)
ImageDraw.Draw(mask).rounded_rectangle((0, 0, gw - 1, gh - 1), radius=int(gw * 0.055), fill=255)
mask = mask.filter(ImageFilter.GaussianBlur(1.2))
screen = screen.convert('RGBA')
screen.putalpha(mask)
screen.save('screen_pixel.png')
print('screen_pixel', screen.size)

# --- 3. Knob sprite ----------------------------------------------------------
knob = remove_bg('knob_face.png', [(0, 0), (2047, 0), (0, 2047), (2047, 2047)], 40)
kb = knob.getbbox()
side = max(kb[2] - kb[0], kb[3] - kb[1])
cx, cy = (kb[0] + kb[2]) // 2, (kb[1] + kb[3]) // 2
pad = int(side * 0.02)
knob = knob.crop((cx - side // 2 - pad, cy - side // 2 - pad, cx + side // 2 + pad, cy + side // 2 + pad))
knob = knob.resize((128, 128), Image.LANCZOS)
knob.save('knob_face_128.png')
print('knob_face_128 ok, crop side', side)

# --- 4. Editor layout preview (mock only) -----------------------------------
# Editor 1520x1000; TV sprite (1566x1102) drawn 800px tall at (14,56).
EDITOR_W, EDITOR_H = 1520, 1000
TV_H = 800
tv_s = TV_H / TH
tv_w = int(TW * tv_s)
ox, oy = 14, 56
ed = Image.new('RGB', (EDITOR_W, EDITOR_H), (24, 24, 26))
tv_big = tv.resize((tv_w, TV_H), Image.LANCZOS)
ed.paste(tv_big, (ox, oy), tv_big)
sc = screen.resize((int(gw * tv_s), int(gh * tv_s)), Image.LANCZOS)
gx = ox + int(GLASS[0] * tv_s); gy = oy + int(GLASS[1] * tv_s)
ed.paste(sc, (gx, gy), sc)

d = ImageDraw.Draw(ed)
# dark control plates over the chassis
d.rounded_rectangle((ox + 1218 * tv_s, oy + 200, ox + 1552 * tv_s, oy + 940), radius=10, fill=(34, 33, 36))
d.rounded_rectangle((gx + 8, gy + gh - 130, gx + gw - 8, gy + gh - 8), radius=8, fill=(34, 33, 36))
def knob_mock(x, y, dia, angle_deg):
    r = dia // 2
    d.ellipse((x - r, y - r, x + r, y + r), fill=(238, 227, 199), outline=(120, 105, 80), width=2)
    import math
    a = math.radians(angle_deg)
    d.line((x, y, x + (r - 8) * math.sin(a), y - (r - 8) * math.cos(a)), fill=(90, 70, 50), width=4)

# TV panel knob columns (FM | FILTER)
for i, (lab, ang) in enumerate([('RATIO', -60), ('CUTOFF', 20), ('AMT', 10), ('RESO', 0), ('DECAY', 45), ('ENV', -30), ('DETUNE', 0)]):
    col, row = i % 2, i // 2
    x = ox + int((1250 + col * 150) * tv_s)
    y = oy + int((330 + row * 150) * tv_s)
    knob_mock(x, y, 62, ang)
# cabinet-front envelope plate + keyboard
for i, ang in enumerate([-40, 30, 0, 70]):
    knob_mock(300 + i * 120, gy + gh - 40, 70, ang)
d.rounded_rectangle((gx + 8, gy + gh - 118, gx + gw - 8, gy + gh - 8), radius=8, fill=(34, 33, 36))
for i in range(15):
    d.rectangle((gx + 14 + i * 44, gy + gh - 114, gx + 54 + i * 44, gy + gh - 12), fill=(250, 248, 240), outline=(60, 55, 50))
# remote panel
rx = ox + tv_w + 16
d.rounded_rectangle((rx, 56, EDITOR_W - 14, 940), radius=14, fill=(34, 33, 36), outline=(70, 68, 64), width=2)
for r in range(3):
    for c in range(2):
        d.rounded_rectangle((rx + 20 + c * 150, 90 + r * 74, rx + 158 + c * 150, 146 + r * 74), radius=10,
                            fill=(48, 47, 50), outline=(80, 78, 74), width=2)
        d.ellipse((rx + 30 + c * 150, 108 + r * 74, rx + 46 + c * 150, 124 + r * 74), fill=(255, 120, 90))
for i, ang in enumerate([-30, 40, 0]):
    knob_mock(rx + 70 + i * 110, 420, 66, ang)
knob_mock(rx + 80, 560, 66, 10); knob_mock(rx + 220, 560, 66, 0)
# LCD mock over detected rect
d.rounded_rectangle((ox + lcd[0] * tv_s, oy + lcd[1] * tv_s, ox + lcd[2] * tv_s, oy + lcd[3] * tv_s),
                    radius=6, fill=(20, 26, 20))
ed.save('_preview.png')
print('preview: glass at editor', (gx, gy, gx + sc.width, gy + sc.height), 'lcd at',
      (ox + int(lcd[0] * tv_s), oy + int(lcd[1] * tv_s), ox + int(lcd[2] * tv_s), oy + int(lcd[3] * tv_s)),
      'tv w', tv_w, 'remote x', rx)
