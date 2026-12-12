// A tooltip for icon buttons: `use:tip={'Label'}` or `use:tip={{ text, side: 'right' }}`.
// One element on the body, positioned on hover, so scroll containers never clip it.

type Side = 'top' | 'bottom' | 'right';
type Arg = string | { text: string; side?: Side };

let el: HTMLDivElement | undefined;
let owner: HTMLElement | undefined;
let timer: ReturnType<typeof setTimeout> | undefined;
// Moving from one tooltip straight to the next shows it at once, as menubars do.
let warmUntil = 0;

function node() {
	if (!el) {
		el = document.createElement('div');
		el.setAttribute('role', 'tooltip');
		el.className =
			'floating tip pointer-events-none fixed z-[80] rounded-[14px] px-2.5 py-1 text-xs leading-5 font-medium whitespace-pre';
		document.body.append(el);
	}
	return el;
}

function show(target: HTMLElement, text: string, side: Side) {
	const t = node();
	t.textContent = text;
	const r = target.getBoundingClientRect();
	const w = t.offsetWidth;
	const h = t.offsetHeight;
	let x: number, y: number;
	if (side === 'right') {
		x = r.right + 8;
		y = r.top + r.height / 2 - h / 2;
	} else if (side === 'bottom') {
		x = r.left + r.width / 2 - w / 2;
		y = r.bottom + 6;
	} else {
		x = r.left + r.width / 2 - w / 2;
		y = r.top - h - 6;
	}
	t.style.left = `${Math.max(6, Math.min(x, innerWidth - w - 6))}px`;
	t.style.top = `${Math.max(6, y)}px`;
	t.dataset.side = side;
	t.dataset.shown = '';
}

function hide() {
	owner = undefined;
	clearTimeout(timer);
	if (el && 'shown' in el.dataset) {
		delete el.dataset.shown;
		warmUntil = performance.now() + 400;
	}
}

/** A long press on a reaction reveals its senders without also toggling it. */
export function showHeldTip(event: MouseEvent, text: string) {
	event.preventDefault();
	event.stopPropagation();
	hide();
	owner = event.currentTarget as HTMLElement;
	show(owner, text, 'top');
	timer = setTimeout(hide, 3000);
}

export function tip(target: HTMLElement, arg: Arg) {
	let current = arg;
	const leave = (event: PointerEvent) => {
		if (event.pointerType !== 'touch' && owner === target) hide();
	};
	const enter = (event: PointerEvent) => {
		if (event.pointerType === 'touch') return;
		const { text, side = 'top' } = typeof current === 'string' ? { text: current } : current;
		if (!text) return;
		clearTimeout(timer);
		owner = target;
		timer = setTimeout(() => show(target, text, side), performance.now() < warmUntil ? 0 : 350);
	};
	target.addEventListener('pointerenter', enter);
	target.addEventListener('pointerleave', leave);
	target.addEventListener('pointerdown', hide);
	if (!target.getAttribute('aria-label')) target.setAttribute('aria-label', typeof arg === 'string' ? arg : arg.text);
	return {
		update(next: Arg) {
			current = next;
		},
		destroy() {
			if (owner === target) hide();
			target.removeEventListener('pointerenter', enter);
			target.removeEventListener('pointerleave', leave);
			target.removeEventListener('pointerdown', hide);
		}
	};
}
