// A tooltip for icon buttons: `use:tip={'Label'}` or `use:tip={{ text, side: 'right' }}`.
// One element on the body, positioned on hover, so scroll containers never clip it.

type Side = 'top' | 'bottom' | 'right';
type Arg = string | { text: string; side?: Side };

let el: HTMLDivElement | undefined;
let timer: ReturnType<typeof setTimeout> | undefined;

function node() {
	if (!el) {
		el = document.createElement('div');
		el.setAttribute('role', 'tooltip');
		el.className =
			'floating pointer-events-none fixed z-[80] rounded-md px-2 py-1 text-xs leading-5 font-medium whitespace-pre opacity-0 transition-opacity duration-100';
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
	t.style.opacity = '1';
}

function hide() {
	clearTimeout(timer);
	if (el) el.style.opacity = '0';
}

export function tip(target: HTMLElement, arg: Arg) {
	let current = arg;
	const enter = () => {
		const { text, side = 'top' } = typeof current === 'string' ? { text: current } : current;
		if (!text) return;
		clearTimeout(timer);
		timer = setTimeout(() => show(target, text, side), 350);
	};
	target.addEventListener('pointerenter', enter);
	target.addEventListener('pointerleave', hide);
	target.addEventListener('pointerdown', hide);
	if (!target.getAttribute('aria-label')) target.setAttribute('aria-label', typeof arg === 'string' ? arg : arg.text);
	return {
		update(next: Arg) {
			current = next;
		},
		destroy() {
			hide();
			target.removeEventListener('pointerenter', enter);
			target.removeEventListener('pointerleave', hide);
			target.removeEventListener('pointerdown', hide);
		}
	};
}
