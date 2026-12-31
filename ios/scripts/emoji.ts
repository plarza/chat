#!/usr/bin/env bun
// All the app knows of emoji, as one file it reads where it lies (core/emoji.bin, laid into the app by core/meaning.c, which says how it is read): every emoji in the web
// app's groups and order, from the same data (emojibase), its names, its skin tones, and which words mean what its words mean (scripts/emoji-meaning.json, from
// scripts/emoji-meaning.swift). What would be the same work at every start is done here: folding, where words begin, which word is which.
//
//   bun ios/scripts/emoji.ts [emojibase-data/en]        needs `bun install` at the repo's root, or where that data is
import { join } from "node:path";

type Emoji = { unicode: string; label: string; hexcode: string; group?: number; order?: number; tags?: string[]; skins?: Emoji[] };
const ROOT = join(import.meta.dir, "../..");
const DATA = process.argv[2] ?? join(ROOT, "node_modules/emojibase-data/en");
const compact: Emoji[] = await Bun.file(join(DATA, "compact.json")).json();
const codes: Record<string, string | string[]> = await Bun.file(join(DATA, "shortcodes/github.json")).json();
const meaning: { words: string[]; near: Record<string, number[]>; rows: Record<string, number> } = await Bun.file(join(ROOT, "scripts/emoji-meaning.json")).json();

// As meaning.c folds what is typed: without accents, small, and with plain quotes and dashes.
const fold = (s: string) => s.normalize("NFD").replace(/\p{M}/gu, "").toLowerCase().replace(/[‘’]/g, "'").replace(/[“”]/g, '"').replace(/[–—]/g, "-");
const STOP = new Set(["with", "and", "the", "for", "of", "on", "in", "a", "an", "to", "emoji", "emojis"]);
const words = (s: string) => fold(s).split(/\P{L}+/u).filter((w) => w && !STOP.has(w));

const encoder = new TextEncoder();
const pool: Uint8Array[] = [], pooled = new Map<string, number>();
let poolSize = 0;
function text(s: string) {
  let at = pooled.get(s);
  if (at === undefined) {
    const b = encoder.encode(s + "\0");
    pooled.set(s, (at = poolSize));
    pool.push(b);
    poolSize += b.length;
  }
  return at;
}

// A name, and a bit for each byte of it that begins a word: after what is no letter or number, or a capital after a small letter.
const names: { at: number; length: number; starts: bigint }[] = [], named = new Map<string, number>();
function name(original: string) {
  const folded = fold(original);
  let starts = 0n, before = " ", at = 0;
  [...folded].forEach((c, i) => {
    const o = [...original], alnum = /[\p{L}\p{N}]/u;
    if (alnum.test(c) && (!alnum.test(before) || (/[A-Z]/.test(o[i] ?? "") && /[a-z]/.test(o[i - 1] ?? "")))) starts |= 1n << BigInt(at);
    before = c;
    at += encoder.encode(c).length;
  });
  if (at > 64) throw new Error(`too long: ${original}`);
  const key = `${folded}|${starts}`;
  let i = named.get(key);
  if (i === undefined) named.set(key, (i = names.push({ at: text(folded), length: at, starts }) - 1));
  return i;
}

const index = new Map<string, number>();
meaning.words.forEach((w, i) => index.has(fold(w)) || index.set(fold(w), i));
const own = new Set<string>(), known = new Set<string>(index.keys());
const near = new Map<string, number[]>();
for (const [w, pairs] of Object.entries(meaning.near)) {
  known.add(fold(w));
  near.set(fold(w), [...(near.get(fold(w)) ?? []), ...pairs]);
}

