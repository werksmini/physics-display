"""Renders the field watch's artwork into src/assets.h: the dial (day and lume views), the
31 date-wheel windows, and the three hands as sprites. Everything is drawn 4x oversize and
shrunk, so edges are smooth. Needs numpy, scipy, Pillow.
    python3 tools/gen_assets.py          (also writes tools/preview_*.png)
"""
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy.ndimage import gaussian_filter, shift as ndshift

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "src", "assets.h")
FONTS = "/usr/share/fonts/truetype/google-fonts/ofl"
NUM_FONT = f"{FONTS}/archivoblack/ArchivoBlack-Regular.ttf"
TXT_FONT = f"{FONTS}/firasans/FiraSans-Bold.ttf" if os.path.exists(f"{FONTS}/firasans/FiraSans-Bold.ttf") else NUM_FONT
DATE_FONT = TXT_FONT

D = 368                 # dial image size (final px); the dial fills the screen's width
SS = 4                  # supersampling
C = D / 2
R_DIAL = 178            # dial's visible radius; black ring beyond it
R_NUM = 121             # where the numerals sit
rng = np.random.default_rng(3)

LUME = np.array([226, 228, 206]) / 255      # aged cream lume paint
GLOW = np.array([120, 255, 150]) / 255      # what it looks like in the dark
STEEL = 0.82


def canvas():
    return Image.new("L", (D * SS, D * SS), 0)


def down(img):
    a = np.asarray(img, dtype=np.float32) / 255
    return a.reshape(D, SS, D, SS).mean(axis=(1, 3))


def polar(r, deg):
    a = np.radians(deg)
    return C + r * np.sin(a), C - r * np.cos(a)


def text_mask(txt, font_path, size, cx, cy, track=0):
    im = canvas()
    dr = ImageDraw.Draw(im)
    f = ImageFont.truetype(font_path, int(size * SS))
    widths = [f.getbbox(ch)[2] - f.getbbox(ch)[0] for ch in txt]
    total = sum(widths) + track * SS * (len(txt) - 1)
    bb = f.getbbox(txt)
    x = cx * SS - total / 2
    ytop = cy * SS - (bb[3] + bb[1]) / 2
    for ch, w in zip(txt, widths):
        dr.text((x - f.getbbox(ch)[0], ytop), ch, font=f, fill=255)
        x += w + track * SS
    return down(im)


# ------------------------------------------------------------------ dial geometry
yy, xx = np.mgrid[0:D, 0:D] + 0.5
rr = np.hypot(xx - C, yy - C)
ang = np.degrees(np.arctan2(xx - C, -(yy - C))) % 360
dial_mask = np.clip(R_DIAL - rr + 0.5, 0, 1)

# lume paint: numerals, the 12 triangle, batons at 6 and 9
lume = np.zeros((D, D), np.float32)
for n in [1, 2, 4, 5, 7, 8, 10, 11]:
    x, y = polar(R_NUM - (6 if n in (10, 11, 1, 2) else 0) * 0, n * 30)
    size = 62 if n < 10 else 56
    track = -3 if n >= 10 else 0
    lume = np.maximum(lume, text_mask(str(n), NUM_FONT, size, x, y, track))
im = canvas(); dr = ImageDraw.Draw(im)
tx, ty = polar(R_NUM + 4, 0)
s = 25
dr.polygon([((tx - s) * SS, (ty - s * 0.75) * SS), ((tx + s) * SS, (ty - s * 0.75) * SS), (tx * SS, (ty + s * 0.95) * SS)], fill=255)
bx, by = polar(R_NUM, 180)
dr.rounded_rectangle([(bx - 9) * SS, (by - 30) * SS, (bx + 9) * SS, (by + 30) * SS], radius=3 * SS, fill=255)
bx, by = polar(R_NUM, 270)
dr.rounded_rectangle([(bx - 30) * SS, (by - 9) * SS, (bx + 30) * SS, (by + 9) * SS], radius=3 * SS, fill=255)
lume = np.maximum(lume, down(im))

# printed white: the minute track and two lines of small text
im = canvas(); dr = ImageDraw.Draw(im)
for m in range(60):
    if m % 5 == 0:
        continue
    a = np.radians(m * 6)
    for r0, r1, w in [(R_DIAL - 13, R_DIAL - 4, 1.6)]:
        p0 = (C + r0 * np.sin(a), C - r0 * np.cos(a)); p1 = (C + r1 * np.sin(a), C - r1 * np.cos(a))
        dr.line([(p0[0] * SS, p0[1] * SS), (p1[0] * SS, p1[1] * SS)], fill=255, width=int(w * SS))
