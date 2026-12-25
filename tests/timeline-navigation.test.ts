import { expect, test } from 'bun:test';
import { page, serve } from './support';

const app = serve();

// Feed the real room screen a deterministic /context response. The first page
// is too short to center the hit. Both subsequent pages arrive in one commit.
async function openHistory(update = false) {
	await page.goto(app);
	await page.locator('aside [data-room-key] button.row', { hasText: 'paradoxes' }).first().click();
	await page.waitForSelector('article[data-event-id]');
	await page.evaluate(async (update) => {
		const { TimelineView } = await import('/src/lib/client/timeline.svelte.ts' as string);
		const { prefs } = await import('/src/lib/client/prefs.svelte.ts' as string);
		prefs.showUpdates = false;
		const { ui } = await import('/src/lib/client/state.svelte.ts' as string);
		const proto = TimelineView.prototype;
		const accept = proto.accept;
		const batch = (a: number, b: number) => Array.from({ length: b - a }, (_, k) => {
			const n = a + k;
			return {
				kind: 'event', id: 'e' + n, eventId: '$' + n, ts: Date.UTC(2012, 0, 1) + n * 30000,
				senderId: '@a:test', senderName: 'A', reactions: [], readBy: [],
				content: update && n === 0 ? { type: 'notice', update: true, text: 'Ancient change' }
					: { type: 'text', kind: 'text', body: n + ' history '.repeat(n % 7 === 0 ? 50 : 1) }
			};
		});
		proto.accept = function(state: object) {
			if (this.threadRoot !== 'at:$0') return accept.call(this, state);
			const publish = (a: number, b: number) => accept.call(this, { ...state, pagination: 'start', items: batch(a, b) });
			publish(-1, 2);
			Object.assign(window, { grow: () => publish(-1500, 1500), prepend: () => publish(-1700, 1500) });
		};
		ui.jump(ui.roomId, '$0');
	}, update);
	await page.getByText('Jump to present', { exact: true }).first().waitFor({ state: 'attached', timeout: 3000 });
}

test('a decade-old hit stays centered as history and row heights change, until the reader moves', async () => {
	await openHistory();
	const result = await page.evaluate(async () => {
		const box = document.querySelector<HTMLElement>('[data-timeline] .aza-scroller')!;
		// Of what the header and the composer leave to see.
		const middle = (box: HTMLElement) => {
			const cover = document.querySelector<HTMLElement>('[data-timeline] [data-inset]')!, r = box.getBoundingClientRect();
			return r.top + cover.offsetTop + (r.height - cover.offsetTop - cover.offsetHeight) / 2;
		};
		const settle = async () => {
			for (let i = 0; i < 6; i++) await new Promise(requestAnimationFrame);
		};
		const drift = () => {
			const hit = box.querySelector('[data-event-id="$0"]')?.getBoundingClientRect();
			return hit ? Math.abs(hit.top + hit.height / 2 - middle(box)) : Infinity;
		};
		await settle();
		(window as any).grow();
		await settle();
		const afterPages = drift();
		const previous = box.querySelector<HTMLElement>('[data-row="e-1"]');
		if (previous) previous.style.paddingBottom = '360px';
		await settle();
		return [afterPages, drift()];
	});
	console.log('history center error (px)', result);
	expect(Math.max(...result)).toBeLessThan(2);
}, 90_000);

test('rapid scrollbar reversals paint messages on every frame and prepending preserves the reading position', async () => {
	await openHistory();
	const result = await page.evaluate(async () => {
		const box = document.querySelector<HTMLElement>('[data-timeline] .aza-scroller')!;
		const frame = () => new Promise(requestAnimationFrame);
		(window as any).grow();
		for (let i = 0; i < 6; i++) await frame();
		const top = box.getBoundingClientRect().top;
		const at = (y: number) => [...box.querySelectorAll<HTMLElement>('[data-row]')].find(node => {
			const rect = node.getBoundingClientRect();
			return rect.top <= y && rect.bottom > y;
		});
		let blank = 0;
		for (let i = 0; i < 24; i++) {
			box.scrollTop = (box.scrollHeight - box.clientHeight) * (0.1 + (i * 17 % 23) / 29);
			await frame();
			if (!at(top + box.clientHeight / 2)) blank++;
		}
		for (let i = 0; i < 6; i++) await frame();
		const anchor = at(top + 1)!;
		const before = anchor.getBoundingClientRect().top;
		(window as any).prepend();
		for (let i = 0; i < 6; i++) await frame();
		return { blank, drift: anchor.isConnected ? Math.abs(anchor.getBoundingClientRect().top - before) : Infinity };
	});
	console.log('fast scroll', result);
	expect(result.blank).toBe(0);
	expect(result.drift).toBeLessThan(2);
}, 90_000);

test('a directly requested update survives hidden chat updates', async () => {
	await openHistory(true);
	await page.getByText('Ancient change').waitFor({ timeout: 2000 });
}, 90_000);

test('the newest jump wins across a resize, a manual scroll and a return to live', async () => {
	await openHistory();
	const ids = await page.evaluate(async () => {
		const { ui } = await import('/src/lib/client/state.svelte.ts' as string);
		const box = document.querySelector<HTMLElement>('[data-timeline] .aza-scroller')!;
		// Of what the header and the composer leave to see.
		const middle = (box: HTMLElement) => {
			const cover = document.querySelector<HTMLElement>('[data-timeline] [data-inset]')!, r = box.getBoundingClientRect();
			return r.top + cover.offsetTop + (r.height - cover.offsetTop - cover.offsetHeight) / 2;
		};
		const settle = async () => {
			for (let i = 0; i < 5; i++) await new Promise(requestAnimationFrame);
		};
		const center = () => {
			const rect = box.getBoundingClientRect();
			const column = box.querySelector('[data-row]')!.getBoundingClientRect();
			const el = document.elementFromPoint(column.x + column.width / 2, middle(box));
			return el?.closest('[data-row]')?.getAttribute('data-row');
		};
		(window as any).grow();
		await settle();
		ui.jump(ui.roomId, '$-1100');
		await new Promise(requestAnimationFrame);
		ui.jump(ui.roomId, '$1234');
		box.style.width = '80%';
		await settle();
		const landed = center();
		// As a wheel does: until there's input, a jump is still being held to.
		box.dispatchEvent(new WheelEvent('wheel', { deltaY: -1400 }));
		box.scrollTop -= 1400;
		await settle();
		const reading = center();
		(window as any).prepend();
		await settle();
		return [landed, reading, center()];
	});
	expect(ids[0]).toBe('e1234');
	expect(ids[1]).toBeTruthy();
	expect(ids[1]).not.toBe(ids[0]);
	expect(ids[1]).toBe(ids[2]);
	await page.getByText('Jump to present', { exact: true }).click();
	await page.locator('article', { hasText: 'Fine. One box.' }).first().waitFor({ timeout: 3000 });
	expect(await page.getByText('Jump to present', { exact: true }).count()).toBe(0);
}, 90_000);
