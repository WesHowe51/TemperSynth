#!/usr/bin/env python3
"""gen_v05_art.py - OPTIONAL: regenerate TemperSynth v0.5 pre-rendered PNG art in assets/.

Needs Pillow and NumPy. Not called by build.sh (pre-rendered PNGs are shipped in assets/ and skins/).
"""
import math, os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont, ImageFilter

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(HERE)
ASSETS = os.path.join(HERE, "assets")
BASE_BG = os.path.join(ROOT, "v04-backup", "TemperSynth", "assets")

sys.path.insert(0, os.path.join(ROOT, "preview-v05"))
import controls_r2 as C

BG = np.array([30, 29, 30], float)
TINTS = {
    "tuning": (0, 200, 220),       # cyan
    "synth":  (176, 226, 176),     # very light green (r4)
    "mix":    (225, 205, 40),      # yellow
    "fx":     (200, 200, 200),     # white
}
GRID_ALPHA = 0.24
KEYS = ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"]
COLS = [23, 343, 663, 983]
ROWS = [45, 196, 346, 497]
PS = 100
NUM_FRAMES = 133   # 0..132: divisible by 11 (Root Key, 0-11), 12 (Bend Range), 4 (5-choice), 3, 2

def render_knob_cap(v, size=PS, ss=3):
    """Transparent-background RGBA rotating amp knob (no halo/numerals/letters)."""
    S = size * ss
    c = S / 2.0
    yy, xx = np.mgrid[0:S, 0:S].astype(float)
    x = (xx + 0.5 - c) / (S / 2.0)
    y = (yy + 0.5 - c) / (S / 2.0)
    K = 0.66
    xk, yk = x / K, y / K
    px = K * S / 2.0
    r = np.hypot(xk, yk)
    a = np.arctan2(yk, xk)

    ang = math.radians(C.knob_angle(v))
    ux, uy = math.cos(ang), math.sin(ang)
    u = xk * ux + yk * uy
    w = -xk * uy + yk * ux

    RIDGES = 28
    Rb = 0.90 + 0.011 * np.cos(RIDGES * (a - ang))
    d_base = Rb - r
    rim = C.smooth(0.0, 0.13, d_base)
    h_base = 0.16 * rim + 0.035 * np.clip(1 - (r / 0.9) ** 2, 0, 1)
    wall = np.exp(-((d_base - 0.05) / 0.05) ** 2)
    h_base += 0.006 * np.cos(RIDGES * (a - ang)) * wall
    nx, ny, nz = C.normals_from_height(h_base, 1.0 / px)
    base_col = C.shade(nx, ny, nz, (58, 57, 60), spec=0.34, shin=18, ambient=0.20)

    def circle_union_sd(cu, cw, radii):
        best = None
        for k in range(len(cu)):
            dk = np.hypot(u - cu[k], w - cw[k]) - radii[k]
            best = dk if best is None else np.minimum(best, dk)
        return -best

    ts = np.linspace(0, 1, 60)
    R_BOT, R_TIP = 0.33, 0.085
    C_BOT, C_TIP = -0.36, 0.66
    cu = C_BOT + ts * (C_TIP - C_BOT)
    rr_ = R_BOT + ts * (R_TIP - R_BOT)
    d_ptr = circle_union_sd(cu, np.zeros_like(ts), rr_)
    t = np.clip((u - C_BOT) / (C_TIP - C_BOT), 0, 1)
    prof = C.smooth(0.0, 0.13, d_ptr)
    crown = np.clip(d_ptr / 0.30, 0, 1)
    h_ptr = 0.17 + 0.17 * np.sin(prof * math.pi / 2) + 0.025 * crown + 0.045 * t * prof
    pnx, pny, pnz = C.normals_from_height(h_ptr, 1.0 / px)
    ptr_col = C.shade(pnx, pny, pnz, (80, 79, 83), spec=0.50, shin=22, ambient=0.20)

    stripe_soft = np.clip(1 - np.hypot(np.maximum(0, np.maximum(0.40 - u, u - 0.62)),
                                        np.maximum(0, np.abs(w) - 0.034)) * px / 1.2, 0, 1)
    stripe_col = C.shade(pnx, pny, pnz, (236, 236, 232), spec=0.25, shin=20, ambient=0.55)

    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # Drop shadow (cast lower-right, fixed)
    sh = Image.new("L", (S, S), 0)
    sd = ImageDraw.Draw(sh)
    off = 0.045 * px
    rr = 0.93 * K * S / 2
    sd.ellipse([c - rr + off, c - rr + off, c + rr + off, c + rr + off], fill=170)
    sh = sh.filter(ImageFilter.GaussianBlur(0.05 * px))
    sh_rgba = np.zeros((S, S, 4), dtype=np.uint8)
    sh_rgba[..., 3] = np.asarray(sh)
    img.alpha_composite(Image.fromarray(sh_rgba, "RGBA"))

    # Base
    alpha_base = np.clip(d_base * px + 0.5, 0, 1)
    lay = np.dstack([base_col, alpha_base * 255]).astype(np.uint8)
    img.alpha_composite(Image.fromarray(lay, "RGBA"))

    # Pointer shadow on base
    sx, sy = 0.055 * px, 0.065 * px
    pm = Image.fromarray((np.clip(d_ptr * px + 0.5, 0, 1) * 255).astype(np.uint8), "L")
    pms = Image.new("L", (S, S), 0)
    pms.paste(pm, (int(round(sx)), int(round(sy))))
    pms = pms.filter(ImageFilter.GaussianBlur(0.035 * px))
    pms_np = np.asarray(pms).astype(float) / 255.0
    pms_np = pms_np * alpha_base * (1 - np.clip(d_ptr * px + 0.5, 0, 1))
    ps_rgba = np.zeros((S, S, 4), dtype=np.uint8)
    ps_rgba[..., 3] = np.clip(pms_np * 150, 0, 255).astype(np.uint8)
    img.alpha_composite(Image.fromarray(ps_rgba, "RGBA"))

    # Pointer + stripe
    ptr_rgb = ptr_col * (1 - stripe_soft[..., None]) + stripe_col * stripe_soft[..., None]
    alpha_ptr = np.clip(d_ptr * px + 0.5, 0, 1) * alpha_base
    lay = np.dstack([ptr_rgb, alpha_ptr * 255]).astype(np.uint8)
    img.alpha_composite(Image.fromarray(lay, "RGBA"))

    return img.resize((size, size), Image.LANCZOS)

