
#!/usr/bin/env python3
"""make_buttons.py - OPTIONAL: draw the v0.3 rounded-rectangle Reset button art into assets/.
Needs Pillow only to redraw; the finished PNGs ship in assets/ and skins/, and build.sh never runs this.
Off = slate gray, On = bright red; label baked into the PNG (two lines)."""
import os, sys
try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    print("make_buttons.py needs Pillow; the shipped button PNGs are already final."); sys.exit(0)
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
assets = os.path.join(here, "assets")
FD = "/usr/share/fonts/truetype/sand-box/google/Titillium Web/"
W, H, SS = 206, 70, 4
BUTTONS = {"reset_tune": ("Reset", "Tune"), "reset_synth": ("Reset", "Synth"),
           "reset_mix": ("Reset", "Mix"), "reset_fx": ("Reset", "FX")}
STYLES = {
    "off": dict(top=(92, 94, 100), bot=(62, 64, 70), border=(120, 122, 128), text=(235, 235, 238)),
    "on":  dict(top=(226, 32, 84), bot=(176, 14, 58), border=(255, 110, 140), text=(255, 255, 255)),
}
def lerp(a, b, t): return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))
for slug, (l1, l2) in BUTTONS.items():
    for st, s in STYLES.items():
        img = Image.new("RGBA", (W * SS, H * SS), (0, 0, 0, 0))
        grad = Image.new("RGBA", img.size)
        gd = ImageDraw.Draw(grad)
        for y in range(H * SS):
            gd.line([(0, y), (W * SS, y)], fill=lerp(s["top"], s["bot"], y / (H * SS - 1)) + (255,))
        mask = Image.new("L", img.size, 0)
        md = ImageDraw.Draw(mask)
        md.rounded_rectangle([1 * SS, 1 * SS, (W - 1) * SS - 1, (H - 1) * SS - 1], radius=16 * SS, fill=255)
        img.paste(grad, (0, 0), mask)
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([1 * SS, 1 * SS, (W - 1) * SS - 1, (H - 1) * SS - 1], radius=16 * SS, outline=s["border"] + (255,), width=2 * SS)
        f = ImageFont.truetype(FD + "TitilliumWeb-SemiBold.ttf", 24 * SS)
        for k, txt in enumerate((l1, l2)):
            tw = d.textlength(txt, font=f)
            asc, desc = f.getmetrics()
            cy = (20 + k * 28) * SS
            d.text(((W * SS - tw) / 2, cy - (asc + desc) / 2 + 2 * SS), txt, font=f, fill=s["text"] + (255,))
        img = img.resize((W, H), Image.LANCZOS)
        out = os.path.join(assets, "btn_%s_%s.png" % (slug, st))
        img.save(out, optimize=True)
        print("wrote", out)
