#!/usr/bin/env python3
"""The app's alternate icons, as Icon Composer documents (.icon): a gradient and glass layers.

    scripts/icons.py

Writes each to Chat/Resources/Icons/<Name>.icon, where Xcode builds them as alternate app icons,
and renders it (and the app's own icon) with Icon Composer's ictool, light and dark, into
Assets.xcassets/Icons for the picker in Settings.

Drawn to Apple's guidance for Liquid Glass icons: a few filled shapes, layered front to back,
centred in the icon grid, no thin lines, and colours that stay legible in dark mode.
"""
import json
import math
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "../Chat/Resources")
ICTOOL = "/Applications/Xcode.app/Contents/Applications/Icon Composer.app/Contents/Executables/ictool"


def svg(*parts):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">{"".join(parts)}</svg>'


def f(v):
    return f"{v:.1f}"


def pt(cx, cy, r, deg):
    """A point on a circle; 0° is right, 90° is down."""
    a = math.radians(deg)
    return cx + r * math.cos(a), cy + r * math.sin(a)


def circle(cx, cy, r, fill="#fff", opacity=1.0):
    return f'<circle cx="{f(cx)}" cy="{f(cy)}" r="{f(r)}" fill="{fill}" fill-opacity="{opacity}"/>'


def stroke(d, width, color="#fff", opacity=1.0):
    return f'<path d="{d}" fill="none" stroke="{color}" stroke-opacity="{opacity}" stroke-width="{width}" stroke-linecap="round" stroke-linejoin="round"/>'


def hexc(h):
    h = h.lstrip("#")
    r, g, b = (int(h[i:i + 2], 16) / 255 for i in (0, 2, 4))
    return f"srgb:{r:.5f},{g:.5f},{b:.5f},1.00000"


def gradient(top, bottom):
    return {"linear-gradient": [hexc(top), hexc(bottom)], "orientation": {"start": {"x": 0.5, "y": 0}, "stop": {"x": 0.5, "y": 1}}}


ICONS = []


def icon(name, why, fill, *layers, dark=None, flat=()):
    """`layers` back to front. `dark`: a colour per layer index for dark mode, where the system's
    own tint would be too dim. `flat`: layers left out of the glass, so faint ones stay faint."""
    ICONS.append(dict(name=name, why=why, fill=fill, layers=layers, dark=dark or {}, flat=flat))


# 1. Federation: servers round a hub, every one linked to its neighbours and the centre.
ring = [pt(512, 512, 270, -90 + i * 60) for i in range(6)]
links = "".join(f'<line x1="{f(a[0])}" y1="{f(a[1])}" x2="{f(b[0])}" y2="{f(b[1])}"/>' for a, b in zip(ring, ring[1:] + ring[:1]))
links += "".join(f'<line x1="512" y1="512" x2="{f(x)}" y2="{f(y)}"/>' for x, y in ring)
icon("Federation", "Servers round a hub, all linked: federation", gradient("#b07cff", "#5b21b6"),
     svg(f'<g stroke="#fff" stroke-opacity="0.6" stroke-width="34" stroke-linecap="round">{links}</g>'),
     svg(*(circle(x, y, 64) for x, y in ring)),
     svg(circle(512, 512, 100)))

# 2. Dot matrix: a display whose lit dots draw a speech bubble with someone typing in it.
rows = [
    ".XXXXX.",
    "X.....X",
    "X.XXX.X",
    "X.....X",
    ".XXXXX.",
    ".X.....",
    "X......",
]
dots = lambda lit: "".join(circle(200 + x * 104, 200 + y * 104, 36, "#4ade80" if lit else "#fff", 1 if lit else 0.14)
                           for y, row in enumerate(rows) for x, ch in enumerate(row) if (ch == "X") == lit)
icon("DotMatrix", "A dot-matrix display drawing a bubble, someone typing", gradient("#14181c", "#000000"),
     svg(dots(False)), svg(dots(True)))

