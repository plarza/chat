// Every emoji there is, from those who say what they are: Unicode's own list, in the order and groups of a keyboard, CLDR's English names and keywords, and the names
// GitHub (and with it most chats) has for them. Kept in .deps/unicode, each by its sum: a new Unicode is another number and other sums here.
//   bun scripts/emoji.ts      as JSON, for emoji-meaning.swift
import { mkdir } from 'node:fs/promises';
import { join } from 'node:path';

const UNICODE = '18.0.0', CLDR = 'release-49-1', FROM = {
	list: [`https://unicode.org/Public/${UNICODE}/emoji/emoji-test.txt`, '8f3735cda1f92a779d78af67cf86066bb1f07143dc22f2ac29394d9bc57ab21a'],
	names: [`https://raw.githubusercontent.com/unicode-org/cldr/${CLDR}/common/annotations/en.xml`, '14d0e9bb5003c085250df4ac7bd7ba1e26d92e74174d7a3a2f42dc16e07fb155'],
	more: [`https://raw.githubusercontent.com/unicode-org/cldr/${CLDR}/common/annotationsDerived/en.xml`, 'a4a6c1a4c341d94179cb116623c5f44c47400a5bc55da483423ef7430ecf622e'],
	codes: ['https://raw.githubusercontent.com/github/gemoji/v4.1.0/db/emoji.json', 'b174ae2aeb321b52f64adb9ff412f966a7f338839d780784dd15dcad702c2dd6']
} as const;
async function text(of: keyof typeof FROM) {
	const [url, sum] = FROM[of], folder = join(import.meta.dir, '../.deps/unicode'), at = Bun.file(join(folder, sum));
	if (await at.exists()) return at.text();
	const r = await fetch(url), b = await r.arrayBuffer();
	if (!r.ok || new Bun.CryptoHasher('sha256').update(b).digest('hex') !== sum) throw new Error(`${url} isn't what it was`);
	await mkdir(folder, { recursive: true }), await Bun.write(at, b);
	return new TextDecoder().decode(b);
}

/** `group`: 0 to 9, as Unicode has them (2 is what others are made of). `skins`: the same in other skins, in Unicode's order. */
export interface Emoji { text: string; label: string; group: number; words: string[]; codes: string[]; skins: string[] }
/** Without the sign that asks for colour, which CLDR leaves out and GitHub sometimes. */
const bare = (s: string) => s.replaceAll('\uFE0F', ''), TONE = /[\u{1F3FB}-\u{1F3FF}]/gu;
/** A country's flag is its two letters: AU finds 🇦🇺. */
const country = (s: string) => (/^[\u{1F1E6}-\u{1F1FF}]{2}$/u.test(s) ? [[...s].map((c) => String.fromCharCode(c.codePointAt(0)! - 0x1f1e6 + 65)).join('')] : []);
export async function emojis(): Promise<Emoji[]> {
	const [list, names, more, codes] = await Promise.all([text('list'), text('names'), text('more'), text('codes')]);
	const label = new Map<string, string>(), words = new Map<string, string[]>(), called = new Map<string, string[]>((JSON.parse(codes) as { emoji: string; aliases: string[] }[]).map((e) => [bare(e.emoji), e.aliases.toSorted()]));
	const plain = (s: string) => s.replace(/&(amp|lt|gt|quot|apos);/g, (_, n: string) => ({ amp: '&', lt: '<', gt: '>', quot: '"', apos: "'" })[n]!);
	for (const [, of, name, says] of (names + more).matchAll(/<annotation cp="([^"]+)"( type="tts")?>([^<]*)</g)) name ? label.set(of, plain(says)) : words.set(of, says.split('|').map((s) => plain(s).trim()));
	const all: Emoji[] = [], by = new Map<string, Emoji>();
	let group = -1;
	for (const line of list.split('\n')) {
		if (line.startsWith('# group: ')) group++;
		const code = /^([\dA-F ]+?) *; fully-qualified/.exec(line)?.[1];
		if (!code) continue;
		const text = String.fromCodePoint(...code.split(' ').map((c) => parseInt(c, 16))), key = bare(text), own = by.get(key.replace(TONE, ''));
		// Two people of other skins are written as two, joined, where the two alike are one sign: CLDR's name says whose they are.
		const of = own ?? (TONE.test(text) ? all.findLast((e) => e.label === label.get(key)?.replace(/:.*/, '')) : undefined);
		TONE.lastIndex = 0;
		if (of) { of.skins.push(text); continue; }
		const e = { text, label: label.get(key) ?? '', group, words: [...country(key), ...(words.get(key) ?? []).filter((w) => w !== label.get(key))], codes: called.get(key) ?? [], skins: [] };
		if (!e.label) throw new Error(`${text} has no name`);
		all.push(e), by.set(key, e);
	}
	return all;
}
if (import.meta.main) console.log(JSON.stringify(await emojis()));
