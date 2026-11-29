#!/usr/bin/env python3
"""The app's icons, as Icon Composer documents (.icon): rounded square pixels, as glass, on a gradient.

    scripts/icons.py

Writes the main icon (Chunky) to Chat/Resources/AppIcon.icon and the others to
Chat/Resources/Icons/<Name>.icon, where Xcode builds them as alternate app icons, and renders each
with Icon Composer's ictool into Assets.xcassets/Icons for the picker in Settings.
"""
import json
import os
import shutil
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "../Chat/Resources")
ICTOOL = "/Applications/Xcode.app/Contents/Applications/Icon Composer.app/Contents/Executables/ictool"


def f(v):
    return f"{v:.1f}"


def svg(*parts):
    return f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1024 1024">{"".join(parts)}</svg>'


def hexc(h):
    h = h.lstrip("#")
    r, g, b = (int(h[i:i + 2], 16) / 255 for i in (0, 2, 4))
    return f"srgb:{r:.5f},{g:.5f},{b:.5f},1.00000"


def gradient(top, bottom):
    return {"linear-gradient": [hexc(top), hexc(bottom)], "orientation": {"start": {"x": 0.5, "y": 0}, "stop": {"x": 0.5, "y": 1}}}


def pixels(rows, colour="#fff", width=620, height=620):
    """One layer of rounded square pixels where `rows` has an X, the grid centred: each pixel is
    0.826 of the pitch, its corners 0.26 of a pixel."""
    cols, n = len(rows[0]), len(rows)
    pitch = min(width / cols, height / n)
    side = pitch * 0.826
    x0, y0 = 512 - pitch * (cols - 1) / 2, 512 - pitch * (n - 1) / 2
    return svg("".join(f'<rect x="{f(x0 + x * pitch - side / 2)}" y="{f(y0 + y * pitch - side / 2)}" width="{f(side)}" height="{f(side)}" '
                       f'rx="{f(side * 0.26)}" fill="{colour}"/>'
                       for y, row in enumerate(rows) for x, ch in enumerate(row) if ch == "X"))


# Each icon: its name in the app, the background, the pixels, and their colour in dark mode (where
# the system's own tint of white pixels would be too dim).
ICONS = [
    # The main icon: a speech bubble in a few big pixels.
    dict(name="Chunky", fill=gradient("#b07cff", "#6a2ed8"), dark="#e2d4ff",
         layer=pixels([".XXX.", "XXXXX", "XXXXX", ".XXX.", "XX..."], width=560)),
    # The app's @, as a 7×7 pixel font draws it.
    dict(name="Chat", fill=gradient("#6f7bff", "#4651e6"), dark="#c9ceff",
         layer=pixels([".XXXXX.", "X.....X", "X.XXX.X", "X.X.X.X", "X.XXXXX", "X......", ".XXXXX."])),
    # A matrix, the maths sense: brackets round four dots.
    dict(name="Lattice", fill=gradient("#34343a", "#16161a"), dark="#f2f2f7",
         layer=pixels(["XX.....XX", "X.......X", "X..X.X..X", "X.......X", "X..X.X..X", "X.......X", "XX.....XX"])),
    # A smile in a few big pixels: two eyes, the corners up, the mouth between. No empty rows, so
    # the face sits in the middle of the icon.
    dict(name="Smile", fill=gradient("#ffe36b", "#f6a821"), dark="#f2f2f7",
         layer=pixels([".X.X.", ".....", "X...X", ".XXX."], colour="#3d2a10", width=780, height=780)),
]


def write(icon, path):
    shutil.rmtree(path, ignore_errors=True)
    os.makedirs(os.path.join(path, "Assets"))
    open(os.path.join(path, "Assets", "pixels.svg"), "w").write(icon["layer"])
    doc = {
        "fill": icon["fill"],
        "groups": [{
            "layers": [{"image-name": "pixels.svg", "name": "pixels", "glass": True,
                        "fill-specializations": [{"appearance": "dark", "value": {"solid": hexc(icon["dark"])}}]}],
            "shadow": {"kind": "neutral", "opacity": 0.5},
            "translucency": {"enabled": True, "value": 0.4},
            "specular": True,
        }],
        "supported-platforms": {"squares": "shared"},
    }
    open(os.path.join(path, "icon.json"), "w").write(json.dumps(doc, indent=2))


def render(path, out, rendition="Default", size=180):
    subprocess.run([ICTOOL, path, "--export-image", "--output-file", out, "--platform", "iOS", "--rendition", rendition,
                    "--width", str(size), "--height", str(size), "--scale", "1"], check=True, capture_output=True)


def preview(name, path):
    """The icon in its own colours, for the picker (the same in dark mode: the picker shows each
    icon as it is, not as the dark Home Screen draws it)."""
    folder = os.path.join(RES, "Assets.xcassets", "Icons", f"{name}.imageset")
    os.makedirs(folder, exist_ok=True)
    render(path, os.path.join(folder, "icon.png"))
    json.dump({"images": [{"filename": "icon.png", "idiom": "universal"}], "info": {"author": "xcode", "version": 1}},
              open(os.path.join(folder, "Contents.json"), "w"), indent=2)


if __name__ == "__main__":
    group = os.path.join(RES, "Assets.xcassets", "Icons")
    shutil.rmtree(group, ignore_errors=True)
    shutil.rmtree(os.path.join(RES, "Icons"), ignore_errors=True)
    os.makedirs(group)
    json.dump({"info": {"author": "xcode", "version": 1}, "properties": {"provides-namespace": True}}, open(os.path.join(group, "Contents.json"), "w"), indent=2)
    for i, icon in enumerate(ICONS):
        path = os.path.join(RES, "AppIcon.icon") if i == 0 else os.path.join(RES, "Icons", f"{icon['name']}.icon")
        write(icon, path)
        preview(icon["name"], path)
        print(icon["name"], "→", os.path.relpath(path, RES))
