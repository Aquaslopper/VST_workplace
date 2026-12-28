#!/usr/bin/env python3
"""Build the runtime UI assets for Sunset Channel 84 from AI-generated art.

Inputs  (same folder): tv_chassis.png, knob_face.png, backdrop_[0..5]_*.png
Outputs:               tv_sprite.png       TV chassis, background removed (RGBA)
                       screen_[0..5].png   6 channel backdrops composited into the glass (RGBA)
                       knob_face_128.png   knob face sprite with alpha (RGBA)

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
    if len(xs) * 4 < min_area:
        raise SystemExit('dark region too small')
    comp = np.zeros_like(mask)
    seed = np.zeros_like(mask)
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

# --- 1. TV chassis ---
tv = remove_bg('tv_chassis.png', [(0, 0), (2047, 0), (0, 2047), (2047, 2047)], 20)
bbox = tv.getbbox()
tv = tv.crop(bbox)
tv.save('tv_sprite.png')
print('tv_sprite', tv.size, 'bbox', bbox)

TW, TH = tv.size
GLASS = (413 - bbox[0], 584 - bbox[1], 1350 - bbox[0], 1401 - bbox[1])
gw, gh = GLASS[2] - GLASS[0], GLASS[3] - GLASS[1]

# --- 2. Screen contents (6 channels) ---
mask = Image.new('L', (gw, gh), 0)
ImageDraw.Draw(mask).rounded_rectangle((0, 0, gw - 1, gh - 1), radius=int(gw * 0.055), fill=255)
mask = mask.filter(ImageFilter.GaussianBlur(1.2))

suffixes = ['fmkeys', 'fmbass', 'brasssaw', 'chipsquare', 'glasstri', 'sinelead']
for i, suffix in enumerate(suffixes):
    in_path = f'backdrop_{i}_{suffix}.png'
    out_path = f'screen_{i}.png'
    backdrop = Image.open(in_path).convert('RGB')
    scale = max(gw / backdrop.width, gh / backdrop.height)
    bw, bh = int(backdrop.width * scale + 0.5), int(backdrop.height * scale + 0.5)
    backdrop = backdrop.resize((bw, bh), Image.LANCZOS)
    bx = (bw - gw) // 2
    screen = backdrop.crop((bx, 0, bx + gw, gh))
    screen = screen.convert('RGBA')
    screen.putalpha(mask)
    screen.save(out_path, optimize=True)
    print('screen', i, out_path, screen.size)

# --- 3. Knob sprite ---
knob = remove_bg('knob_face.png', [(0, 0), (2047, 0), (0, 2047), (2047, 2047)], 40)
kb = knob.getbbox()
side = max(kb[2] - kb[0], kb[3] - kb[1])
cx, cy = (kb[0] + kb[2]) // 2, (kb[1] + kb[3]) // 2
pad = int(side * 0.02)
knob = knob.crop((cx - side // 2 - pad, cy - side // 2 - pad, cx + side // 2 + pad, cy + side // 2 + pad))
knob = knob.resize((128, 128), Image.LANCZOS)
knob.save('knob_face_128.png')
print('knob_face_128 ok, crop side', side)
