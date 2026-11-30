#!/usr/bin/env python3
"""The picker's emoji, from the web app's own data (emojibase), so both offer the same in the same
order: scripts/emoji.py writes Chat/Resources/emoji.json. Needs `bun install` at the repo's root."""
import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(HERE, "../../node_modules/emojibase-data/en")
compact = json.load(open(os.path.join(DATA, "compact.json")))
codes = json.load(open(os.path.join(DATA, "shortcodes/github.json")))
out = []
for e in sorted((e for e in compact if e.get("group") is not None and e["group"] != 2), key=lambda e: (e["group"], e.get("order", 0))):
    sc = codes.get(e["hexcode"], [])
    out.append({"u": e["unicode"], "g": e["group"], "l": e["label"], "t": [sc] if isinstance(sc, str) else sc, "k": e.get("tags", [])})
path = os.path.join(HERE, "../Chat/Resources/emoji.json")
json.dump(out, open(path, "w"), ensure_ascii=False, separators=(",", ":"))
print(len(out), "emoji")
