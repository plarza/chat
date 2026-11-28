// Direct client-server API access, for what the SDK doesn't wrap: server-side search, link
// previews, devices, push rules, room state and the room directory. Requests go out with the
// session's current access token.

import { handle } from './hub';
import { requireClient } from './session';

export class ApiError extends Error {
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
			body: body === undefined ? undefined : JSON.stringify(body)
		});
	};
	let res = await send();
	// The SDK refreshes expired tokens on its own requests; give it a moment and retry once.
	if (res.status === 401) {
		await new Promise((r) => setTimeout(r, 1500));
		res = await send();
	}
	const json = (await res.json().catch(() => ({}))) as Record<string, unknown>;
	if (!res.ok) throw new ApiError(res.status, json);
	return json as T;
}

handle('api', (a: { method: string; path: string; body?: unknown }) => cs(a.method, a.path, a.body));

handle('uploadMedia', async (a: { data: ArrayBuffer; mimetype: string }) =>
	requireClient().uploadMedia(a.mimetype, a.data, undefined)
);
