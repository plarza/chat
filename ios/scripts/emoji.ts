#!/usr/bin/env bun
// The picker's emoji, from the web app's own data (emojibase), so both offer the same in the same
// order: `bun ios/scripts/emoji.ts` writes Chat/Resources/emoji.json. Needs `bun install` at the repo's root.
import { join } from "node:path";

type Emoji = {
  unicode: string;
  label: string;
  hexcode: string;
  group?: number;
  order?: number;
  tags?: string[];
};
const DATA = join(import.meta.dir, "../../node_modules/emojibase-data/en");
const compact: Emoji[] = await Bun.file(join(DATA, "compact.json")).json();
const codes: Record<string, string | string[]> = await Bun.file(
  join(DATA, "shortcodes/github.json"),
).json();
const out = compact
  .filter((e) => e.group != null && e.group !== 2)
  .sort((a, b) => a.group! - b.group! || (a.order ?? 0) - (b.order ?? 0))
  .map((e) => {
    const sc = codes[e.hexcode] ?? [];
    return {
      u: e.unicode,
      g: e.group,
      l: e.label,
      t: typeof sc === "string" ? [sc] : sc,
      k: e.tags ?? [],
    };
  });
await Bun.write(
  join(import.meta.dir, "../Chat/Resources/emoji.json"),
  JSON.stringify(out),
);
console.log(out.length, "emoji");
