// Touch gestures: swipe back, swipe a message to reply, double-tap to like, and long-press for
// the context menu. All listeners are passive except where noted, so scrolling never waits on
// the page; moving things is done with transforms, which the compositor animates.

import { haptic } from './device.ts';

/** The curve and length of iOS's navigation push and pop. */
const EASE = 'cubic-bezier(0.32, 0.72, 0, 1)';
export const DURATION = 420;

/** Anything a touch on should be left to: fields, and things that scroll sideways. */
function ownsHorizontal(target: EventTarget | null, stop: Element): boolean {
	for (let el = target as Element | null; el && el !== stop; el = el.parentElement) {
		if (el.matches('input, textarea, select, [contenteditable], [data-no-swipe]')) return true;
		if (el.scrollWidth > el.clientWidth + 1) {
			const x = getComputedStyle(el).overflowX;
			if (x === 'auto' || x === 'scroll') return true;
		}
	}
	return false;
}

interface Drag {
	/** -1 drags to the left, 1 to the right. */
	dir: -1 | 1;
	move(dx: number): void;
	end(dx: number, velocity: number, cancelled: boolean): void;
}

/**
 * Track one finger's horizontal drag in one direction. `begin` decides, when a touch starts,
 * whether this element wants it; the drag only starts once the finger has clearly moved
 * sideways in `dir`, so vertical scrolling is untouched.
 */
function horizontal(node: HTMLElement, begin: (e: TouchEvent) => Drag | undefined) {
	let drag: Drag | undefined;
	let state: 'pending' | 'active' | 'ignored' = 'ignored';
	let x0 = 0;
	let y0 = 0;
	let samples: { x: number; t: number }[] = [];

	// A browser cancellation or a second finger must unwind the visual
	// displacement without activating the action we were about to take.
	function cancel() {
		if (state === 'active') drag?.end(0, 0, true);
		state = 'ignored';
		drag = undefined;
	}
	function start(e: TouchEvent) {
		cancel();
		if (e.touches.length !== 1 || ownsHorizontal(e.target, node)) return;
		drag = begin(e);
		if (!drag) return;
		state = 'pending';
		x0 = e.touches[0].clientX;
		y0 = e.touches[0].clientY;
		samples = [{ x: x0, t: e.timeStamp }];
	}
	function move(e: TouchEvent) {
		if (state === 'ignored' || !drag) return;
		const t = e.touches[0];
		const dx = t.clientX - x0;
		const dy = t.clientY - y0;
		if (state === 'pending') {
			if (Math.abs(dx) < 8 && Math.abs(dy) < 8) return;
			if (Math.abs(dx) > Math.abs(dy) * 1.4 && Math.sign(dx) === drag.dir) state = 'active';
			else return void (state = 'ignored');
		}
		samples.push({ x: t.clientX, t: e.timeStamp });
		if (samples.length > 5) samples.shift();
		drag.move(dx);
	}
	function end(e: TouchEvent) {
		if (state !== 'active' || !drag) return void (state = 'ignored');
		state = 'ignored';
		const last = samples.at(-1)!;
		const first = samples.find((s) => last.t - s.t < 100) ?? samples[0];
		const velocity = last.t > first.t ? (last.x - first.x) / (last.t - first.t) : 0;
		const dx = (e.changedTouches[0]?.clientX ?? last.x) - x0;
		drag.end(dx, velocity, false);
		drag = undefined;
	}
	node.addEventListener('touchstart', start, { passive: true });
	node.addEventListener('touchmove', move, { passive: true });
	node.addEventListener('touchend', end, { passive: true });
	node.addEventListener('touchcancel', cancel, { passive: true });
	return () => {
		node.removeEventListener('touchstart', start);
		node.removeEventListener('touchmove', move);
		node.removeEventListener('touchend', end);
		node.removeEventListener('touchcancel', cancel);
	};
}

// ---------------------------------------------------------------------------------------------
// Swipe back
// ---------------------------------------------------------------------------------------------

interface SwipeBack {
	/** Whether a swipe goes back right now (a narrow screen, nothing above this layer). */
	enabled: () => boolean;
	/** Swiped far or fast enough: go back. Called once the layer has slid away. */
	onback: () => void;
	/** The layer underneath, which slides in from a little to the left as this one goes. */
	under?: () => HTMLElement | null | undefined;
}

/**
 * Swipe right anywhere on a layer to go back, as in iOS: the layer follows the finger, the one
 * beneath slides in behind it, and letting go finishes or cancels the swipe with the speed it had.
 */