def render_dial(kind, size=PS, ss=3):
    """Static dial layer (transparent RGBA) painted onto page backgrounds. No current-value highlight."""
    S = size * ss
    c = S / 2.0
    R = S / 2.0
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    if kind == "halo":
        C.draw_halo(img, c, R)
    elif kind in ("numbers", "letters"):
        d = ImageDraw.Draw(img)
        names = [str(k) for k in range(12)] if kind == "numbers" else list(KEYS)
        fs = 0.135 * R if kind == "numbers" else 0.125 * R
        f = C.font("TitilliumWeb-SemiBold.ttf", fs)
        col = (222, 216, 204, 255)   # uniform off-white; printed value carries the active highlight
        for k in range(12):
            ak = math.radians(C.knob_angle(k))
            rad = 0.885 * R
            tx, ty = c + rad * math.cos(ak), c + rad * math.sin(ak)
            txt = names[k]
            bb = d.textbbox((0, 0), txt, font=f)
            tw, th = bb[2] - bb[0], bb[3] - bb[1]
            d.text((tx - tw / 2 - bb[0], ty - th / 2 - bb[1]), txt, font=f, fill=col)
            r1, r2 = 0.70 * R, 0.765 * R
            d.line([(c + r1 * math.cos(ak), c + r1 * math.sin(ak)),
                    (c + r2 * math.cos(ak), c + r2 * math.sin(ak))],
                   fill=(150, 142, 128, 255), width=max(1, int(0.012 * R)))
    return img.resize((size, size), Image.LANCZOS)

