// Direct client-server API access, for what the SDK doesn't wrap: server-side search, link
// previews, devices, push rules, room state and the room directory. Requests go out with the
// session's current access token.

import { handle } from './hub';
import { requireClient } from './session';

class ApiError extends Error {
	constructor(
		public status: number,
		public body: Record<string, unknown>
	) {
		super(typeof body.error === 'string' ? body.error : `Request failed (${status})`);
	}
}

export async function cs<T = unknown>(method: string, path: string, body?: unknown): Promise<T> {
	if (!path.startsWith('/_matrix/')) throw new Error('Only Matrix API paths');
	const send = () => {
		const client = requireClient();
		return fetch(client.homeserver().replace(/\/$/, '') + path, {
			method,
			headers: { Authorization: `Bearer ${client.session().accessToken}`, ...(body === undefined ? {} : { 'Content-Type': 'application/json' }) },
			body: body === undefined ? undefined : JSON.stringify(body),
			// A connection that died under it (the machine slept) would otherwise never answer.
			signal: AbortSignal.timeout(30_000)
		});
	};
	let res = await send();
	let json = (await res.json().catch(() => ({}))) as Record<string, unknown>;
	// The SDK refreshes expired tokens on its own requests; give it a moment and retry once.
	if (res.status === 401 && json.errcode === 'M_UNKNOWN_TOKEN') {
		await new Promise((r) => setTimeout(r, 1500));
		res = await send();
		json = (await res.json().catch(() => ({}))) as Record<string, unknown>;
	}
	if (!res.ok) throw new ApiError(res.status, json);
	return json as T;
}

handle('api', (a: { method: string; path: string; body?: unknown }) => cs(a.method, a.path, a.body));

handle('uploadMedia', async (a: { data: ArrayBuffer; mimetype: string }) =>
	requireClient().uploadMedia(a.mimetype, a.data, undefined)
);

// Signing out other devices needs interactive auth: a password where the server allows it.
// Resolves to what's missing rather than throwing, so the UI can ask for it.
handle('deleteDevices', async (a: { deviceIds: string[]; password?: string }): Promise<'done' | 'password' | 'unsupported'> => {
	try {
		await cs('POST', '/_matrix/client/v3/delete_devices', { devices: a.deviceIds });
		return 'done';
	} catch (e) {
		if (!(e instanceof ApiError) || e.status !== 401 || !e.body.flows) throw e;
		const flows = e.body.flows as { stages: string[] }[];
		if (!flows.some((f) => f.stages.length === 1 && f.stages[0] === 'm.login.password')) return 'unsupported';
		if (!a.password) return 'password';
		const client = requireClient();
		await cs('POST', '/_matrix/client/v3/delete_devices', {
			devices: a.deviceIds,
			auth: { type: 'm.login.password', session: e.body.session, identifier: { type: 'm.id.user', user: client.session().userId }, password: a.password }
		});
		return 'done';
	}
});
