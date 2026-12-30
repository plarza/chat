// What the engine's web.js finds beside it: what C asks of the page (host.js), the account's engine (engine.ts), and C that can wait (system.c).
import * as own from './host.js';
import * as engine from './engine.ts';
import { calling } from './call.ts';
import { host as filing, http } from './files.ts';
export { key, wasi } from './host.js';

/** Built for the tests: their made-up account is in the C. */
declare const FAKE: boolean;
type Core = Record<string, any> & { memory: WebAssembly.Memory };
const { Suspending, promising } = WebAssembly as any;
let rest = 0;                                                 // where the page's own stack begins
const stacks: number[] = [], parked = new Map<number, (() => void)[]>();
let run: ((work: number) => Promise<void>) | undefined;
const calls: Record<string, (...a: any[]) => Promise<any>> = {};
const away = (core: Core) => { core.__stack_pointer.value = rest; core.web_be(0); };
/** An import C waits for. By the time it goes on, others were at it: C puts its own stack back (system.c, WAITS). */
const waits = (core: () => Core, f: (...a: any[]) => any) => new Suspending((...a: any[]) => { const p = f(...a); away(core()); return p; });
const later = new MessageChannel(), soon: (() => void)[] = [];
later.port1.onmessage = () => soon.shift()?.();
const next = () => new Promise<void>((r) => { soon.push(r); later.port2.postMessage(0); });

const wakes = (at: number) => { const all = parked.get(at); parked.delete(at); all?.forEach((f) => f()); };
const park = (at: number, ms: number) => new Promise<void>((r) => {
	let timer: ReturnType<typeof setTimeout> | undefined;
	const done = () => { clearTimeout(timer); r(); };
	parked.get(at)?.push(done) ?? parked.set(at, [done]);
	if (ms >= 0) timer = setTimeout(() => { const all = parked.get(at), i = all?.indexOf(done) ?? -1; if (i >= 0) all!.splice(i, 1); r(); }, ms);
});

export const begin = async () => (FAKE ? own.begin() : own.account(await engine.signedIn()));
let starts: () => void;
/** The app is open, and nothing is drawn yet. */
export const ready = () => starts();
export const busy = (core: Core) => !!core.web_busy();
export const free = async (core: Core) => { while (core.web_busy()) await next(); };
/** Calls C on a stack of its own, so that it may wait. */
export function enter(core: Core, name: string, ...a: any[]) {
	rest ||= core.__stack_pointer.value;
	const f = (calls[name] ??= promising(core[name])), stack = stacks.pop() ?? core.web_stack();
	core.__stack_pointer.value = stack;
	core.web_be(1);
	const p = f(...a);
	away(core);
	return p.finally(() => { away(core); stacks.push(stack); });
}

/** A file that was pasted: true, it goes with what is written. */
export const file = (f: File) => (drops?.([f]), true);
let drops: ((all: File[]) => void) | undefined;
export function host(at: { core: () => Core; text: (p: number) => string; wake: () => void; photoPut: (slot: number, source: any, w: number, h: number) => void }) {
	const { core, wake } = at, its = filing(at);
	drops = its.drops;
	if (!FAKE) engine.notices(its.notice);
	const calls = calling((room) => { const p = room ? its.words(room) : 0; core().web_calls(p); if (p) core().web_free(p); wake(); });
	let asked = false, timer: ReturnType<typeof setTimeout> | undefined, due = Infinity;
	const work = () => {
		asked = false;
		const c = core(), until = performance.now() + 6;
		rest ||= c.__stack_pointer.value;
		run ??= promising(c.web_run);
		for (let w; performance.now() < until && (w = c.web_next()); ) {
			const stack = stacks.pop() ?? c.web_stack();
			c.__stack_pointer.value = stack;
			const p = run!(w);
			away(c);
			p.then(() => { away(c); stacks.push(stack); wake(); });
			if (performance.now() >= until) ask();
		}
		wake();
	};
	const ask = () => { if (!asked) { asked = true; void next().then(work); } };
	// Light or dark, as the system is; and the browser's way back takes one step in here.
	const light = matchMedia('(prefers-color-scheme: light)'), looks = () => { core().web_dark(!light.matches); wake(); };
	let kept = false;
	const keeps = () => { if (!kept && core().web_depth() > 0) history.pushState({}, ''), kept = true; };
	addEventListener('popstate', () => { kept = false; if (core().web_depth() > 0) core().web_key(27, false), wake(), keeps(); });
	light.addEventListener('change', looks);
	starts = () => { looks(); for (const e of ['pointerup', 'keyup']) addEventListener(e, () => setTimeout(keeps, 64)); };
	return {
		...own.host(at), ...its.imports, call: (room: number, joins: number) => void calls.begins(at.text(room), !!joins), call_at: calls.at, ...(FAKE ? {} : engine.host(at)),
		soon: (ms: number) => {
			if (ms <= 1) return ask();
			const when = performance.now() + ms;
			if (when >= due) return;
			clearTimeout(timer);
			due = when;
			timer = setTimeout(() => { due = Infinity; ask(); }, ms);
		},
		park: waits(core, park), unpark: wakes, rest: waits(core, next), http: waits(core, http(core, at.text)), read: waits(core, FAKE ? () => 0 : engine.read(core, at.text)),
	};
}