for m in range(0, 60, 5):
    a = np.radians(m * 6)
    r0, r1 = R_DIAL - 15, R_DIAL - 3
    p0 = (C + r0 * np.sin(a), C - r0 * np.cos(a)); p1 = (C + r1 * np.sin(a), C - r1 * np.cos(a))
    dr.line([(p0[0] * SS, p0[1] * SS), (p1[0] * SS, p1[1] * SS)], fill=255, width=int(3.2 * SS))
dr.ellipse([(C - (R_DIAL - 3)) * SS, (C - (R_DIAL - 3)) * SS, (C + R_DIAL - 3) * SS, (C + R_DIAL - 3) * SS], outline=255, width=int(1.2 * SS))
printed = down(im)
printed = np.maximum(printed, text_mask("WATER RESIST", TXT_FONT, 10.5, C, C + 48, track=1.2))
printed = np.maximum(printed, text_mask("20 BAR", TXT_FONT, 10.5, C, C + 62, track=1.2))
printed = np.maximum(printed, text_mask("FIELD", TXT_FONT, 13, C, C - 56, track=3))

# date window at 3
DWX, DWY = polar(R_NUM + 2, 90)
DWW, DWH = 36, 28
win = np.zeros((D, D), np.float32)
im = canvas(); dr = ImageDraw.Draw(im)
dr.rounded_rectangle([(DWX - DWW / 2) * SS, (DWY - DWH / 2) * SS, (DWX + DWW / 2) * SS, (DWY + DWH / 2) * SS], radius=2 * SS, fill=255)
win = down(im)
# a thin printed frame around the window
im = canvas(); dr = ImageDraw.Draw(im)
dr.rounded_rectangle([(DWX - DWW / 2 - 3) * SS, (DWY - DWH / 2 - 3) * SS, (DWX + DWW / 2 + 3) * SS, (DWY + DWH / 2 + 3) * SS], radius=3 * SS, outline=255, width=int(1.4 * SS))
printed = np.maximum(printed, down(im))


def emboss(mask, height=1.0):
    """Raised paint: lit from the top left, a shadow falling to the bottom right."""
    m = gaussian_filter(mask, 0.6)
    gy, gx = np.gradient(m)
    light = np.clip(1 + (gx + gy) * 1.6 * height, 0.65, 1.3)
    shadow = gaussian_filter(ndshift(mask, (1.6 * height, 1.2 * height), order=1), 1.2) * (1 - mask)
    return light, shadow


def build_day():
    # matte black dial: fine grain, a soft light from the top left, darker toward the edge
    base = 0.060 + 0.022 * np.clip(1 - np.hypot(xx - C * 0.55, yy - C * 0.5) / (D * 0.9), 0, 1)
    base = base + gaussian_filter(rng.normal(0, 0.012, (D, D)), 0.5)
    rim = np.clip((rr - (R_DIAL - 16)) / 16, 0, 1) ** 2               # the case's inner wall shading the edge
    side = 0.5 + 0.5 * np.cos(np.radians(ang - 315))                  # deeper at the top left (light from there)
    base = base * (1 - rim * (0.45 + 0.4 * side))
    col = np.stack([base * 0.95, base * 0.98, base * 1.04], -1)

    p_light, p_sh = emboss(printed, 0.4)
    col *= (1 - 0.5 * p_sh)[..., None]
    pcol = np.array([0.80, 0.80, 0.78])
    col = col * (1 - printed[..., None]) + (pcol * p_light[..., None]) * printed[..., None]

    l_light, l_sh = emboss(lume, 1.4)
    col *= (1 - 0.65 * l_sh)[..., None]
    tex = 1 + gaussian_filter(rng.normal(0, 0.025, (D, D)), 0.6)        # lume paint isn't perfectly even
    lcol = LUME[None, None, :] * (l_light * tex)[..., None]
    col = col * (1 - lume[..., None]) + lcol * lume[..., None]

    # the date window: a cut-out, its far edge shading the wheel (drawn later)
    col = col * (1 - win[..., None])
    return np.clip(col * dial_mask[..., None], 0, 1)


def build_lume():
    glow = gaussian_filter(lume, 2.2) * 0.45 + gaussian_filter(lume, 7) * 0.25
    base = 0.010 + gaussian_filter(rng.normal(0, 0.004, (D, D)), 0.5)
    col = np.stack([base, base, base], -1)
    col = col + (printed * 0.03)[..., None]
    tex = 0.85 + 0.3 * gaussian_filter(rng.random((D, D)), 1.0)
    col = col + GLOW[None, None, :] * (lume * 0.92 * tex + glow)[..., None]
    col = col * (1 - win[..., None])
    return np.clip(col * dial_mask[..., None], 0, 1)