export function swipeBack(node: HTMLElement, opts: SwipeBack) {
	let o = opts;
	let finish: ReturnType<typeof setTimeout> | undefined;
	let frame = 0;
	let reset: (() => void) | undefined;
	function interrupt() {
		clearTimeout(finish);
		cancelAnimationFrame(frame);
		reset?.();
		reset = undefined;
	}
	const destroy = horizontal(node, () => {
		if (!o.enabled()) return;
		interrupt();
		const under = o.under?.() ?? undefined;
		const width = node.getBoundingClientRect().width || innerWidth;
		const set = (x: number, animate: boolean) => {
			const p = Math.min(1, Math.max(0, x / width));
			const t = animate ? `transform ${DURATION}ms ${EASE}` : 'none';
			node.style.transition = t;
			node.style.transform = `translate3d(${x}px,0,0)`;
			if (under) {
				under.style.transition = t;
				under.style.transform = `translate3d(${-25 * (1 - p)}%,0,0)`;
				// Dimmed by a dark layer's opacity, not a filter: a filter on the whole list is
				// repainted every frame, opacity is the compositor's alone.
				if (scrim) {
					scrim.style.transition = animate ? `opacity ${DURATION}ms ${EASE}` : 'none';
					scrim.style.opacity = String(0.15 * (1 - p));
				}
			}
		};
		const scrim = under?.querySelector<HTMLElement>('[data-scrim]');
		const clear = () => {
			for (const el of [node, under, scrim]) {
				if (!el) continue;
				el.style.transition = el.style.transform = el.style.opacity = '';
			}
		};
		return {
			dir: 1,
			move: (dx) => set(Math.max(0, dx), false),
			end(dx, v) {
				reset = clear;
				const done = (dx > width * 0.4 && v > -0.3) || v > 0.5;
				set(done ? width : 0, true);
				finish = setTimeout(() => {
					if (done && o.enabled()) {
						haptic();
						o.onback();
					}
					// Let the layer's own classes take over again, without animating.
					frame = requestAnimationFrame(() => {
						clear();
						reset = undefined;
					});
				}, DURATION);
			}
		};
	});
	return {
		update(next: SwipeBack) {
			o = next;
		},
		destroy() {
			destroy();
			interrupt();
		}
	};
}

// ---------------------------------------------------------------------------------------------
// Messages: swipe left to reply, double-tap to like
// ---------------------------------------------------------------------------------------------

interface MessageGestures {
	/** The message's item id, from `data-item-id`; only messages with `data-can-reply` swipe. */
	reply: (itemId: string) => void;
	like: (itemId: string, x: number, y: number) => void;
}

const REPLY_AT = 64;

export function messageGestures(node: HTMLElement, opts: MessageGestures) {
	let o = opts;
	const destroySwipe = horizontal(node, (e) => {
		const article = (e.target as Element).closest<HTMLElement>('[data-item-id][data-can-reply]');
		if (!article || !node.contains(article)) return;
		let icon: HTMLElement | undefined;
		let armed = false;
		return {
			dir: -1,
			move(dx) {
				// Follows the finger, then resists past the point where letting go replies.
				const pull = -dx;
				const x = pull < REPLY_AT ? pull : REPLY_AT + (pull - REPLY_AT) * 0.25;
				article.style.transition = 'none';
				article.style.transform = `translate3d(${-x}px,0,0)`;
				if (!icon) {
					icon = document.createElement('span');
					icon.className = 'swipe-reply';
					icon.innerHTML = '<span class="icon-[lucide--reply] size-[18px]"></span>';
					article.append(icon);
				}
				const p = Math.min(1, x / REPLY_AT);
				icon.style.opacity = String(p);
				icon.style.transform = `translate3d(${x}px,-50%,0) scale(${0.6 + 0.4 * p})`;
				const now = x >= REPLY_AT;
				if (now !== armed) {
					armed = now;
					icon.dataset.armed = now ? '1' : '';
					if (now) haptic();
				}
			},
			end(_dx, _v, cancelled) {
				article.style.transition = `transform 380ms ${EASE}`;
				article.style.transform = '';
				const i = icon;
				if (i) {
					i.style.transition = `opacity 200ms, transform 380ms ${EASE}`;
					i.style.opacity = '0';
					i.style.transform = 'translate3d(0,-50%,0) scale(0.6)';
					setTimeout(() => i.remove(), 400);
				}
				if (armed && !cancelled) o.reply(article.dataset.itemId!);
			}
		};
	});

	// Double tap: two quick taps in the same place on the same message, not on a control.
	let last: { id: string; x: number; y: number; t: number } | undefined;
	let down: { x: number; y: number; t: number } | undefined;
	function resetTaps() { last = down = undefined; }
	function tstart(e: TouchEvent) {
		if (e.touches.length !== 1) return resetTaps();
		down = { x: e.touches[0].clientX, y: e.touches[0].clientY, t: e.timeStamp };
	}
	function tend(e: TouchEvent) {
		const t = e.changedTouches[0];
		if (!down || !t) return;
		const tap = e.timeStamp - down.t < 300 && Math.hypot(t.clientX - down.x, t.clientY - down.y) < 10;
		down = undefined;
		if (!tap) return void (last = undefined);
		const target = e.target as Element;
		const article = target.closest<HTMLElement>('[data-item-id][data-can-react]');
		if (!article || target.closest('a, button, img, video, audio, input, textarea, [data-mx-spoiler], .pill')) return void (last = undefined);
		const id = article.dataset.itemId!;
		if (last && last.id === id && e.timeStamp - last.t < 320 && Math.hypot(t.clientX - last.x, t.clientY - last.y) < 40) {
			last = undefined;
			// No zoom, no second click.
			if (e.cancelable) e.preventDefault();
			o.like(id, t.clientX, t.clientY);
			return;
		}
		last = { id, x: t.clientX, y: t.clientY, t: e.timeStamp };
	}
	node.addEventListener('touchstart', tstart, { passive: true });
	// Not passive: the second tap's click is cancelled.
	node.addEventListener('touchend', tend);
	node.addEventListener('touchcancel', resetTaps, { passive: true });

	return {
		update(next: MessageGestures) {
			o = next;
		},
		destroy() {
			destroySwipe();
			node.removeEventListener('touchstart', tstart);
			node.removeEventListener('touchend', tend);
			node.removeEventListener('touchcancel', resetTaps);
		}
	};
}

