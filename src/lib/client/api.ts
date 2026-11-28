// Client-server API calls, made by the worker with the session's token.

import { sdk } from './bridge.ts';

const e = encodeURIComponent;

export const api = {
	get: <T = any>(path: string): Promise<T> => sdk.api({ method: 'GET', path }),
	post: <T = any>(path: string, body: unknown = {}): Promise<T> => sdk.api({ method: 'POST', path, body }),
	put: <T = any>(path: string, body: unknown = {}): Promise<T> => sdk.api({ method: 'PUT', path, body }),
	del: <T = any>(path: string, body?: unknown): Promise<T> => sdk.api({ method: 'DELETE', path, body })
};

export interface StateEvent {
	type: string;
	state_key: string;
	sender: string;
	content: Record<string, any>;
}

export const roomState = (roomId: string) => api.get<StateEvent[]>(`/_matrix/client/v3/rooms/${e(roomId)}/state`);
export const setState = (roomId: string, type: string, content: unknown, stateKey = '') =>
	api.put(`/_matrix/client/v3/rooms/${e(roomId)}/state/${e(type)}/${e(stateKey)}`, content);

/** The server part of a Matrix ID. */
export const serverOf = (id: string) => id.slice(id.indexOf(':') + 1);