const nameRefs: number[] = [], wordRefs: number[] = [], skinRefs: number[] = [];
const all = compact
  .filter((e) => e.group != null && e.group !== 2)
  .sort((a, b) => a.group! - b.group! || (a.order ?? 0) - (b.order ?? 0))
  .map((e) => {
    const label = e.label.replace(/^flag: /, "");             // a flag by its country: by its initials "flag: Ireland" was "fire"
    const sc = codes[e.hexcode] ?? [];
    const every = [label, ...(typeof sc === "string" ? [sc] : sc).map((c) => c.replaceAll("_", " ")), ...(e.tags ?? [])];
    for (const n of every) for (const w of words(n)) own.add(w), known.add(w);
    const refs = [...new Set(every.map(name))];
    const means = [...new Set(words([label, ...(e.tags ?? [])].join(" ")).filter((w) => w.length >= 3))].map((w) => index.get(w)).filter((i) => i !== undefined);
    // Of two people: the five who are alike first, then each skin of the first with the others of the second.
    const tones = (s: Emoji) => s.hexcode.match(/1F3F[B-F]/g) ?? [];
    const alike = (s: Emoji) => new Set(tones(s)).size === 1;
    const skins = (e.skins ?? []).toSorted((a, b) => Number(alike(b)) - Number(alike(a)) || (tones(a).join() < tones(b).join() ? -1 : 1)).map((s) => text(s.unicode));
    const out = { text: text(e.unicode), label: text(e.label), group: e.group!, row: meaning.rows[e.unicode.replaceAll("\uFE0F", "")] ?? 11, names: nameRefs.length, words: wordRefs.length, skins: skinRefs.length, n: [refs.length, means.length, skins.length] };
    nameRefs.push(...refs);
    wordRefs.push(...means);
    skinRefs.push(...skins);
    return out;
  });
const sorted = [...known].sort((a, b) => Buffer.compare(Buffer.from(a), Buffer.from(b)));
const nearTo: number[] = [], nearFar: number[] = [];

// ---- written out: a head of where each part begins and how much there is of it, then the parts, each at a multiple of 8
const parts: { bytes: Uint8Array; count: number }[] = [];
function part(count: number, size: number, put: (v: DataView, at: number, i: number) => void) {
  const bytes = new Uint8Array(count * size), v = new DataView(bytes.buffer);
  for (let i = 0; i < count; i++) put(v, i * size, i);
  parts.push({ bytes, count });
}
const u16 = (list: number[]) => part(list.length, 2, (v, at, i) => v.setUint16(at, list[i], true));
part(all.length, 28, (v, at, i) => {
  const e = all[i];
  [e.text, e.label, e.names, e.words, e.skins].forEach((n, k) => v.setUint32(at + k * 4, n, true));
  [...e.n, e.group, e.row].forEach((n, k) => v.setUint8(at + 20 + k, n));
});
part(names.length, 16, (v, at, i) => {
  v.setUint32(at, names[i].at, true);
  v.setUint32(at + 4, names[i].length, true);
  v.setBigUint64(at + 8, names[i].starts, true);
});
u16(nameRefs);
u16(wordRefs);
part(skinRefs.length, 4, (v, at, i) => v.setUint32(at, skinRefs[i], true));
part(sorted.length + 1, 12, (v, at, i) => {                   // one more than there are: where the last one's near words end
  const w = sorted[i];
  v.setUint32(at + 4, nearTo.length, true);
  if (w === undefined) return;
  v.setUint32(at, text(w), true);
  v.setUint16(at + 8, index.get(w) ?? 0xffff, true);
  v.setUint8(at + 10, own.has(w) ? 1 : 0);
  v.setUint8(at + 11, encoder.encode(w).length);
  const pairs = near.get(w) ?? [];
  for (let k = 0; k + 1 < pairs.length; k += 2) nearTo.push(pairs[k]), nearFar.push(pairs[k + 1]);
});
u16(nearTo);
part(nearFar.length, 1, (v, at, i) => v.setUint8(at, nearFar[i]));
parts.push({ bytes: Buffer.concat(pool), count: poolSize });

const round = (n: number) => (n + 7) & ~7;
const head = round(8 + parts.length * 8);
const file = new Uint8Array(parts.reduce((n, p) => n + round(p.bytes.length), head)), v = new DataView(file.buffer);
v.setUint32(0, 0x316a6d65, true);                             // "emj1"
v.setUint32(4, meaning.words.length, true);
parts.reduce((at, p, i) => {
  v.setUint32(8 + i * 8, at, true);
  v.setUint32(12 + i * 8, p.count, true);
  file.set(p.bytes, at);
  return at + round(p.bytes.length);
}, head);
await Bun.write(join(import.meta.dir, "../core/emoji.bin"), file);
console.log(`${all.length} emoji, ${names.length} names, ${sorted.length} words, ${nearTo.length} near, ${file.length >> 10} KB`);
console.log(parts.map((p) => p.bytes.length >> 10).join(" "));
