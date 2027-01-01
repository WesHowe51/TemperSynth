#!/usr/bin/env python3
"""render_pages.py - render all 4 TemperSynth pages from a Plugin Skins folder, plus a 2x2 contact sheet.
Needs Pillow (preview only; not used by build.sh).
    python3 tools/render_pages.py "<Plugin Skins dir>" <out dir> [params.json] [contact-sheet-name.png] [--pressed]
--pressed draws the Reset buttons in their red On state.
"""
import json, os, sys
from PIL import Image, ImageDraw, ImageFont

args = [a for a in sys.argv[1:] if not a.startswith("--")]
pressed = "--pressed" in sys.argv
skins, outdir = args[0], args[1]
os.makedirs(outdir, exist_ok=True)
params = json.load(open(args[2]))["params"] if len(args) > 2 else []
sheet_name = args[3] if len(args) > 3 else "contact-sheet.png"
tui = json.load(open(os.path.join(skins, "TUI.json")))
pd = tui["pageData"]
defs = {d["key"]: d["value"] for d in pd["componentDefinitions"]["localComponentDefinitions"]}
TIT = "/usr/share/fonts/truetype/sand-box/google/Titillium Web/TitilliumWeb-Regular.ttf"
def font(h): return ImageFont.truetype(TIT, int(round(h)))
def rect(s): return [float(x) for x in s.split()]
def rgba(h):
    h = h.lower().rjust(8, "f")
    return tuple(int(h[i:i + 2], 16) for i in (2, 4, 6, 0))

W, H = 1280, 628

def pinfo(idx):
    for p in params:
        if p["index"] == idx: return p
    return None

def render(tab):
    cd = tab["componentDefinition"]
    bg = cd["backgroundData"]["unfocussed"]
    img = Image.new("RGBA", (W, H), rgba(bg["colour"]))
    if bg.get("image"):
        img.alpha_composite(Image.open(os.path.join(skins, bg["image"])).convert("RGBA"), (0, 0))
    d = ImageDraw.Draw(img, "RGBA")
    for e in cd["componentsData"]:
        c = e["componentData"]; name = c["name"]; typ = c["type"]
        sx, sy, sw, sh = rect(e["bounds"]["bounds"])
        hmap = {m["key"]: m["value"] for m in e.get("handle remapping", {}).get("map", [])}
        pidx = int(hmap["Data"].split()[1]) if "Data" in hmap else None
        p = pinfo(pidx) if pidx is not None else None
        if typ == "Label":
            children = [e]; ox, oy = 0, 0; comp_name = None
        else:
            comp = defs[typ]; children = comp["componentsData"]; ox, oy = sx, sy; comp_name = name
        for ch in children:
            cc = ch["componentData"]; cx, cy, cw, chh = rect(ch["bounds"]["bounds"]); ct = cc["type"]
            X, Y = (ox + cx, oy + cy) if comp_name is not None else (cx, cy)
            if ct == "Knob":
                sfn = cc["data"].get("filmStrip") or cc["data"].get("image", "knob_amp.png")
                strip = Image.open(os.path.join(skins, sfn)).convert("RGBA")
                n = cc["data"].get("numFrames", 127); fh = strip.height // n
                pos = p["default"] if p else 0.5
                f = int(round(pos * (n - 1)))
                frame = strip.crop((0, f * fh, strip.width, f * fh + fh))
                if frame.size != (int(round(cw)), int(round(chh))):
                    frame = frame.resize((int(round(cw)), int(round(chh))), Image.LANCZOS)
                img.alpha_composite(frame, (int(round(X)), int(round(Y))))
            elif ct == "Button":
                lit = (p["default"] >= 0.5) if p else False
                if pressed and comp_name is not None and comp_name.startswith("Reset"):
                    lit = True
                fn = cc["data"]["onImage" if lit else "offImage"]
                bi = Image.open(os.path.join(skins, fn)).convert("RGBA")
                if bi.size != (int(round(cw)), int(round(chh))):
                    bi = bi.resize((int(round(cw)), int(round(chh))), Image.LANCZOS)
                img.alpha_composite(bi, (int(round(X)), int(round(Y))))
            elif ct == "Label":
                ts = cc["data"]["textStyle"]; tp = cc["data"]["type"]
                if tp == "Text": txt = cc["data"].get("text", "")
                elif tp == "Name": txt = comp_name if comp_name is not None else name
                else: txt = p["display"] if p else ""
                if not txt: continue
                fnt = font(ts["font"]["height"]); col = rgba(ts["colour"])
                tw = d.textlength(txt, font=fnt); just = ts.get("justification", "left")
                x0 = X
                if "horizontallyCentred" in just: x0 = X + (cw - tw) / 2
                asc, desc = fnt.getmetrics()
                y0 = Y + (chh - (asc + desc)) / 2
                d.text((x0, y0), txt, font=fnt, fill=col)
    return img.convert("RGB")

pages = []
for i, tab in enumerate(pd["tabs"]):
    im = render(tab); pages.append(im)
    im.save(os.path.join(outdir, "page%d-%s.png" % (i + 1, tab["tabName"])))
sheet = Image.new("RGB", (2 * W + 30, 2 * H + 30), (8, 8, 8))
for i, im in enumerate(pages):
    sheet.paste(im, (10 + (i % 2) * (W + 10), 10 + (i // 2) * (H + 10)))
sheet.save(os.path.join(outdir, sheet_name))
print("wrote", os.path.join(outdir, sheet_name))