# ------------------------------------------------------------------ glare on the crystal
def build_glare():
    """A soft window reflection, bigger than the dial so tilting can slide it around."""
    M = 40
    G = D + 2 * M
    gy, gx = np.mgrid[0:G, 0:G] + 0.5
    cx, cy = G * 0.30, G * 0.26
    u = ((gx - cx) * 0.8 + (gy - cy) * 0.6) / 120
    v = (-(gx - cx) * 0.6 + (gy - cy) * 0.8) / 60
    blob = np.exp(-(u * u + v * v) * 1.6) * 0.12
    arc_r = np.hypot(gx - G / 2, gy - G / 2)
    a = np.degrees(np.arctan2(gx - G / 2, -(gy - G / 2))) % 360
    arc = np.exp(-((arc_r - (R_DIAL - 24)) / 6) ** 2) * np.clip(np.cos(np.radians(a - 318)) * 2.2 - 1.2, 0, 1) * 0.10
    g = np.clip(blob + arc, 0, 1)
    return (g * 255).astype(np.uint8), M


# ------------------------------------------------------------------ date wheel
def build_dates():
    w, h = DWW + 4, DWH + 4           # covers the window and a little past its edges
    out = []
    for day in range(1, 32):
        im = Image.new("L", (w * SS, h * SS), 0)
        dr = ImageDraw.Draw(im)
        f = ImageFont.truetype(DATE_FONT, int(19 * SS))
        s = str(day)
        bb = f.getbbox(s)
        dr.text(((w * SS - (bb[2] - bb[0])) / 2 - bb[0], (h * SS - (bb[3] - bb[1])) / 2 - bb[1]), s, font=f, fill=255)
        a = np.asarray(im, np.float32).reshape(h, SS, w, SS).mean(axis=(1, 3)) / 255
        yy2, xx2 = np.mgrid[0:h, 0:w] + 0.5
        wheel = np.array([0.90, 0.89, 0.86]) * (0.92 + 0.08 * (yy2 / h))[..., None]
        col = wheel * (1 - a[..., None]) + np.array([0.07, 0.07, 0.08]) * a[..., None]
        # the cut-out's edge throws a shadow over the wheel from the top left
        sx = np.clip((xx2 - 2) / 5, 0, 1); sy = np.clip((yy2 - 2) / 5, 0, 1)
        col = col * (0.55 + 0.45 * np.minimum(sx, sy))[..., None]
        out.append(col)
    return out, w, h


# ------------------------------------------------------------------ hands
def hand_sprite(kind):
    """Returns channels A (coverage), L (lume), S (0 left facet .. 1 right facet), B (blurred
    coverage, for the shadow) and G (blurred lume, for the glow), and the pivot."""
    if kind == "hour":
        length, tail, shaft, head_w, head_l = 100, 22, 17, 30, 32
    elif kind == "minute":
        length, tail, shaft, head_w, head_l = 160, 26, 13, 25, 32
    else:
        length, tail = 162, 44
    PAD = 10
    W = (head_w if kind != "second" else 18) + 2 * PAD
    H = length + tail + 2 * PAD
    px, py = W / 2, PAD + length          # pivot (sprite px)
    def P(x, r):                          # x across, r along (up from the pivot)
        return ((px + x) * SS, (py - r) * SS)
    A = Image.new("L", (W * SS, H * SS), 0); dA = ImageDraw.Draw(A)
    L = Image.new("L", (W * SS, H * SS), 0); dL = ImageDraw.Draw(L)
    if kind != "second":
        body = [P(-shaft / 2 + 1.5, -tail), P(shaft / 2 - 1.5, -tail), P(shaft / 2, 0), P(shaft / 2 - 1, length - head_l),
                P(head_w / 2, length - head_l), P(0, length), P(-head_w / 2, length - head_l), P(-shaft / 2 + 1, length - head_l),
                P(-shaft / 2, 0)]
        dA.polygon(body, fill=255)
        dA.ellipse([P(-shaft * 0.75, shaft * 0.75)[0], P(0, shaft * 0.75)[1], P(shaft * 0.75, 0)[0], P(0, -shaft * 0.75)[1]], fill=255)
        i = 2.0
        dL.polygon([P(-shaft / 2 + i, 16), P(shaft / 2 - i, 16), P(shaft / 2 - i - 0.6, length - head_l - 3),
                    P(-shaft / 2 + i + 0.6, length - head_l - 3)], fill=255)
        dL.polygon([P(-head_w / 2 + i * 1.9, length - head_l + i * 0.9), P(head_w / 2 - i * 1.9, length - head_l + i * 0.9),
                    P(0, length - i * 2.0)], fill=255)
    else:
        dA.polygon([P(-1.6, -tail), P(1.6, -tail), P(1.1, length), P(-1.1, length)], fill=255)
        dA.ellipse([P(-5, 5)[0], P(0, 5)[1], P(5, 0)[0], P(0, -5)[1]], fill=255)
        cr = -tail + 14
        dA.ellipse([P(-8, cr + 8)[0], P(0, cr + 8)[1], P(8, 0)[0], P(0, cr - 8)[1]], fill=255)
        dL.ellipse([P(-6, cr + 6)[0], P(0, cr + 6)[1], P(6, 0)[0], P(0, cr - 6)[1]], fill=255)
    def dn(im):
        return np.asarray(im, np.float32).reshape(H, SS, W, SS).mean(axis=(1, 3)) / 255
    a, l = dn(A), dn(L)
    xs = (np.arange(W) + 0.5 - px)[None, :].repeat(H, 0)
    S = np.clip(0.5 + xs / 1.2, 0, 1)                # facets meet along the hand's centre ridge
    B = gaussian_filter(a, 2.2 if kind != "second" else 1.6)
    G = gaussian_filter(l, 2.4) * 0.6 + gaussian_filter(l, 6) * 0.4
    return dict(A=a, L=l, S=S, B=B, G=G, W=W, H=H, px=px, py=py)