# 3. Lattice: a matrix in the maths sense, brackets round a grid.
icon("Lattice", "A matrix in the maths sense: brackets round a grid", gradient("#34343a", "#16161a"),
     svg(stroke("M316 276 H252 V748 H316 M708 276 H772 V748 H708", 46)),
     svg(circle(436, 436, 42), circle(588, 436, 42), circle(436, 588, 42), circle(588, 588, 42)))

# 4. Smile: a friendly face whose smile is a bracket.
icon("Smile", "A friendly face whose smile is a bracket", gradient("#ffe36b", "#f6a821"),
     svg(circle(404, 404, 60, "#3d2a10"), circle(620, 404, 60, "#3d2a10")),
     svg(stroke("M300 568 V672 H724 V568", 80, "#3d2a10")),
     dark={0: "#f2f2f7", 1: "#f2f2f7"})

# 5. Pinwheel: three arcs turning round a centre.
arcs = "".join(stroke(f"M{f(a[0])} {f(a[1])} A250 250 0 0 1 {f(b[0])} {f(b[1])}", 100)
               for a, b in ((pt(512, 512, 250, s), pt(512, 512, 250, s + 82)) for s in (-90, 30, 150)))
icon("Pinwheel", "Three arcs turning round a centre", gradient("#3fe0b0", "#0b8a66"),
     svg(arcs), svg(circle(512, 512, 88)))


def write(d):
    path = os.path.join(RES, "Icons", f"{d['name']}.icon")
    shutil.rmtree(path, ignore_errors=True)
    os.makedirs(os.path.join(path, "Assets"))
    layers = []
    for i, body in enumerate(d["layers"]):
        open(os.path.join(path, "Assets", f"l{i}.svg"), "w").write(body)
        layer = {"image-name": f"l{i}.svg", "name": f"l{i}", "glass": i not in d["flat"]}
        if i in d["dark"]:
            layer["fill-specializations"] = [{"appearance": "dark", "value": {"solid": hexc(d["dark"][i])}}]
        layers.insert(0, layer)
    doc = {
        "fill": d["fill"],
        "groups": [{"layers": layers, "shadow": {"kind": "neutral", "opacity": 0.5},
                    "translucency": {"enabled": True, "value": 0.4}, "specular": True}],
        "supported-platforms": {"squares": "shared"},
    }
    open(os.path.join(path, "icon.json"), "w").write(json.dumps(doc, indent=2))
    return path


def render(path, out, rendition="Default", size=180):
    subprocess.run([ICTOOL, path, "--export-image", "--output-file", out, "--platform", "iOS", "--rendition", rendition,
                    "--width", str(size), "--height", str(size), "--scale", "1"], check=True, capture_output=True)


def preview(name, path):
    """A light and a dark picture of an icon, for the picker."""
    folder = os.path.join(RES, "Assets.xcassets", "Icons", f"{name}.imageset")
    os.makedirs(folder, exist_ok=True)
    render(path, os.path.join(folder, "light.png"), "Default")
    render(path, os.path.join(folder, "dark.png"), "Dark")
    json.dump({"images": [{"filename": "light.png", "idiom": "universal"},
                          {"appearances": [{"appearance": "luminosity", "value": "dark"}], "filename": "dark.png", "idiom": "universal"}],
               "info": {"author": "xcode", "version": 1}}, open(os.path.join(folder, "Contents.json"), "w"), indent=2)


if __name__ == "__main__":
    group = os.path.join(RES, "Assets.xcassets", "Icons")
    shutil.rmtree(group, ignore_errors=True)
    os.makedirs(group)
    json.dump({"info": {"author": "xcode", "version": 1}, "properties": {"provides-namespace": True}}, open(os.path.join(group, "Contents.json"), "w"), indent=2)
    preview("AppIcon", os.path.join(RES, "AppIcon.icon"))
    for d in ICONS:
        preview(d["name"], write(d))
        print(d["name"], "—", d["why"])
