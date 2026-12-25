// What the worker itself says, beside the engine: the session, desktop notifications and calls.
// Its values are JSON; the engine's are rows, and pass through untouched.

import type { Source } from '#store/serve';

type Handler = (arg: any, tab: string) => unknown;
/** Requests the worker answers itself, or adds something to. */
export const methods = new Map<string, Handler>();
export function handle(method: string, fn: Handler) {
	methods.set(method, fn);
}

const encoder = new TextEncoder();

/** A topic the worker speaks on. `kept`: a watcher starts with the latest value; otherwise with nothing. */
class Topic {
	private watchers = new Set<Watcher>();
	value: unknown;
	constructor(private kept: boolean) {}

	say(value: unknown) {
		if (this.kept) this.value = value;
		for (const w of this.watchers) w.give(value);
	}
	watch(): Source {
		const w = new Watcher(this.kept, () => this.watchers.delete(w));
		this.watchers.add(w);
		if (this.value !== undefined) w.give(this.value);
		return w;
	}
	get watched() {
		return this.watchers.size > 0;
	}
}

class Watcher implements Source {
	private waiting: unknown[] = [];
	private wake?: () => void;
	private ended = false;
	constructor(
		private kept: boolean,
		private left: () => void
	) {}

	give(value: unknown) {
		// A state's latest is all that counts; of events, each.
		if (this.kept) this.waiting = [value];
		else this.waiting.push(value);
		this.wake?.();
	}
	async next() {
		while (!this.waiting.length) {
			if (this.ended) return;
			await new Promise<void>((r) => (this.wake = r));
		}
		return encoder.encode(JSON.stringify(this.kept ? this.waiting.pop() : this.waiting.splice(0)));
	}
	change() {}
	free() {
		this.ended = true;
		this.left();
		this.wake?.();
	}
}

export const session = new Topic(true);
export const notices = new Topic(false);
const calls = new Map<string, Topic>();

/** What a call's widget is told: heard by one tab. */
export function callTopic(id: string) {
	let t = calls.get(id);
	if (!t) calls.set(id, (t = new Topic(false)));
	return t;
}
export const forgetCall = (id: string) => calls.delete(id);

/** A topic of the worker's own. */
export function local(topic: string): Source | undefined {
	if (topic === 'session') return session.watch();
	if (topic === 'notify') return notices.watch();
	if (topic.startsWith('call:')) return callTopic(topic.slice(5)).watch();
	return undefined;
}
