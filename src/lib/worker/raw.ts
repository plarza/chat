// The engine as the C app asks it (web/engine.ts): JSON as text, lists as C reads them, and what went wrong with all the server said of it.

import type { Source } from '#store/serve';
import { errorMessage, requireClient, signedIn, watch } from './session';
import { handle, methods } from './topics';

/** Before there is an account. */
const OPEN = new Set(['discover', 'startOAuth', 'finishOAuth', 'abortOAuth', 'loginPassword', 'logout']);

const reads: Record<string, (json: string) => Promise<Uint8Array | null | undefined>> = {
	pageTable: (json) => requireClient().listRaw('pageTable', json),
	pages: (json) => requireClient().listRaw('pages', json),
	async findPage(json) {
		const at = await requireClient().call('findPage', json);
		return at === 'null' ? null : new TextEncoder().encode(at);
	},
	preview: (source) => requireClient().preview(source)
};
const own: Record<string, (arg: any) => unknown> = {
	raw: (a: { method: string; json: string }) => requireClient().call(a.method, a.json),
	rawList: (a: { method: string; json: string }) => requireClient().listRaw(a.method, a.json),
	rawRead: (a: { what: string; json: string }) => reads[a.what](a.json),
	wake: () => requireClient().wake()
};

handle('asked', async ({ method, arg }: { method: string; arg: any }, tab) => {
	try {
		if (!OPEN.has(method)) await signedIn();
		return { value: await (own[method] ? own[method](arg) : methods.get(method)!(arg, tab)) };
	} catch (e) {
		if (e instanceof WebAssembly.RuntimeError) throw e;
		const { errcode, status, body, network } = e as { errcode?: string; status?: number; body?: unknown; network?: boolean };
		return { problem: { message: errorMessage(e), code: errcode, status, body: body === undefined ? undefined : JSON.stringify(body), network } };
	}
});

export const rawTopic = (topic: string): Source | undefined => (topic.startsWith('raw:') ? watch(topic.slice(4), true) : undefined);