/** A heart that pops where a message was double-tapped. */
export function burst(x: number, y: number, emoji = '❤️') {
	const el = document.createElement('span');
	el.className = 'like-burst';
	el.textContent = emoji;
	el.style.left = `${x}px`;
	el.style.top = `${y}px`;
	document.body.append(el);
	el.addEventListener('animationend', () => el.remove(), { once: true });
}

// ---------------------------------------------------------------------------------------------
// Long press: the context menu, as a right-click opens it on a computer
// ---------------------------------------------------------------------------------------------

/**
 * Holding a finger still on something sends it a `contextmenu` event, so everything with a
 * context menu (messages, rooms, spaces, members) gets one on a phone too. If a menu opened,
 * the tap that would follow lifting the finger is cancelled.
 */
export function installLongPress() {
	let timer: ReturnType<typeof setTimeout> | undefined;
	let start: { x: number; y: number; target: Element } | undefined;
	let opened = false;
	let pressed: HTMLElement | undefined;
	let highlight: ReturnType<typeof setTimeout> | undefined;

	const cancel = () => {
		clearTimeout(timer);
		clearTimeout(highlight);
		timer = undefined;
		start = undefined;
		pressed?.classList.remove('pressing');
		pressed = undefined;
	};

	document.addEventListener(
		'touchstart',
		(e) => {
			cancel();
			opened = false;
			const target = e.target as Element;
			if (e.touches.length !== 1 || target.closest('input, textarea, select, [contenteditable], dialog[open] [role=menu]')) return;
			const t = e.touches[0];
			start = { x: t.clientX, y: t.clientY, target };
			// The thing being held sinks a little, as iOS does before its menu opens.
			pressed = target.closest<HTMLElement>('[data-item-id], li > button.row, [data-press]') ?? undefined;
			if (pressed) highlight = setTimeout(() => pressed?.classList.add('pressing'), 120);
			timer = setTimeout(() => {
				if (!start) return;
				const ev = new MouseEvent('contextmenu', { bubbles: true, cancelable: true, clientX: start.x, clientY: start.y });
				const s = start;
				cancel();
				s.target.dispatchEvent(ev);
				if (ev.defaultPrevented) {
					opened = true;
					haptic();
				}
			}, 450);
		},
		{ passive: true }
	);
	document.addEventListener(
		'touchmove',
		(e) => {
			const t = e.touches[0];
			if (start && t && Math.hypot(t.clientX - start.x, t.clientY - start.y) > 10) cancel();
		},
		{ passive: true }
	);
	document.addEventListener('touchend', (e) => {
		cancel();
		if (opened && e.cancelable) e.preventDefault();
		opened = false;
	});
	document.addEventListener('touchcancel', cancel, { passive: true });
	// Scrolling also ends a press.
	document.addEventListener('scroll', cancel, { passive: true, capture: true });
}

/** Slide a pushed layer away to the right, as Back does in iOS, then close it. */
export function slideAway(el: HTMLElement | null | undefined, done: () => void) {
	if (!el || !matchMedia('(max-width: 767px)').matches) return done();
	el.style.transition = `transform ${DURATION - 60}ms ${EASE}`;
	el.style.transform = 'translate3d(100%,0,0)';
	setTimeout(done, DURATION - 60);
}
