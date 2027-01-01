#!/usr/bin/env python3
"""gen_art.py - OPTIONAL: draw TemperSynth's four 1280x628 tab backgrounds into assets/.

Needs Pillow (only for re-drawing the art). The finished PNGs ship in assets/ and skins/, and
build.sh never runs this script, so building on Linux Mint needs no Pillow or numpy.

v0.2: every tab's artwork is confined to the LEFT half of the bottom area (x 36..610), leaving the
right side clear for the per-tab Reset control. The full cents/ratios table lives in README.md.

    python3 tools/gen_art.py
"""
import math, os, sys

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    print("gen_art.py needs Pillow to redraw the backgrounds; the shipped PNGs in assets/ are already final.")
    sys.exit(0)

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
assets = os.path.join(here, "assets")
os.makedirs(assets, exist_ok=True)
FD = "/usr/share/fonts/truetype/sand-box/google/Titillium Web/"
def font(name, size): return ImageFont.truetype(FD + name, size)

W, H, SS = 1280, 628, 3          # SS = supersampling for crisp lines
BG = (30, 29, 30)
AMBER = (240, 168, 48)
LEFT, RIGHT = 36, 610            # artwork box: 574 px wide (< half of 1280)

def canvas():
    return Image.new("RGB", (W * SS, H * SS), BG)

def finish(img, name):
    img = img.resize((W, H), Image.LANCZOS)
    img.save(os.path.join(assets, name), optimize=True)
    print("wrote", os.path.join(assets, name))

def faint_grid(d, colour=(40, 39, 41)):
    for x in range(0, W, 40):
        d.line([(x * SS, 0), (x * SS, H * SS)], fill=colour, width=SS)
    for y in range(0, H, 40):
        d.line([(0, y * SS), (W * SS, y * SS)], fill=colour, width=SS)

def title(d, text, x, y, size=18, colour=(120, 112, 100)):
    d.text((x * SS, y * SS), text, font=font("TitilliumWeb-SemiBold.ttf", size * SS), fill=colour)

def box(d, top, bot):
    d.rounded_rectangle([LEFT * SS, top * SS, RIGHT * SS, bot * SS], radius=10 * SS,
                        fill=(24, 23, 24), outline=(70, 62, 50), width=SS)

# ---------------------------------------------------------------- TUNING
LOGIC = [
    ("Equal",       "uniform 100¢ semitones",     (200, 200, 204)),
    ("Pythagorean", "pure 3:2 fifths",            (120, 190, 255)),
    ("Meantone",    "pure 5:4 major thirds",      (150, 220, 150)),
    ("Just",        "pure 3rds & 5ths from Root", (250, 200, 90)),
    ("Neutral",     "quarter-tone 3rd & 7th",     (240, 140, 170)),
]

def bg_tuning():
    img = canvas(); d = ImageDraw.Draw(img)
    faint_grid(d)
    top, bot = 330, 612
    box(d, top, bot)
    title(d, "HOW EACH TEMPERAMENT IS BUILT", LEFT + 16, top + 8, 20, AMBER)
    fn = font("TitilliumWeb-SemiBold.ttf", 23 * SS)
    fl = font("TitilliumWeb-Regular.ttf", 23 * SS)
    y = top + 44
    rh = 46
    for i, (name, logic, col) in enumerate(LOGIC):
        yy = y + i * rh
        d.text(((LEFT + 18) * SS, yy * SS), name, font=fn, fill=col)
        d.text(((LEFT + 190) * SS, yy * SS), "-  " + logic, font=fl, fill=(228, 224, 218))
    finish(img, "bg_tuning.png")

# ---------------------------------------------------------------- SYNTH
def bg_synth():
    img = canvas(); d = ImageDraw.Draw(img)
    faint_grid(d)
    # bottom row (row 4) left half: harmonic bars + filter curve side by side
    base = 606
    hs = [80, 45, 25, 10, 15]
    labels = ["H1", "H2", "H3", "H4", "H5"]
    for i, h in enumerate(hs):
        x = 56 + i * 44
        bh = 8 + h * 1.0
        d.rounded_rectangle([x * SS, (base - bh) * SS, (x + 28) * SS, base * SS], radius=4 * SS, fill=(70, 52, 30))
        d.text(((x + 3) * SS, (base - 22) * SS), labels[i], font=font("TitilliumWeb-SemiBold.ttf", 14 * SS), fill=(120, 100, 70))
    title(d, "HARMONICS", 56, 482, 17, (110, 90, 60))
    pts = []
    fc = 0.55
    for k in range(300):
        x = k / 299.0
        f = 10 ** (x * 3.0) / 10 ** (fc * 3.0)
        q = 1.6
        mag = 1.0 / math.sqrt((1 - f * f) ** 2 + (f / q) ** 2)
        db = 20 * math.log10(mag + 1e-9)
        px = 310 + x * 285
        py = 566 - max(-40.0, min(14.0, db)) * 1.7
        pts.append((px * SS, py * SS))
    d.line(pts, fill=(92, 30, 42), width=3 * SS)
    d.line([(310 * SS, 566 * SS), (595 * SS, 566 * SS)], fill=(60, 40, 44), width=SS)
    title(d, "LOW-PASS FILTER", 310, 482, 17, (120, 60, 70))
    finish(img, "bg_synth.png")

