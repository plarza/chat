// Chrome for the tests, without a window, driven over its own protocol. Every tab of one Person shares what is kept; two people share nothing.
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const HOME = process.env.HOME, KEPT = `${HOME}/Library/Caches/ms-playwright`;
const found = async () => {
	const all = [...new Bun.Glob('chromium-*/chrome-mac-arm64/*.app/Contents/MacOS/*').scanSync({ cwd: KEPT, onlyFiles: true })].sort((a, b) => a.localeCompare(b, 'en', { numeric: true })).map((f) => join(KEPT, f));
	for (const at of [process.env.CHAT_CHROME, all.at(-1), '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/Applications/Chromium.app/Contents/MacOS/Chromium']) if (at && (await Bun.file(at).exists())) return at;
	throw new Error('There is no Chrome here: CHAT_CHROME says where one is');
};
type Hears = (what: any) => void;

export class Chrome {
	#next = 0;
	readonly #waits = new Map<number, { good: Hears; bad: Hears; of: string }>();
	readonly #tabs = new Map<string, Hears>();
	private constructor(private readonly is: Bun.Subprocess, private readonly line: WebSocket, private readonly kept: string) {
		line.onmessage = ({ data }) => {
			const m = JSON.parse(data as string), w = this.#waits.get(m.id);
			if (!w) return this.#tabs.get(m.sessionId)?.(m);
			this.#waits.delete(m.id), m.error ? w.bad(new Error(`${w.of}: ${m.error.message}`)) : w.good(m.result);
		};
		line.onclose = () => { for (const w of this.#waits.values()) w.bad(new Error(`${w.of}: Chrome is gone`)); this.#waits.clear(); };
	}
	static async opens(...args: string[]) {
		const kept = mkdtempSync(join(tmpdir(), 'chat-chrome-'));
		const is = Bun.spawn([await found(), '--headless', '--remote-debugging-port=0', `--user-data-dir=${kept}`, '--no-startup-window', '--no-first-run', '--disable-field-trial-config', '--metrics-recording-only', '--disable-breakpad', '--disable-default-apps', '--disable-features=Translate,OptimizationHints,MediaRouter', '--no-default-browser-check', '--disable-extensions', '--disable-sync', '--disable-component-update', '--disable-background-networking', '--disable-background-timer-throttling', '--disable-backgrounding-occluded-windows', '--disable-renderer-backgrounding', '--use-mock-keychain', '--password-store=basic', '--mute-audio', '--hide-scrollbars', '--force-color-profile=srgb', ...args], { stdout: 'ignore', stderr: 'pipe' });
		let said = '';
		const reads = is.stderr.getReader(), letters = new TextDecoder();
		for (let at: RegExpExecArray | null; ;) {
			if ((at = /listening on (ws:\S+)/.exec(said))) {
				void (async () => { while (!(await reads.read()).done); })();
				const line = new WebSocket(at[1]);
				await new Promise((good, bad) => { line.onopen = good, line.onerror = bad; });
				return new Chrome(is, line, kept);
			}
			const { value, done } = await reads.read();
			if (done) throw new Error(`Chrome didn't start: ${said}`);
			said += letters.decode(value);
		}
	}
	ask(method: string, params: object = {}, sessionId?: string) {
		const id = ++this.#next;
		return new Promise<any>((good, bad) => { this.#waits.set(id, { good, bad, of: method }), this.line.send(JSON.stringify({ id, method, params, sessionId })); });
	}
	async person(size = { width: 1280, height: 820, sharp: 1 }) { return new Person(this, (await this.ask('Target.createBrowserContext')).browserContextId, size); }
	hears(session: string, how: Hears) { this.#tabs.set(session, how); }
	async closes() {
		this.is.kill('SIGTERM');
		await Promise.race([this.is.exited, Bun.sleep(2048)]), this.is.kill('SIGKILL'), await this.is.exited;
		rmSync(this.kept, { recursive: true, force: true, maxRetries: 4 });
	}
}

export class Person {
	constructor(readonly chrome: Chrome, private readonly id: string, private readonly size: { width: number; height: number; sharp: number }) {}
	async tab() {
		const { targetId } = await this.chrome.ask('Target.createTarget', { url: 'about:blank', browserContextId: this.id }), { sessionId } = await this.chrome.ask('Target.attachToTarget', { targetId, flatten: true });
		const t = new Tab(this, sessionId), { width, height, sharp } = this.size;
		await Promise.all([t.ask('Page.enable'), t.ask('Runtime.enable'), t.ask('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: sharp, mobile: false }), t.ask('Emulation.setFocusEmulationEnabled', { enabled: true })]);
		return t;
	}
}

const KEYS: Record<string, [code: string, key: number, text?: string]> = { Enter: ['Enter', 13, '\r'], Escape: ['Escape', 27], Backspace: ['Backspace', 8], Tab: ['Tab', 9], ArrowUp: ['ArrowUp', 38], ArrowDown: ['ArrowDown', 40] };
export class Tab {
	readonly #waits = new Map<string, Hears[]>();
	onsays?: (text: string) => void;
	onthrows?: (text: string) => void;
	constructor(readonly person: Person, private readonly session: string) {
		person.chrome.hears(session, ({ method, params }) => {
			for (const w of this.#waits.get(method)?.splice(0) ?? []) w(params);
			if (method === 'Runtime.consoleAPICalled') this.onsays?.(params.args.map((a: any) => a.value ?? a.description ?? a.type).join(' '));
			else if (method === 'Runtime.exceptionThrown') this.onthrows?.(params.exceptionDetails.exception?.description ?? params.exceptionDetails.text);
		});
	}
	ask(method: string, params: object = {}) { return this.person.chrome.ask(method, params, this.session); }
	/** The next time it happens. */
	next(event: string, ms = 16384) {
		return new Promise<any>((good, bad) => {
			const late = setTimeout(() => bad(new Error(`${event} never came`)), ms), all = this.#waits.get(event) ?? [];
			this.#waits.set(event, all), all.push((p) => { clearTimeout(late), good(p); });
		});
	}
	/** Before anything of the page's own, on every page from now on. */
	first(source: string) { return this.ask('Page.addScriptToEvaluateOnNewDocument', { source }); }
	async goes(url: string) { const there = this.next('Page.loadEventFired'), { errorText } = await this.ask('Page.navigate', { url }); if (errorText) throw new Error(`${url}: ${errorText}`); await there; }
	async again() { const there = this.next('Page.loadEventFired'); await this.ask('Page.reload'), await there; }
	/** What `how` gives, in the page: it sees nothing from here but `of`. */
	async run<T, A = undefined>(how: (of: A) => T, of?: A): Promise<Awaited<T>> {
		const { result, exceptionDetails: bad } = await this.ask('Runtime.evaluate', { expression: `(${how})(${JSON.stringify(of) ?? ''})`, awaitPromise: true, returnByValue: true, userGesture: true });
		if (bad) throw new Error(bad.exception?.description ?? bad.text);
		return result.value;
	}
	/** Letter by letter, as keys where a keyboard has one for it. */
	async type(text: string) {
		for (const { segment } of new Intl.Segmenter().segment(text)) {
			if (!/^[ -~]$/.test(segment)) { await this.ask('Input.insertText', { text: segment }); continue; }
			const letter = /[a-z]/i.test(segment), k = { key: segment, code: letter ? `Key${segment.toUpperCase()}` : /\d/.test(segment) ? `Digit${segment}` : segment === ' ' ? 'Space' : '', windowsVirtualKeyCode: letter || /[\d ]/.test(segment) ? segment.toUpperCase().charCodeAt(0) : 0 };
			await this.ask('Input.dispatchKeyEvent', { type: 'keyDown', text: segment, ...k }), await this.ask('Input.dispatchKeyEvent', { type: 'keyUp', ...k });
		}
	}
	/** 'Enter', 'Meta+a'. */
	async press(what: string) {
		const all = what.split('+'), key = all.pop()!, [code, windowsVirtualKeyCode, text] = KEYS[key] ?? [`Key${key.toUpperCase()}`, key.toUpperCase().charCodeAt(0), key];
		const modifiers = all.reduce((n, m) => n | { Alt: 1, Control: 2, Meta: 4, Shift: 8 }[m]!, 0), k = { key, code, windowsVirtualKeyCode, modifiers };
		await this.ask('Input.dispatchKeyEvent', { type: text && !(modifiers & 7) ? 'keyDown' : 'rawKeyDown', ...k, ...(text && !(modifiers & 7) ? { text } : {}), ...(what === 'Meta+a' ? { commands: ['selectAll'] } : {}) });
		await this.ask('Input.dispatchKeyEvent', { type: 'keyUp', ...k });
	}
	async click(x: number, y: number, button: 'left' | 'right' = 'left') {
		const at = { x, y, button, clickCount: 1 };
		await this.ask('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
		await this.ask('Input.dispatchMouseEvent', { type: 'mousePressed', buttons: button === 'left' ? 1 : 2, ...at }), await this.ask('Input.dispatchMouseEvent', { type: 'mouseReleased', buttons: 0, ...at });
	}
	async clickOn(selector: string) {
		const at = await this.run((s) => { const r = document.querySelector(s)?.getBoundingClientRect(); return r && { x: r.x + r.width / 2, y: r.y + r.height / 2 }; }, selector);
		if (!at) throw new Error(`There is no ${selector} to click on`);
		await this.click(at.x, at.y);
	}
	/** Answers the file picker that `opens` opens. */
	async picks(opens: () => Promise<unknown>, ...files: string[]) {
		await this.ask('Page.setInterceptFileChooserDialog', { enabled: true });
		const [{ backendNodeId }] = await Promise.all([this.next('Page.fileChooserOpened'), opens()]);
		await this.ask('DOM.setFileInputFiles', { files, backendNodeId }), await this.ask('Page.setInterceptFileChooserDialog', { enabled: false });
	}
	async shot(path: string, through = false) {
		if (through) await this.ask('Emulation.setDefaultBackgroundColorOverride', { color: { r: 0, g: 0, b: 0, a: 0 } });
		await Bun.write(path, Buffer.from((await this.ask('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
	}
}
