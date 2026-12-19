#!/usr/bin/env bun
// The web app's themes (src/app.css) and colour palettes (src/lib/client/theme.svelte.ts) as Swift,
// so the app looks the same as the web: `bun ios/scripts/themes.ts` after changing either.
import { mkdirSync } from "node:fs";
import { dirname, join, relative } from "node:path";

const ROOT = join(import.meta.dir, "..", "..");
const css = await Bun.file(join(ROOT, "src/app.css")).text();
const ts = await Bun.file(join(ROOT, "src/lib/client/theme.svelte.ts")).text();

const KEYS = [
  "main",
  "raised",
  "float",
  "sunken",
  "hover",
  "active",
  "line",
  "line-strong",
  "fg",
  "muted",
  "subtle",
  "accent",
  "accent-fg",
  "mention",
  "danger",
  "success",
  "warning",
  "mine",
  "mine-fg",
];

/** Rounds halves to the even neighbour, as Python's round() does. */
function roundHalfEven(x: number): number {
  const r = Math.round(x);
  return Math.abs(x % 1) === 0.5 && r % 2 !== 0 ? r - 1 : r;
}

function oklchToRgb(l: number, c: number, h: number): number[] {
  const rad = (h * Math.PI) / 180;
  const [a, b] = [c * Math.cos(rad), c * Math.sin(rad)];
  const l_ = l + 0.3963377774 * a + 0.2158037573 * b;
  const m_ = l - 0.1055613458 * a - 0.0638541728 * b;
  const s_ = l - 0.0894841775 * a - 1.291485548 * b;
  const [l3, m3, s3] = [l_ ** 3, m_ ** 3, s_ ** 3];
  const r = 4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3;
  const g = -1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3;
  const bl = -0.0041960863 * l3 - 0.7034186147 * m3 + 1.707614701 * s3;
  const enc = (x: number) =>
    255 *
    (x <= 0.0031308 ? 12.92 * x : 1.055 * Math.max(x, 0) ** (1 / 2.4) - 0.055);
  return [r, g, bl].map((v) =>
    Math.max(0, Math.min(255, roundHalfEven(enc(v)))),
  );
}

/** A CSS colour as [r, g, b, a] in 0...255 / 0...1. */
function parse(value: string): [number, number, number, number] {
  const v = value.trim();
  if (v.startsWith("#")) {
    let h = v.slice(1);
    if (h.length === 3) h = [...h].map((c) => c + c).join("");
    return [
      parseInt(h.slice(0, 2), 16),
      parseInt(h.slice(2, 4), 16),
      parseInt(h.slice(4, 6), 16),
      1,
    ];
  }
  let m = v.match(
    /^rgb\(\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)(?:\s*\/\s*([\d.]+))?\s*\)/,
  );
  if (m)
    return [
      Math.trunc(+m[1]!),
      Math.trunc(+m[2]!),
      Math.trunc(+m[3]!),
      m[4] ? +m[4] : 1,
    ];
  m = v.match(
    /^oklch\(\s*([\d.]+)\s+([\d.]+)\s+([\d.]+)(?:\s*\/\s*([\d.]+))?\s*\)/,
  );
  if (m) {
    const [r, g, b] = oklchToRgb(+m[1]!, +m[2]!, +m[3]!) as [
      number,
      number,
      number,
    ];
    return [r, g, b, m[4] ? +m[4] : 1];
  }
  throw new Error(v);
}

type Props = Record<string, string>;

/** Every theme block for one mode: {id: {key: value}}, the default first. */
function blocks(prefix: string): Record<string, Props> {
  const out: Record<string, Props> = {};
  for (const [, sel, body] of css.matchAll(
    /^(:root(?:\[data-(?:light|dark)='[a-z]+'\])?) \{\n(.*?)^\}/gms,
  )) {
    const props: Props = {};
    for (const [, k, v] of body!.matchAll(
      new RegExp(`--${prefix}-([a-z-]+):\\s*([^;]+);`, "g"),
    ))
      props[k!] = v!;
    if (!Object.keys(props).length) continue;
    const m = sel!.match(/\[data-(light|dark)='([a-z]+)'\]/);
    Object.assign((out[m ? m[2]! : "default"] ??= {}), props);
  }
  return out;
}

