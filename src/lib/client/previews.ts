// A URL can occur in many rooms. Only the live subscribers are allowed to
// retain a message component while the remote preview provider is slow.
type Subscriber<T> = (value: T | undefined) => void;
type Job<T> = { listeners: Set<Subscriber<T>>; started: boolean };
type Result<T> = { value?: T; expires: number };

export class PreviewQueue<T> {
	private pending = new Map<string, Job<T>>();
	private results = new Map<string, Result<T>>();
	private active = 0;
	private account = new AbortController();

	constructor(
		private load: (url: string, signal: AbortSignal) => Promise<T | undefined>,
		private concurrency = 4,
		private capacity = 128
	) {}

	watch(url: string, receive: Subscriber<T>): () => void {
		const hit = this.results.get(url);
		if (hit) {
			this.results.delete(url);
			if (hit.expires > Date.now()) {
				this.results.set(url, hit);
				receive(hit.value);
				return () => {};
			}
		}
		let task = this.pending.get(url);
		if (!task) {
			task = { listeners: new Set(), started: false };
			this.pending.set(url, task);
		}
		const listener: Subscriber<T> = (value) => receive(value);
		task.listeners.add(listener);
		this.pump();
		return () => {
			task.listeners.delete(listener);
			if (!task.started && !task.listeners.size && this.pending.get(url) === task) this.pending.delete(url);
		};
	}

	clear() {
		for (const task of this.pending.values()) task.listeners.clear();
		this.pending.clear();
		this.results.clear();
		this.active = 0;
		this.account.abort();
		this.account = new AbortController();
	}

	private pump() {
		for (const [url, task] of this.pending) {
			if (this.active >= this.concurrency) break;
			if (task.started) continue;
			this.active++;
			task.started = true;
			void this.run(url, task);
		}
	}

	private async run(url: string, task: Job<T>) {
		let value: T | undefined;
		try {
			value = await this.load(url, this.account.signal);
		} catch {
			// A transient failure may be retried on a later visit.
		}
		// A reset has already released the old account's slots.
		if (this.pending.get(url) !== task) return;
		this.active--;
		this.pending.delete(url);
		this.results.set(url, { value, expires: Date.now() + (value === undefined ? 60_000 : 3_600_000) });
		if (this.results.size > this.capacity) this.results.delete(this.results.keys().next().value!);
		this.pump();
		for (const receive of task.listeners) receive(value);
		task.listeners.clear();
	}
}

// A slow media request must release the component's closure on unmount.
export function whileMounted<T>(result: Promise<T>, receive: (value: T) => void) {
	let callback: typeof receive | undefined = receive;
	void result.then((value) => callback?.(value), () => {});
	return () => { callback = undefined; };
}
