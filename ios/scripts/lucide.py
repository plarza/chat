#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["picosvg==0.22.3"]
# ///
"""The app's icons, from the web app's copy of Lucide, as symbols (Assets.xcassets/Lucide).

    scripts/lucide.py

Takes every icon the Swift names (any word in quotes that is one), so add one by
using it and run this again. A name ending in -fill is the icon filled in. Needs `bun install`.
"""
import json
import pathlib
import re
import shutil

from picosvg.svg import SVG

IOS = pathlib.Path(__file__).resolve().parent.parent
SET = json.loads((IOS.parent / "node_modules/@iconify-json/lucide/icons.json").read_text())
OUT = IOS / "Chat/Resources/Assets.xcassets/Lucide"
# Lucide's 24-unit square, in a symbol 100 points high: as large as the system's own round ones.
SCALE, BASE, CAP = 5.0, 1126.0, 1055.541


def body(name):
    if name in SET["icons"]:
        return SET["icons"][name]["body"]
    return body(SET["aliases"][name]["parent"]) if name in SET.get("aliases", {}) else None


def main():
    # A word in quotes that happens to be an icon's name only costs a small file.
    words = set()
    for f in (IOS / "Chat").rglob("*.swift"):
        words |= set(re.findall(r'"([a-z0-9]+(?:-[a-z0-9]+)*)"', f.read_text()))
        for line in f.read_text().splitlines():
            for n in re.findall(r'\bicon: "([^"]+)"', line):
                if not body(n.removesuffix("-fill")):
                    raise SystemExit(f"{f.name}: Lucide has no icon named {n}")
    names = sorted(n for n in words if body(n.removesuffix("-fill")))
    shutil.rmtree(OUT, ignore_errors=True)
    OUT.mkdir()
    (OUT / "Contents.json").write_text(json.dumps({"info": {"author": "xcode", "version": 1}, "properties": {"provides-namespace": True}}, indent=2) + "\n")
    for n in names:
        art = body(n.removesuffix("-fill")).replace("currentColor", "#000")
        if n.endswith("-fill"):
            art = art.replace('fill="none"', 'fill="#000"')
        pico = SVG.fromstring(f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24">{art}</svg>').topicosvg()
        mid = (BASE + CAP) / 2
        x, y, w = 1400.0, mid - 12 * SCALE, 24 * SCALE
        paths = "".join(f'<path d="{s.as_path().d}" transform="matrix({SCALE} 0 0 {SCALE} {x} {y:.3f})"/>' for s in pico.shapes())
        d = OUT / f"{n}.symbolset"
        d.mkdir()
        (d / f"{n}.svg").write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" width="3300" height="2200">'
            '<g id="Notes"><rect id="artboard" x="0" y="0" width="3300" height="2200" style="fill:white;opacity:1"/>'
            '<text id="template-version" x="3036" y="1933">Template v.3.0</text></g><g id="Guides">'
            + "".join(f'<line id="Baseline-{s}" x1="263" x2="3036" y1="{BASE + o}" y2="{BASE + o}" style="stroke:#27AAE1"/>'
                      f'<line id="Capline-{s}" x1="263" x2="3036" y1="{CAP + o}" y2="{CAP + o}" style="stroke:#27AAE1"/>' for s, o in (("S", -430), ("M", 0), ("L", 430)))
            + f'<line id="left-margin-Regular-M" x1="{x}" x2="{x}" y1="1030" y2="1150"/>'
            f'<line id="right-margin-Regular-M" x1="{x + w}" x2="{x + w}" y1="1030" y2="1150"/></g>'
            f'<g id="Symbols"><g id="Regular-M">{paths}</g></g></svg>\n')
        (d / "Contents.json").write_text(json.dumps({"info": {"author": "xcode", "version": 1}, "symbols": [{"filename": f"{n}.svg", "idiom": "universal"}]}, indent=2) + "\n")
    print(f"{len(names)} icons: {' '.join(names)}")


main()