function theme(props: Props, base: Props): Props {
  const t = { ...base, ...props };
  t["accent-fg"] ??= "#ffffff";
  t.mine ??= t.fg!;
  t["mine-fg"] ??= t.main!;
  return t;
}

/** Python's format(a, "g"): six significant digits, no trailing zeros. */
function general(a: number): string {
  const [mantissa, exp] = a.toExponential(5).split("e") as [string, string];
  const e = Number(exp);
  const trim = (s: string) => (s.includes(".") ? s.replace(/\.?0+$/, "") : s);
  if (e < -4 || e >= 6)
    return `${trim(mantissa)}e${e < 0 ? "-" : "+"}${String(Math.abs(e)).padStart(2, "0")}`;
  return trim(a.toFixed(Math.max(0, 5 - e)));
}

function swiftColor(v: string): string {
  const [r, g, b, a] = parse(v);
  return `C(${r}, ${g}, ${b}` + (a < 1 ? `, ${general(a)})` : ")");
}

function emit(
  mode: string,
  defs: Record<string, Props>,
  names: [string, string][],
): string {
  const base = defs.default!;
  const lines: string[] = [];
  for (const [tid, name] of names) {
    if (!(tid in defs) && tid !== "default") continue;
    const t = theme(defs[tid] ?? {}, base);
    const args = KEYS.map(
      (k) =>
        `${k.replace(/-(.)/g, (_, c: string) => c.toUpperCase())}: ${swiftColor(t[k]!)}`,
    ).join(", ");
    lines.push(
      `        Theme(id: "${tid}", name: "${name}", dark: ${mode === "dark"}, ${args}),`,
    );
  }
  return lines.join("\n");
}

function names(name: string): [string, string][] {
  const body = ts.match(
    new RegExp(`export const ${name} = \\[(.*?)\\] as const;`, "s"),
  )![1]!;
  return [...body.matchAll(/\{ id: '([a-z]+)', name: '([^']+)'/g)].map((m) => [
    m[1]!,
    m[2]!,
  ]);
}

const light = blocks("l");
const dark = blocks("d");
// OLED and the rest only override some keys: each is the default plus its own.
const palettes = [
  ...ts.matchAll(/'(light|dark):([a-z]+)': pal\(\[([^\]]+)\]\)/g),
];
const defaultDark = ts.match(/const DEFAULT_DARK = pal\(\[([^\]]+)\]\)/)![1]!;
const slots = ts.match(/const SLOTS = \[([^\]]+)\]/)![1]!;
const slotIds = [...slots.matchAll(/'([a-z]+)'/g)].map((m) => m[1]!);
const slotNames = Object.fromEntries(
  [
    ...ts
      .match(/const NAMES[^{]*\{([^}]+)\}/)![1]!
      .matchAll(/(\w+): '([A-Za-z]+)'/g),
  ].map((m) => [m[1]!, m[2]!]),
);

const paletteLine = (key: string, hexes: string) =>
  `        "${key}": [` +
  [...hexes.matchAll(/'(#[0-9a-f]{6})'/g)].map((m) => `"${m[1]}"`).join(", ") +
  "],";

const palLines = palettes.map(([, m, i, h]) => paletteLine(`${m}:${i}`, h!));
palLines.push(paletteLine("dark:default", defaultDark));
palLines.push(paletteLine("dark:oled", defaultDark));

const out = `// Generated by ios/scripts/themes.ts from src/app.css and src/lib/client/theme.svelte.ts.
// Don't edit: change the web app's themes and run the script.

import SwiftUI

extension Theme {
    static let light: [Theme] = [
${emit("light", light, names("LIGHT_THEMES"))}
    ]
    static let dark: [Theme] = [
${emit("dark", dark, names("DARK_THEMES"))}
    ]
}

extension Palette {
    /// The thirteen places every theme fills, in order.
    static let slots: [(id: String, name: String)] = [${slotIds.map((s) => `("${s}", "${slotNames[s]}")`).join(", ")}]
    /// Each theme's colours for the places, as \`mode:id\`.
    static let byTheme: [String: [String]] = [
${palLines.join("\n")}
    ]
}
`;
const dest = join(
  import.meta.dir,
  "..",
  "Chat",
  "UI",
  "Themes.generated.swift",
);
mkdirSync(dirname(dest), { recursive: true });
await Bun.write(dest, out);
console.log("wrote", relative(process.cwd(), dest));
