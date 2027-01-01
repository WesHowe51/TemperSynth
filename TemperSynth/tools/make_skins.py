#!/usr/bin/env python3
"""make_skins.py - OPTIONAL: rebuild TemperSynth/skins/ (the custom UI skin) from the SDK-generated skin + assets/.

TemperSynth ships the finished skins in skins/. build.py copies skins/ verbatim into the plugin's
"Plugin Skins" folder, so build.sh does NOT need this script, Pillow, or numpy. This script itself
uses only the Python standard library (json/shutil).
"""
import copy, json, os, shutil, sys

here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
manifest = json.load(open(os.path.join(here, "plugin.json")))
src = os.path.join(here, "build", "%s - VST - %s" % (manifest["manufacturer"], manifest["name"]), "Plugin Skins")
dst = os.path.join(here, "skins")
assets = os.path.join(here, "assets")

AMBER = "fff0a830"
TAB_BG = {
    "TUNING": "bg_tuning.png",
    "SYNTH":  "bg_synth.png",
    "MIX":    "bg_mix.png",
    "FX":     "bg_fx.png",
}
RESETS = {"Reset Tune": "reset_tune", "Reset Synth": "reset_synth", "Reset Mix": "reset_mix", "Reset FX": "reset_fx"}
BTN_ART = ["btn_%s_%s.png" % (slug, st) for slug in RESETS.values() for st in ("off", "on")]
ART = ["background.png", "knob_amp.png", "rocker_poly.png", "rocker_mono.png"] + list(TAB_BG.values()) + BTN_ART

DISCRETE = {
    0:  ["440 Hz", "432 Hz", "415 Hz"],
    2:  ["Equal", "Pythagorean", "Meantone", "Just", "Neutral"],
    3:  ["C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"],
    5:  ["-12", "-11", "-10", "-9", "-8", "-7", "-6", "-5", "-4", "-3", "-2", "-1", "0",
         "+1", "+2", "+3", "+4", "+5", "+6", "+7", "+8", "+9", "+10", "+11", "+12"],
    13: ["Off", "Saw", "Pulse", "Tri", "Bell", "Organ"],
    22: ["Off", "Pluck", "Chime", "Reed", "Pipe"],
    30: ["Sine", "Tri", "Repeat Perc"],
    35: ["Poly", "Mono"],
    37: ["Off", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"],
    38: ["Off", "On"],
    39: ["Off", "On"],
    40: ["Off", "On"],
    41: ["Off", "On"],
}

missing = [a for a in ART if not os.path.isfile(os.path.join(assets, a))]
if missing:
    sys.exit("missing skin art in assets/: %s" % ", ".join(missing))

if os.path.isfile(os.path.join(src, "TUI.json")) and "bg_tuning.png" not in open(os.path.join(src, "TUI.json")).read():
    base = src
elif os.path.isfile(os.path.join(dst, "TUI.json")):
    base = dst
else:
    sys.exit("no skin found: move skins/ aside and run build.py --no-validate first")

if os.path.abspath(base) != os.path.abspath(dst):
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    shutil.copytree(base, dst)
for a in ART:
    shutil.copy2(os.path.join(assets, a), os.path.join(dst, a))
for unused in ("knob_uni.png", "knob_bi.png", "seg2_off.png", "seg2_on.png", "hit_area.png"):
    up = os.path.join(dst, unused)
    if os.path.isfile(up):
        os.remove(up)

tui_path = os.path.join(dst, "TUI.json")
tui = json.load(open(tui_path))
pd = tui["pageData"]

defs = pd["componentDefinitions"]["localComponentDefinitions"]
for d in defs:
    if d["key"] in ("knobUni", "knobBi"):
        for c in d["value"]["componentsData"]:
            cd = c["componentData"]
            if cd["name"] == "name":
                cd["data"]["textStyle"]["colour"] = AMBER
            elif cd["type"] == "Knob":
                cd["data"]["filmStrip"] = "knob_amp.png"
                cd["data"]["numFrames"] = 133
                c["bounds"]["bounds"] = "2 3 100 100"

bykey = {d["key"]: d["value"] for d in defs}
if "toggle" not in bykey:
    sys.exit("generated skin has no 'toggle' definition - regenerate skins from ui.json with switches")

defs[:] = [d for d in defs if not d["key"].startswith("btn_reset_") and d["key"] != "rockerPolyMono" and "seg2_" not in json.dumps(d)]

# v0.5: Poly / Mono 2-image household rocker switch (0 = Poly -> offImage, 1 = Mono -> onImage)
rk = copy.deepcopy(bykey["toggle"])
for c in rk["componentsData"]:
    cd = c["componentData"]
    if cd["type"] == "Button":
        cd["name"] = "button"
        cd["data"]["offImage"] = "rocker_poly.png"
        cd["data"]["onImage"] = "rocker_mono.png"
        c["bounds"]["bounds"] = "12 1 80 104"
    elif cd["name"] == "name":
        cd["data"]["textStyle"]["colour"] = AMBER
        c["bounds"]["bounds"] = "110 12 156 36"
    elif cd["name"] == "value":
        c["bounds"]["bounds"] = "110 52 156 42"
defs.append({"key": "rockerPolyMono", "value": rk})

# v0.5: 3D Reset buttons (OFF gray recessed, ON red raised), 206x70 centred in the bottom-right slot
for name, slug in RESETS.items():
    b = copy.deepcopy(bykey["toggle"])
    keep = []
    for c in b["componentsData"]:
        if c["componentData"]["type"] == "Button":
            c["componentData"]["name"] = "button"
            c["componentData"]["data"]["onImage"] = "btn_%s_on.png" % slug
            c["componentData"]["data"]["offImage"] = "btn_%s_off.png" % slug
            c["bounds"]["bounds"] = "36 18.5 206 70"
            keep.append(c)
    b["componentsData"] = keep
    b["actions"] = []
    defs.append({"key": "btn_%s" % slug, "value": b})

for tab in pd["tabs"]:
    cd = tab["componentDefinition"]
    for state in ("focussed", "unfocussed"):
        cd["backgroundData"][state]["image"] = TAB_BG.get(tab["tabName"], "background.png")
        cd["backgroundData"][state]["colour"] = "ff1e1d1e"
    cd["componentsData"][:] = [e for e in cd["componentsData"] if not e["componentData"]["name"].startswith("Poly / Mono seg ")]
    for e in cd["componentsData"]:
        n = e["componentData"]["name"]
        if n in RESETS:
            e["componentData"]["type"] = "btn_%s" % RESETS[n]
        elif n == "Poly / Mono":
            e["componentData"]["type"] = "rockerPolyMono"

reps = pd.setdefault("replacementStrings", [])
keys = {"Parameter %d" % i for i in DISCRETE}
reps[:] = [r for r in reps if r.get("key") not in keys]
reps += [{"key": "Parameter %d" % i, "value": v} for i, v in DISCRETE.items()]
reps.sort(key=lambda r: int(r["key"].split()[-1]))

json.dump(tui, open(tui_path, "w"), indent=2)
print("skins written to", dst)
for r in reps:
    print("  replacementStrings", r["key"], "=", ", ".join(r["value"]))
