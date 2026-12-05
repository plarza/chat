// The web half of the tour: the same world, in Chrome, on a computer and on a phone, light and
// dark. At each stop it checks that what should be there is, runs the layout checks below on the
// page, and saves a screenshot and what it found, as the iPhone's tour does (ios/UITests).

import { mkdirSync, writeFileSync } from 'node:fs';
import type { Browser, Page } from '../../bench/node_modules/playwright-core';
import type { Entry, Report } from './sheet.ts';

/** Types into the chat list's search until its Messages section shows (the index fills after sign-in). */
async function searchMessages(p: Page, q: string) {
	const input = p.locator('aside [data-search] input');
	for (let i = 0; i < 20; i++) {
		await input.fill('');
		await input.fill(q);
		if (await p.getByText('Messages', { exact: true }).waitFor({ timeout: 1000 }).then(() => true, () => false)) return;
	}
}

interface Stop {
	name: string;
	kind?: 'page' | 'sheet' | 'menu' | 'dialog' | 'cover';
	/** Computer, phone, or both. */
	on?: 'desktop' | 'phone';
	go: (p: Page) => Promise<void>;
	expect?: string[];
	/** A check a label can't make: what's wrong, or nothing. */
	verify?: (p: Page) => Promise<string | undefined>;
}

const row = (p: Page, name: string) => p.locator('aside li button.row', { hasText: name }).first();
/**
 * The chat list loaded through: every row's last message is in (a row shows nothing while it's on its
 * way) and every picture on screen has arrived. The test homeserver is behind a slow link, so a
 * fixed wait photographed half-loaded lists. At most 20 s; what's still missing then is a finding.
 */
async function settled(p: Page) {
	await p
		.waitForFunction(
			() => {
				const rows = [...document.querySelectorAll('aside li button.row')];
				if (!rows.length) return false;
				const previews = rows.every((r) => {
					const lines = r.querySelectorAll('.truncate');
					return (lines[lines.length - 1]?.textContent ?? '').trim() !== '';
				});
				const pictures = [...document.images].filter((i) => i.getBoundingClientRect().width > 0).every((i) => i.complete && i.naturalWidth > 0);
				return previews && pictures;
			},
			undefined,
			{ timeout: 20_000, polling: 250 }
		)
		.catch(() => {});
}
async function open(p: Page, name: string) {
	await row(p, name).click();
	await p.locator(`section[aria-label^="${name.slice(0, 20)}"]`).first().waitFor({ timeout: 15_000 });
	await p.waitForTimeout(900);
}
const header = (p: Page) => p.locator('section[aria-label] header').first();
const photo = new URL('fixtures/photo.jpg', import.meta.url).pathname;
const video = new URL('fixtures/video.mov', import.meta.url).pathname;
/** The tour's photo, in quiet-room's composer. */
async function attach(p: Page) {
	await open(p, 'quiet-room');
	await p.locator('section[aria-label] input[type=file]').first().setInputFiles(photo);
	await p.getByRole('button', { name: 'About photo.jpg' }).waitFor({ timeout: 5000 });
}
/** Whether Remove metadata was on in the sheet before attachment-original sent. */
const originalChoices = new WeakMap<Page, boolean>();

async function send(p: Page) {
	await p.locator('section[aria-label]').getByRole('button', { name: 'Send' }).click();
	// Off the composer: the emoji button takes Send's place under the pointer, and its tooltip with it.
	await p.mouse.move((p.viewportSize()?.width ?? 800) / 2, 1);
	// Made small, uploaded and sent: it shows in the chat once it's on the server.
	await p.locator('section[aria-label] img[alt]').last().waitFor({ timeout: 30_000 }).catch(() => {});
	// Sent: nothing left drawn as still going.
	await p.waitForFunction(() => !document.querySelector('section[aria-label] .opacity-55'), undefined, { timeout: 30_000 }).catch(() => {});
	await p.waitForTimeout(1000);
}
/** What's still drawn as sending, a while after it was sent. */
async function unsent(p: Page) {
	return (await p.locator('section[aria-label] .opacity-55').count()) ? 'still sending 30 s after Send' : undefined;
}
async function settings(p: Page) {
	await p.getByRole('button', { name: /^Settings/ }).first().click();
	await p.waitForTimeout(500);
}
async function section(p: Page, name: string) {
	await settings(p);
	await p.locator('nav[aria-label="Settings sections"] button', { hasText: name }).first().click();
	await p.waitForTimeout(600);
}