def tinted_background(page):
    a = np.asarray(Image.open(os.path.join(BASE_BG, "bg_%s.png" % page)).convert("RGB")).astype(float)
    H, W = a.shape[:2]
    line = np.zeros((H, W), bool)
    for k in range(0, W, 40):
        line[:, max(0, k - 1):min(W, k + 2)] = True
    for k in range(0, H, 40):
        line[max(0, k - 1):min(H, k + 2), :] = True
    neutral = (np.abs(a[..., 0] - a[..., 2]) <= 3) & (np.abs(a[..., 1] - a[..., 2]) <= 3)
    lum = a.mean(2)
    grid = line & neutral & (lum > 30.5) & (lum < 45)
    cov = np.clip((lum - 29.5) / (37.0 - 29.5), 0, 1)
    tint = np.array(TINTS[page], float)
    target = BG * (1 - GRID_ALPHA) + tint * GRID_ALPHA
    out = a.copy()
    out[grid] = BG + (target - BG) * cov[grid][:, None]
    return Image.fromarray(np.clip(out, 0, 255).astype(np.uint8), "RGB").convert("RGBA")

def main():
    os.makedirs(ASSETS, exist_ok=True)
    # 1. Static dials cached once
    dials = {k: render_dial(k) for k in ("halo", "numbers", "letters")}

    # 2. Backgrounds with tinted grids + static dials painted at each knob slot (sx+2, sy+3)
    page_dials = {
        "tuning": [(0, 0, "halo"), (1, 0, "halo"), (2, 0, "halo"), (3, 0, "letters"),
                   (0, 1, "halo"), (1, 1, "halo")],
        "synth":  [(c, r, "halo") for r in range(3) for c in range(4)],
        "mix":    [(0, 0, "halo"), (1, 0, "halo"), (2, 0, "halo"), (3, 0, "halo"),
                   (0, 1, "halo"), (1, 1, "halo"), (2, 1, "halo"), (3, 1, "numbers"),
                   (2, 2, "halo")],
        "fx":     [(0, 0, "halo"), (1, 0, "halo"), (2, 0, "halo"), (3, 0, "halo"),
                   (0, 1, "halo"), (1, 1, "halo"), (2, 1, "halo"),
                   (0, 2, "halo"), (1, 2, "halo"), (2, 2, "halo"), (3, 2, "halo"),
                   (2, 3, "halo")],
    }
    for page, slots in page_dials.items():
        bg = tinted_background(page)
        for col, row, kind in slots:
            bg.alpha_composite(dials[kind], (COLS[col] + 2, ROWS[row] + 3))
        fn = os.path.join(ASSETS, "bg_%s.png" % page)
        bg.convert("RGB").save(fn, optimize=True)
        print("wrote", fn, bg.size)

    # 3. 3D Reset buttons (OFF gray recessed, ON red raised)
    for slug, label in [("reset_tune", "Tune"), ("reset_synth", "Synth"), ("reset_mix", "Mix"), ("reset_fx", "FX")]:
        for st in ("off", "on"):
            im = C.render_reset3d(st, ("Reset", label), size=(206, 70), ss=4)
            fn = os.path.join(ASSETS, "btn_%s_%s.png" % (slug, st))
            im.save(fn, optimize=True)
            print("wrote", fn, im.size)

    # 4. Poly / Mono rocker switch (param 35: 0=Poly -> offImage, 1=Mono -> onImage)
    rk_poly = C.render_rocker2("on", ("POLY", "MONO"), size=(80, 104), ss=6)
    rk_mono = C.render_rocker2("off", ("POLY", "MONO"), size=(80, 104), ss=6)
    rk_poly.save(os.path.join(ASSETS, "rocker_poly.png"), optimize=True)
    rk_mono.save(os.path.join(ASSETS, "rocker_mono.png"), optimize=True)
    print("wrote rocker_poly.png & rocker_mono.png", rk_poly.size)

    # 5. Amp knob filmstrip (133 frames, 100x100 each, transparent background)
    strip = Image.new("RGBA", (PS, PS * NUM_FRAMES), (0, 0, 0, 0))
    for i in range(NUM_FRAMES):
        v = i * 11.0 / (NUM_FRAMES - 1)
        frame = render_knob_cap(v, size=PS, ss=3)
        strip.paste(frame, (0, i * PS))
    fn = os.path.join(ASSETS, "knob_amp.png")
    strip.save(fn, optimize=True)
    print("wrote", fn, strip.size, os.path.getsize(fn), "bytes")

if __name__ == "__main__":
    main()
