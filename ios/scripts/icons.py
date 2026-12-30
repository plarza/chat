#!/usr/bin/env python3
"""The app's icons, as Icon Composer documents (.icon): rounded square pixels, as glass, on a gradient.

    scripts/icons.py

This file is the one source of every Chat icon. It writes the main icon (Chunky) to
Chat/Resources/AppIcon.icon and the others to Chat/Resources/Icons/<Name>.icon, where Xcode builds
them as alternate app icons, and renders each with Icon Composer's ictool into Pictures/<Name>.png
for the picker in Settings (ui/looks.c). Chunky also goes to the README and the web app: its Home Screen icon, and
its favicon, the pixels alone. Xcode runs this before each build: nothing is drawn or written unless
an icon changed, so a build leaves git clean.
"""
import json
import os
import shutil
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(HERE, "../Chat/Resources")
ROOT = os.path.join(HERE, "../..")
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
CHUNKY = dict(rows=[".XXX.", "XXXXX", "XXXXX", ".XXX.", "XX..."], top="#b07cff", bottom="#6a2ed8")
ICONS = [
    # The main icon: a speech bubble in a few big pixels.
    dict(name="Chunky", fill=gradient(CHUNKY["top"], CHUNKY["bottom"]), dark="#e2d4ff", layer=pixels(CHUNKY["rows"], width=560)),
    # A matrix, the maths sense: brackets round four dots.
    dict(name="Lattice", fill=gradient("#34343a", "#16161a"), dark="#f2f2f7",
         layer=pixels(["XX.....XX", "X.......X", "X..X.X..X", "X.......X", "X..X.X..X", "X.......X", "XX.....XX"])),
    # A smile in a few big pixels: two eyes, the corners up, the mouth between. No empty rows, so
    # the face sits in the middle of the icon.
    dict(name="Smile", fill=gradient("#ffe36b", "#f6a821"), dark="#f2f2f7",
         layer=pixels([".X.X.", ".....", "X...X", ".XXX."], colour="#3d2a10", width=780, height=780)),
]


def put(path, data):
    """Writes the file only when it changes, and says whether it did."""
    data = data if isinstance(data, bytes) else data.encode()
    if os.path.exists(path) and open(path, "rb").read() == data:
        return False
    os.makedirs(os.path.dirname(path), exist_ok=True)
    open(path + ".new", "wb").write(data)
    os.replace(path + ".new", path)
    return True


def write(icon, path):
    """The document; whether it is another than it was."""
    drawn = put(os.path.join(path, "Assets", "pixels.svg"), icon["layer"])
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
    return put(os.path.join(path, "icon.json"), json.dumps(doc, indent=2)) or drawn


def render(path, out, changed, size=264, square=False):
    """The icon as the Home Screen draws it; `square` runs its background out into the corners, for a
    Home Screen that rounds it itself. Drawn again only when the icon is another one: it takes a while,
    and each version of Xcode draws it a little differently."""
    if not changed and os.path.exists(out):
        return
    with tempfile.TemporaryDirectory() as tmp:
        big, small = os.path.join(tmp, "icon.png"), os.path.join(tmp, "out.png")
        subprocess.run([ICTOOL, path, "--export-image", "--output-file", big, "--platform", "iOS", "--rendition", "Default",
                        "--width", "1024", "--height", "1024", "--scale", "1"], check=True, capture_output=True)
        if square:
            top, bottom = (subprocess.run(["magick", big, "-format", f"%[hex:p{{512,{y}}}]", "info:"], check=True,
                                          capture_output=True, text=True).stdout for y in (40, 984))
            subprocess.run(["magick", "-size", "1024x1024", f"gradient:#{top}-#{bottom}", big, "-composite", "-alpha", "off", big], check=True)
        # Stripped, ictool's renders come out the same every time.
        subprocess.run(["magick", big, "-resize", f"{size}x{size}", "-strip", "-depth", "8", small], check=True)
        put(out, open(small, "rb").read())


def favicon(rows, top, bottom):
    """The pixels alone, in the icon's gradient, on nothing."""
    pitch = 100 / max(len(rows), len(rows[0]))
    side = pitch * 0.826
    rects = "".join(f'<rect x="{x * pitch + (pitch - side) / 2:.2f}" y="{y * pitch + (pitch - side) / 2:.2f}" width="{side:.2f}" '
                    f'height="{side:.2f}" rx="{side * 0.26:.2f}"/>' for y, row in enumerate(rows) for x, ch in enumerate(row) if ch == "X")
    return ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1">'
            f'<stop offset="0" stop-color="{top}"/><stop offset="1" stop-color="{bottom}"/></linearGradient></defs>'
            f'<g fill="url(#g)">{rects}</g></svg>\n')


def preview(name, path, changed):
    """The icon in its own colours, for the picker and the sign-in screen (the same in dark mode:
    each icon is shown as it is, not as the dark Home Screen draws it). Sharp at 88pt @3x."""
    render(path, os.path.join(RES, "Pictures", f"{name}.png"), changed)


if __name__ == "__main__":
    group = os.path.join(RES, "Pictures")
    names = [icon["name"] for icon in ICONS]
    # An icon no longer listed goes, from the app and the picker.
    for folder, suffix in ((os.path.join(RES, "Icons"), ".icon"), (group, ".png")):
        for entry in os.listdir(folder) if os.path.isdir(folder) else []:
            if entry.endswith(suffix) and entry[:-len(suffix)] not in names[1:] + ([names[0]] if suffix == ".png" else []):
                gone = os.path.join(folder, entry)
                shutil.rmtree(gone) if os.path.isdir(gone) else os.remove(gone)
    for i, icon in enumerate(ICONS):
        path = os.path.join(RES, "AppIcon.icon") if i == 0 else os.path.join(RES, "Icons", f"{icon['name']}.icon")
        changed = write(icon, path)
        preview(icon["name"], path, changed)
        if i == 0:
            render(path, os.path.join(ROOT, "docs/icon.png"), changed, size=512)
            render(path, os.path.join(ROOT, "static/apple-touch-icon.png"), changed, size=180, square=True)
    put(os.path.join(ROOT, "static/favicon.svg"), favicon(**CHUNKY))