const STOPS: Stop[] = [
	{ name: 'chats', go: async () => {}, expect: ['paradoxes', 'category-theory-café', 'Bookshelf', 'Bartholomew Featherstonehaugh-Worthington III'] },
	{ name: 'chats-search', go: async (p) => { await p.locator('aside [data-search] input').fill('par'); await p.waitForTimeout(400); }, expect: ['paradoxes'] },
	{ name: 'chats-search-none', go: async (p) => { await p.locator('aside [data-search] input').fill('zzzz'); await p.waitForTimeout(400); }, expect: ['No results'] },
	// Messages from every chat, from this device's own index (filled in the background after sign-in).
	{ name: 'chats-search-messages', go: async (p) => { await searchMessages(p, 'Newcomb'); }, expect: ['Messages', 'Newcomb’s problem'] },
	{ name: 'search-open', go: async (p) => { await searchMessages(p, 'Newcomb'); await p.locator('aside li button', { hasText: 'Newcomb’s problem' }).first().click(); await p.waitForTimeout(800); }, expect: ['Box A has £1,000'] },
	{ name: 'chats-space', go: async (p) => { await p.getByRole('button', { name: 'Agora' }).first().click(); await p.waitForTimeout(500); }, expect: ['reading-group'] },
	{ name: 'chats-menu', kind: 'menu', on: 'desktop', go: async (p) => { await row(p, 'paradoxes').click({ button: 'right' }); await p.waitForTimeout(400); }, expect: ['Leave'] },
	{ name: 'room-group', go: (p) => open(p, 'paradoxes'), expect: ['one box, final answer', 'Fine. One box.'] },
	{ name: 'room-message-menu', kind: 'menu', on: 'desktop', go: async (p) => { await open(p, 'paradoxes'); await p.locator('section[aria-label]').getByText('I’d rather be rich than right').click({ button: 'right' }); await p.waitForTimeout(400); }, expect: ['Reply'] },
	{ name: 'room-writing', go: async (p) => { await open(p, 'paradoxes'); await p.locator('section[aria-label] [contenteditable], section[aria-label] textarea').first().fill('Sleeping Beauty is ⅓, and I can prove it'); }, expect: [] },
	{ name: 'room-emoji', kind: 'sheet', go: async (p) => { await open(p, 'paradoxes'); await p.getByRole('button', { name: 'Emoji' }).first().click(); await p.waitForTimeout(500); }, expect: ['Stickers'] },
	// Spotlight's order: the emoji called what was typed comes first, ahead of ones that only mention it.
	{ name: 'room-emoji-search', kind: 'sheet', go: async (p) => { await open(p, 'paradoxes'); await p.getByRole('button', { name: 'Emoji' }).first().click(); await p.getByPlaceholder('Search emoji').fill('fire'); await p.waitForTimeout(500); }, expect: [], verify: async (p) => {
		const first = await p.locator('[role=dialog] button.cell, [aria-label=Emoji] button.cell').evaluateAll((bs) => bs.filter((b) => b.textContent?.trim() && !b.getAttribute('aria-label')?.startsWith(':')).map((b) => b.getAttribute('aria-label'))[0]);
		return first === 'fire' ? undefined : `the first emoji for “fire” is ${first ?? 'nothing'}, not 🔥`;
	} },
	{ name: 'room-thread', go: async (p) => {
		await open(p, 'paradoxes');
		// The summary comes a moment after the chat opens. (Scrolling to look for it loaded older
		// history, and a timeline still moving can't be clicked.)
		const chip = p.locator('section[aria-label] button', { hasText: /\d+ repl(y|ies)/ }).first();
		await chip.waitFor({ state: 'attached', timeout: 15_000 }).catch(() => {
			// Seen on 2026-12-03: there on the first load after signing in, gone after any reload.
			throw new Error('Val’s message shows no thread summary (“4 replies”) after the app reloads');
		});
		await chip.scrollIntoViewIfNeeded();
		await chip.click();
		await p.waitForTimeout(800);
	}, expect: ['Gibbard and Harper'] },
	{ name: 'room-pinned', on: 'desktop', go: async (p) => { await open(p, 'general'); await header(p).getByRole('button', { name: 'Pinned messages' }).click(); await p.waitForTimeout(800); }, expect: ['Hausdorff dimension'] },
	{ name: 'room-members', on: 'desktop', go: async (p) => { await open(p, 'paradoxes'); await header(p).getByRole('button', { name: 'Members' }).click(); await p.waitForTimeout(800); }, expect: ['Mira'] },
	{ name: 'room-settings', go: async (p) => { await open(p, 'paradoxes'); if (await header(p).getByRole('button', { name: 'Room settings' }).isVisible()) await header(p).getByRole('button', { name: 'Room settings' }).click(); else { await header(p).getByRole('button', { name: 'More' }).click(); await p.getByRole('menuitem', { name: 'Settings' }).click(); } await p.waitForTimeout(800); }, expect: ['Puzzles that break your intuitions'] },
	{ name: 'room-search', on: 'desktop', go: async (p) => { await open(p, 'paradoxes'); await header(p).getByRole('button', { name: 'Search', exact: true }).click(); await p.getByPlaceholder('Search messages').fill('box'); await p.waitForTimeout(1200); }, expect: [] },
	{ name: 'room-photos', go: (p) => open(p, 'general'), expect: ['Lorenz attractor'] },
	{ name: 'media-viewer', kind: 'cover', go: async (p) => { await open(p, 'general'); await p.locator('section[aria-label] img[alt*="Lorenz"], section[aria-label] button:has(img)').last().click(); await p.waitForTimeout(800); } },
	{ name: 'room-dm', go: (p) => open(p, 'Bartholomew'), expect: ['reading-notes.md', 'Still on. Bring the planks.'] },
	{ name: 'room-empty', go: (p) => open(p, 'quiet-room'), expect: [] },
	{ name: 'room-undecryptable', go: (p) => open(p, 'secrets'), expect: [] },
	{ name: 'room-unread', go: (p) => open(p, 'The committee'), expect: [] },
	// Reading a chat reads its threads too: #paradoxes is unread by a reply in a thread alone.
	{
		name: 'chats-read',
		go: async (p) => {
			await open(p, 'paradoxes');
			await p.waitForTimeout(1500);
			// Away from it: to another chat on a computer, back to the list on a phone.
			if (await header(p).getByRole('button', { name: 'Back', exact: true }).isVisible()) await header(p).getByRole('button', { name: 'Back', exact: true }).click();
			else await open(p, 'quiet-room');
			// The list slides back in on a phone.
			await p.waitForTimeout(1000);
		},
		expect: ['paradoxes'],
		verify: async (p) => {
			// Its count sits at the end of its row.
			for (let i = 0; i < 16; i++) {
				const text = (await row(p, 'paradoxes').innerText()).trim();
				if (!/\d$/.test(text)) return;
				await p.waitForTimeout(500);
			}
			return `paradoxes still says it's unread after it was read: ${(await row(p, 'paradoxes').innerText()).replace(/\s+/g, ' ')}`;
		}
	},
	// A photo waiting to be sent, opened: what it says about itself, and how it goes.
	{ name: 'attachment-info', kind: 'sheet', go: async (p) => { await attach(p); await p.getByRole('button', { name: 'About photo.jpg' }).click(); await p.waitForTimeout(800); }, expect: ['Camera', 'iPhone 17 Pro', 'Original file', 'Remove metadata', 'Sent as'] },
	// Sent made small (checked on the server: AVIF, without its metadata).
	// A video, sent: made AV1 in the browser (the runner checks what reached the server).
	{ name: 'video-sent', go: async (p) => {
		await open(p, 'quiet-room');
		await p.locator('section[aria-label] input[type=file]').first().setInputFiles(video);
		await p.locator('section[aria-label]').getByRole('button', { name: 'Send' }).click();
		await p.mouse.move((p.viewportSize()?.width ?? 800) / 2, 1);
		await p.locator('section[aria-label] video').last().waitFor({ timeout: 60_000 }).catch(() => {});
		await p.waitForTimeout(3000);
	}, expect: [] },
	{ name: 'attachment-sent', go: async (p) => { await attach(p); await send(p); }, expect: [], verify: unsent },
	// Sent as the original, with its metadata taken out (checked on the server too).
	{
		name: 'attachment-original',
		go: async (p) => {
			await attach(p);
			await p.getByRole('button', { name: 'About photo.jpg' }).click();
			await p.getByRole('switch', { name: 'Original file' }).click();
			await p.getByRole('switch', { name: 'Remove metadata' }).click();
			await p.waitForTimeout(400);
			originalChoices.set(p, await p.getByRole('switch', { name: 'Remove metadata' }).isChecked());
			await p.keyboard.press('Escape');
			await p.waitForTimeout(400);
			await send(p);
		},
		expect: [],
		// The switches were on when it went (the server check says what arrived).
		verify: async (p) => (originalChoices.get(p) ? await unsent(p) : 'Remove metadata stayed off')
	},
	{ name: 'settings', go: settings, expect: ['Notifications', 'Appearance', 'Sign out'] },
	// The profile card under the pointer: its picture's ring is cut in the card's colour, over the banner and under it.
	{ name: 'settings-hover', on: 'desktop', go: async (p) => { await settings(p); await p.locator('button.profile .pic.over').waitFor({ timeout: 15_000 }).catch(() => {}); await p.locator('button.profile').hover(); await p.waitForTimeout(400); }, expect: ['Notifications'], verify: async (p) => {
		// The ring is over the banner: without one there's nothing to measure, and Jules has one.
		if (!(await p.locator('button.profile .pic.over').count())) return 'Jules’s banner never loaded on the profile card';
		const [card, ring] = await p.evaluate(() => [getComputedStyle(document.querySelector('button.profile')!).backgroundColor, getComputedStyle(document.querySelector('button.profile .pic')!).backgroundColor]);
		return card === ring && !/\/ 0\.\d|, 0\.\d+\)$/.test(card) ? undefined : `the picture's ring (${ring}) isn't the card's colour (${card}), or isn't solid`;
	} },
	{ name: 'settings-account', go: async (p) => { await settings(p); await p.locator('aside').getByText('Jules').first().click(); await p.waitForTimeout(600); }, expect: [] },
	...['Notifications', 'Appearance', 'Emoji', 'Security', 'Sessions'].map((s): Stop => ({ name: `settings-${s.toLowerCase()}`, go: (p) => section(p, s) })),
	{ name: 'settings-keyboard', on: 'desktop', go: (p) => section(p, 'Keyboard') }
];

