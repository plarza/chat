// A small client-server API client for seeding and driving the benchmark's homeserver.

/** The homeserver, read when it's used: a test process starts one per test file. */
export const hs = () => process.env.BENCH_HS ?? 'http://localhost:8018';
export const server = () => process.env.BENCH_SERVER_NAME ?? 'bench.local';
export const TOKEN = process.env.BENCH_REGISTRATION_TOKEN ?? 'bench';
export const PASSWORD = 'bench-password';

/** The application service the seeding sends as: anyone on `server`, at any time. */
export const AS_TOKEN = 'showcase-as-token';
export const appservice = (server: string) => `id: showcase
url: null
as_token: ${AS_TOKEN}
hs_token: showcase-hs-token
sender_localpart: showcase
rate_limited: false
namespaces:
  users:
    - exclusive: false
      regex: '@.*:${server.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}'
`;

export class Client {
	private txn = 0;
	userId: string;
	token: string;
	constructor(userId: string, token: string) {
		this.userId = userId;
		this.token = token;
	}

	async call<T = any>(method: string, path: string, body?: unknown, raw?: { data: Uint8Array<ArrayBuffer>; type: string }): Promise<T> {
		for (let attempt = 0; ; attempt++) {
			const res = await fetch(`${hs()}${path}`, {
				method,
				headers: { Authorization: `Bearer ${this.token}`, 'Content-Type': raw?.type ?? 'application/json' },
				body: raw ? raw.data : body === undefined ? undefined : JSON.stringify(body)
			});
			if (res.status === 429 && attempt < 20) {
				const wait = ((await res.json().catch(() => ({}))) as { retry_after_ms?: number }).retry_after_ms ?? 200;
				await new Promise((r) => setTimeout(r, wait));
				continue;
			}
			const json = (await res.json().catch(() => ({}))) as T;
			if (!res.ok) throw new Error(`${method} ${path}: ${res.status} ${JSON.stringify(json)}`);
			return json;
		}
	}

	createRoom(opts: Record<string, unknown>): Promise<string> {
		return this.call<{ room_id: string }>('POST', '/_matrix/client/v3/createRoom', opts).then((r) => r.room_id);
	}
	join(roomId: string) {
		return this.call('POST', `/_matrix/client/v3/join/${encodeURIComponent(roomId)}`, {});
	}
	state(roomId: string, type: string, key: string, content: unknown) {
		return this.call('PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/state/${type}/${encodeURIComponent(key)}`, content);
	}
	send(roomId: string, content: unknown, type = 'm.room.message'): Promise<string> {
		const txn = `${Date.now()}-${this.txn++}`;
		return this.call<{ event_id: string }>('PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/send/${type}/${txn}`, content).then((r) => r.event_id);
	}
	redact(roomId: string, eventId: string) {
		const txn = `${Date.now()}-${this.txn++}`;
		return this.call('PUT', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/redact/${encodeURIComponent(eventId)}/${txn}`, {});
	}
	receipt(roomId: string, eventId: string) {
		return this.call('POST', `/_matrix/client/v3/rooms/${encodeURIComponent(roomId)}/receipt/m.read/${encodeURIComponent(eventId)}`, {});
	}
	accountData(type: string, content: unknown) {
		return this.call('PUT', `/_matrix/client/v3/user/${encodeURIComponent(this.userId)}/account_data/${type}`, content);
	}
	upload(data: Uint8Array<ArrayBuffer>, type: string): Promise<string> {
		return this.call<{ content_uri: string }>('POST', '/_matrix/media/v3/upload', undefined, { data, type }).then((r) => r.content_uri);
	}
	profile(displayname: string, avatar_url?: string) {
		const id = encodeURIComponent(this.userId);
		return Promise.all([
			this.call('PUT', `/_matrix/client/v3/profile/${id}/displayname`, { displayname }),
			avatar_url ? this.call('PUT', `/_matrix/client/v3/profile/${id}/avatar_url`, { avatar_url }) : undefined
		]);
	}
}

/** Registers `name` (or logs in, if it exists) and returns a client for it. */
export async function account(name: string): Promise<Client> {
	const login = await fetch(`${hs()}/_matrix/client/v3/login`, {
		method: 'POST',
		headers: { 'Content-Type': 'application/json' },
		body: JSON.stringify({ type: 'm.login.password', identifier: { type: 'm.id.user', user: name }, password: PASSWORD })
	});
	if (login.ok) {
		const j = (await login.json()) as { user_id: string; access_token: string };
		return new Client(j.user_id, j.access_token);
	}
	const reg = (body: unknown) =>
		fetch(`${hs()}/_matrix/client/v3/register`, { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) });
	const first = (await (await reg({ username: name, password: PASSWORD })).json()) as { session?: string };
	const res = await reg({
		username: name,
		password: PASSWORD,
		inhibit_login: false,
		auth: { type: 'm.login.registration_token', token: TOKEN, session: first.session }
	});
	const j = (await res.json()) as { user_id: string; access_token: string };
	if (!res.ok) throw new Error(`register ${name}: ${JSON.stringify(j)}`);
	return new Client(j.user_id, j.access_token);
}

/** Runs `fn` over `items`, `n` at a time. */
export async function pool<T>(items: T[], n: number, fn: (item: T, i: number) => Promise<unknown>) {
	let next = 0;
	await Promise.all(
		Array.from({ length: Math.min(n, items.length) }, async () => {
			while (next < items.length) {
				const i = next++;
				await fn(items[i], i);
			}
		})
	);
}