# ---------------------------------------------------------------- MIX
def bg_mix():
    img = canvas(); d = ImageDraw.Draw(img)
    faint_grid(d)
    for i, (lab, v) in enumerate([("ADD", 0.75), ("SUB", 0.35), ("TONE", 0.20), ("MSTR", 0.75)]):
        x = 64 + i * 52
        d.rounded_rectangle([x * SS, 470 * SS, (x + 8) * SS, 590 * SS], radius=4 * SS, fill=(48, 46, 47))
        ky = 590 - v * 120
        d.rounded_rectangle([(x - 10) * SS, (ky - 6) * SS, (x + 18) * SS, (ky + 6) * SS], radius=3 * SS, fill=(78, 62, 38))
    title(d, "MIXER", 56, 440, 17, (110, 90, 60))
    def wave(x0, w, fn, colour, label):
        pts = []
        for k in range(240):
            t = k / 239.0
            pts.append(((x0 + t * w) * SS, (530 - fn(t) * 40) * SS))
        d.line(pts, fill=colour, width=2 * SS)
        d.text((x0 * SS, 584 * SS), label, font=font("TitilliumWeb-SemiBold.ttf", 14 * SS), fill=tuple(c + 20 for c in colour))
    wave(290, 70, lambda t: math.exp(-3.5 * t) * math.sin(2 * math.pi * 5 * t), (80, 62, 36), "PLUCK")
    wave(372, 70, lambda t: math.exp(-2.5 * t) * math.sin(2 * math.pi * 4 * t + 2.2 * math.exp(-3 * t) * math.sin(2 * math.pi * 14 * t)), (50, 70, 86), "CHIME")
    wave(454, 66, lambda t: 0.7 if (5 * t) % 1.0 < 0.2 else -0.25, (86, 50, 58), "REED")
    wave(532, 66, lambda t: 0.8 * math.sin(2 * math.pi * 4 * t) + 0.15 * math.sin(2 * math.pi * 8 * t), (52, 78, 56), "PIPE")
    title(d, "TONE LAYER", 290, 440, 17, (110, 90, 60))
    finish(img, "bg_mix.png")

# ---------------------------------------------------------------- FX
def bg_fx():
    img = canvas(); d = ImageDraw.Draw(img)
    faint_grid(d)
    def trace(x0, w, fn, colour, y0=540, amp=36):
        pts = [((x0 + k / 299.0 * w) * SS, (y0 - fn(k / 299.0) * amp) * SS) for k in range(300)]
        d.line(pts, fill=colour, width=2 * SS)
    trace(52, 110, lambda t: math.sin(2 * math.pi * 3 * t), (84, 64, 36))
    trace(180, 110, lambda t: 1 - 4 * abs(((3 * t) % 1.0) - 0.5), (84, 64, 36))
    def rp(t):
        p = (3 * t) % 1.0
        return 1.0 if p < 0.35 else -1.0
    trace(308, 110, rp, (84, 64, 36))
    fl = font("TitilliumWeb-SemiBold.ttf", 14 * SS)
    d.text((52 * SS, 588 * SS), "SINE", font=fl, fill=(120, 100, 70))
    d.text((180 * SS, 588 * SS), "TRI", font=fl, fill=(120, 100, 70))
    d.text((308 * SS, 588 * SS), "REPEAT PERC", font=fl, fill=(120, 100, 70))
    title(d, "TREMOLO SHAPES", 52, 466, 17, (110, 90, 60))
    for k in range(6):
        x = 470 + k * 23
        a = 0.62 ** k
        h = 80 * a
        d.rounded_rectangle([x * SS, (580 - h) * SS, (x + 12) * SS, 580 * SS], radius=3 * SS, fill=(52, 40, 62))
    title(d, "ECHO", 470, 466, 17, (100, 84, 112))
    finish(img, "bg_fx.png")

bg_tuning(); bg_synth(); bg_mix(); bg_fx()
img = canvas(); finish(img, "background.png")