/** Layout checks on the page: what anyone would call broken, measured. */
function lint() {
	const out: { rule: string; message: string; element: string; frame: number[][] }[] = [];
	const vw = innerWidth, vh = innerHeight;
	const describe = (e: Element) => `${e.tagName.toLowerCase()} “${(e.getAttribute('aria-label') || (e as HTMLElement).innerText || '').trim().slice(0, 60)}”`;
	const frame = (r: DOMRect) => [[Math.round(r.x), Math.round(r.y)], [Math.round(r.width), Math.round(r.height)]];
	// On screen, and not under something else (a list a phone's open room slides over).
	const visible = (e: Element) => {
		const s = getComputedStyle(e);
		const r = e.getBoundingClientRect();
		if (s.visibility === 'hidden' || s.display === 'none' || Number(s.opacity) <= 0.05 || r.width <= 1 || r.height <= 1) return false;
		if (r.bottom <= 0 || r.top >= vh || r.right <= 0 || r.left >= vw) return false;
		const x = Math.min(Math.max(r.left + r.width / 2, 1), vw - 1), y = Math.min(Math.max(r.top + r.height / 2, 1), vh - 1);
		const top = document.elementFromPoint(x, y);
		return !!top && (top === e || e.contains(top) || top.contains(e));
	};
	const scrollsX = (e: Element | null): boolean => {
		for (let p = e?.parentElement; p; p = p.parentElement) if (/(auto|scroll)/.test(getComputedStyle(p).overflowX) && p.scrollWidth > p.clientWidth) return true;
		return false;
	};
	const leaves = [...document.querySelectorAll('button, a, input, textarea, img, [role=button], [role=menuitem], p, span, h1, h2, h3, h4, label, time')].filter(
		(e) => visible(e) && (e.matches('button, a, input, textarea, img, [role=button], [role=menuitem]') || (e.children.length === 0 && (e as HTMLElement).innerText?.trim()))
	);
	for (const e of leaves) {
		const r = e.getBoundingClientRect();
		// Cut off by the window's edge, where nothing scrolls it back.
		if ((r.left < -0.5 || r.right > vw + 0.5) && r.right > 0 && r.left < vw && !scrollsX(e)) out.push({ rule: 'layout.offscreen', message: 'runs past the window’s edge', element: describe(e), frame: frame(r) });
		// Text cut off without an ellipsis to say so.
		if (e.children.length === 0 && (e as HTMLElement).innerText?.trim()) {
			const s = getComputedStyle(e);
			const el = e as HTMLElement;
			const clipX = el.scrollWidth > el.clientWidth + 1 && s.overflowX !== 'visible' && s.textOverflow !== 'ellipsis';
			const clipY = el.scrollHeight > el.clientHeight + 2 && s.overflowY !== 'visible' && s.webkitLineClamp === 'none' && s.overflowY !== 'auto' && s.overflowY !== 'scroll';
			if (clipX || clipY) out.push({ rule: 'layout.clipped', message: `text cut off ${clipX ? 'at the side' : 'at the bottom'} with no ellipsis`, element: describe(e), frame: frame(r) });
		}
		// Too small to hit with a finger (WCAG's 24px).
		// Words that are links in a line of text (a name, a mention) are exempt, as WCAG has them.
		const inline = e.children.length === 0 || [...e.children].every((c) => getComputedStyle(c).display === 'inline');
		// A field's label takes its taps too: the label is what's hit.
		const hit = (e.matches('input') && e.closest('label')?.getBoundingClientRect()) || r;
		if (matchMedia('(pointer: coarse)').matches && e.matches('button, a, input, [role=button]') && !(inline && !e.matches('input')) && (hit.width < 24 || hit.height < 24)) out.push({ rule: 'layout.target', message: `${Math.round(r.width)}×${Math.round(r.height)}px, under 24px`, element: describe(e), frame: frame(r) });
		if (e instanceof HTMLImageElement && e.complete && e.naturalWidth === 0 && e.src) out.push({ rule: 'content.image', message: 'image didn’t load', element: describe(e), frame: frame(r) });
	}
	// Siblings on top of each other, in the flow (overlays sit over things on purpose).
	for (const parent of new Set(leaves.map((l) => l.parentElement!))) {
		// One pulled over its neighbour by a negative margin is stacked on purpose (who's read it, faces overlapping).
		const stacked = (k: Element) => ['marginLeft', 'marginRight', 'marginTop'].some((m) => parseFloat(getComputedStyle(k)[m as 'marginLeft']) < 0);
		const kids = [...parent.children].filter((k) => leaves.includes(k) && !/absolute|fixed|sticky/.test(getComputedStyle(k).position) && !stacked(k));
		for (let i = 0; i < kids.length; i++)
			for (let j = i + 1; j < kids.length; j++) {
				const a = kids[i].getBoundingClientRect(), b = kids[j].getBoundingClientRect();
				const w = Math.min(a.right, b.right) - Math.max(a.left, b.left), h = Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top);
				if (w > 1 && h > 1) out.push({ rule: 'layout.overlap', message: `overlaps ${describe(kids[j])} by ${Math.round(w)}×${Math.round(h)}px`, element: describe(kids[i]), frame: frame(a) });
			}
	}
	return out.filter((f) => vh > 0 && f);
}

