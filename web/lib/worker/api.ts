// Direct client-server API access, for what the engine doesn't wrap: devices, push rules, room
// state and the room directory. Requests go out as the session, through the engine (which
// refreshes its token and waits out rate limits).

import { call, requireClient } from './session';
import { handle } from './topics';

class ApiError extends Error {
	constructor(
		public status: number,
		public body: Record<string, unknown>
	) {
		super(typeof body.error === 'string' ? body.error : `Request failed (${status})`);
	}
}

export async function cs<T = unknown>(method: string, path: string, body?: unknown): Promise<T> {
	try {
		return await call<T>('api', { method, path, body });
	} catch (e) {
		const err = e as { status?: number; body?: Record<string, unknown> };
		if (err?.status) throw new ApiError(err.status, err.body ?? {});
		throw e;
	}
}

handle('api', (a: { method: string; path: string; body?: unknown }) => cs(a.method, a.path, a.body));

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
		await cs('POST', '/_matrix/client/v3/delete_devices', {
			devices: a.deviceIds,
			auth: { type: 'm.login.password', session: e.body.session, identifier: { type: 'm.id.user', user: requireClient().userId() }, password: a.password }
		});
		return 'done';
	}
});