# ------------------------------------------------------------------ write it all
def to565be(col):
    c = np.clip(col * 255 + rng.random(col.shape) - 0.5, 0, 255).astype(np.uint16)   # dithered
    v = ((c[..., 0] >> 3) << 11) | ((c[..., 1] >> 2) << 5) | (c[..., 2] >> 3)
    return ((v & 0xFF) << 8) | (v >> 8)


def carr(name, ctype, arr, per=24):
    flat = arr.ravel()
    lines = [f"static const {ctype} {name}[{flat.size}] = {{"]
    for i in range(0, flat.size, per):
        lines.append(",".join(str(int(x)) for x in flat[i:i + per]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main():
    day, lumev = build_day(), build_lume()
    glare, gm = build_glare()
    dates, dw, dh = build_dates()
    hands = {k: hand_sprite(k) for k in ("hour", "minute", "second")}
    parts = ["// generated by tools/gen_assets.py: do not edit", "#pragma once", "#include <stdint.h>",
             f"static const int DIAL = {D}, DIAL_R = {R_DIAL};",
             f"static const int GLARE_M = {gm}, GLARE_N = {D + 2 * gm};",
             f"static const int DATE_X = {int(round(DWX - dw / 2))}, DATE_Y = {int(round(DWY - dh / 2))}, DATE_W = {dw}, DATE_H = {dh};",
             carr("DIAL_DAY", "uint16_t", to565be(day)), carr("DIAL_LUME", "uint16_t", to565be(lumev)),
             carr("GLARE", "uint8_t", glare),
             carr("DATES", "uint16_t", np.stack([to565be(d) for d in dates])),
             carr("DATES_LUME", "uint16_t", np.stack([to565be(d * 0.06) for d in dates]))]
    parts.append("struct HandSprite { int w, h; float px, py; const uint8_t *a, *l, *s, *b, *g; };")
    for k, hs in hands.items():
        for ch in "ALSBG":
            parts.append(carr(f"{k.upper()}_{ch}", "uint8_t", np.clip(hs[ch] * 255 + 0.5, 0, 255).astype(np.uint8)))
        parts.append(f"static const HandSprite {k.upper()}_HAND = {{{hs['W']}, {hs['H']}, {float(hs['px'])}f, {float(hs['py'])}f, "
                     f"{k.upper()}_A, {k.upper()}_L, {k.upper()}_S, {k.upper()}_B, {k.upper()}_G}};")
    open(OUT, "w").write("\n".join(parts) + "\n")
    Image.fromarray((day * 255).astype(np.uint8)).save(os.path.join(HERE, "preview_day.png"))
    Image.fromarray((lumev * 255).astype(np.uint8)).save(os.path.join(HERE, "preview_lume.png"))
    print("assets.h written", os.path.getsize(OUT) // 1024, "KB;", {k: (v['W'], v['H']) for k, v in hands.items()})


if __name__ == "__main__":
    main()