/** `world` gives each pass (computer or phone, light or dark) a homeserver of its own. */
export async function webTour(browser: Browser, app: string, world: (label: string) => Promise<string>, out: string) {
	mkdirSync(`${out}/web`, { recursive: true });
	const report: Report = { entries: [], failures: [] };
	const expects: Record<string, string[]> = {};
	const devices = { desktop: { viewport: { width: 1280, height: 820 }, deviceScaleFactor: 2 }, phone: { viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, hasTouch: true, isMobile: true } };
	// Two passes at a time, each its own world and browser context. All four at once, beside the
	// iPhone's simulators, was more than the Mac's ten cores (load ~78) and chats timed out loading.
	const passes = (Object.entries(devices) as [keyof typeof devices, (typeof devices)[keyof typeof devices]][]).flatMap(([device, opts]) => (['light', 'dark'] as const).map((theme) => ({ device, opts, theme })));
	let nextPass = 0;
	await Promise.all(
		Array.from({ length: 2 }, async () => {
		for (let k = nextPass++; k < passes.length; k = nextPass++) {
			const { device, opts, theme } = passes[k];
			const hs = await world(`web ${device}-${theme}`);
			const ctx = await browser.newContext({ ...opts, colorScheme: theme });
			const p = await ctx.newPage();
			const errors: string[] = [];
			p.on('pageerror', (e) => errors.push(e.message));
			p.on('console', (m) => m.type() === 'error' && errors.push(m.text()));
			// Signed in once per context: sign-in's own states, the first time.
			await p.goto(app);
			await p.evaluate((t) => localStorage.setItem('theme', t), theme);
			const shot = async (name: string, kind: string, expect: string[], verify?: Stop['verify']) => {
				const tag = `${device}-${theme}`;
				const entry: Entry = { name: `${name}`, theme: tag, kind, missing: [], findings: [], metrics: {} };
				// Given a moment to arrive: a chat's messages come in after it opens.
				for (const text of expect) if (!(await p.getByText(text, { exact: false }).first().waitFor({ state: 'visible', timeout: 5000 }).then(() => true, () => false))) entry.missing.push(text);
				const wrong = await verify?.(p).catch((e) => String(e).split('\n')[0]);
				if (wrong) entry.missing.push(wrong);
				// A phone has no pointer left hovering where it last tapped (Playwright's clicks are a mouse's).
				if (device === 'phone') await p.mouse.move(0, 0);
				// Settled: a screenshot or a check taken mid-slide sees what no one would.
				await p.waitForFunction(() => document.getAnimations().every((a) => a.playState !== 'running' || a.effect?.getComputedTiming().iterations === Infinity), undefined, { timeout: 3000 }).catch(() => {});
				await p.screenshot({ path: `${out}/web/${name}-${tag}.png` });
				entry.findings = (await p.evaluate(lint)) as Entry['findings'];
				for (const e of errors.splice(0)) entry.findings.push({ rule: 'console.error', message: e.slice(0, 300), element: '' });
				report.entries.push(entry);
				expects[name] = expect;
				// Written as it goes, so the critic can start on what's there.
				writeFileSync(`${out}/web/report.json`, JSON.stringify(report, null, 2));
				writeFileSync(`${out}/web/expect.json`, JSON.stringify(expects, null, 2));
			};
			await p.getByRole('button', { name: /Continue/ }).waitFor({ timeout: 30_000 });
			await shot('sign-in', 'page', ['Continue']);
			const server = p.locator('input').first();
			await server.fill(hs);
			await p.getByRole('button', { name: /Continue/ }).click();
			await p.getByLabel('Username').waitFor({ timeout: 20_000 });
			await p.getByLabel('Username').fill('jules');
			await p.getByLabel('Password').fill('not-the-password');
			await p.getByLabel('Password').press('Enter');
			await p.waitForTimeout(2000);
			await shot('sign-in-refused', 'page', []);
			await p.getByLabel('Password').fill('bench-password');
			await p.getByLabel('Password').press('Enter');
			await row(p, 'Bartholomew').waitFor({ timeout: 90_000 });
			await settled(p);
			for (const stop of STOPS) {
				if (stop.on && stop.on !== device) continue;
				if (process.env.TOUR_ONLY && !process.env.TOUR_ONLY.split(',').some((o) => stop.name.includes(o))) continue;
				// Each stop from every chat, as the app opens: nothing carried over from the last stop.
				await p.evaluate(() => ['ui.place', 'ui.lastRoom'].forEach((k) => localStorage.removeItem(k)));
				await p.goto(app);
				await row(p, 'paradoxes').waitFor({ timeout: 60_000 });
				await settled(p);
				try {
					await stop.go(p);
					await p.waitForTimeout(500);
				} catch (e) {
					report.failures.push(`${stop.name}-${device}-${theme}: couldn’t get there: ${String(e).split('\n')[0]}`);
				}
				await shot(stop.name, stop.kind ?? 'page', stop.expect ?? [], stop.verify);
			}
			await ctx.close();
		}
		})
	);
	writeFileSync(`${out}/web/report.json`, JSON.stringify(report, null, 2));
	writeFileSync(`${out}/web/expect.json`, JSON.stringify(expects, null, 2));
	return report;
}
