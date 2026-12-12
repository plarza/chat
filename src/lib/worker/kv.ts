// A tiny IndexedDB key-value store for the worker's own state (the session and the store
// passphrase). Workers have no localStorage.

const DB = 'chat-meta';
const STORE = 'kv';

let db: Promise<IDBDatabase> | undefined;

function open(): Promise<IDBDatabase> {
	db ??= new Promise((resolve, reject) => {
		const req = indexedDB.open(DB, 1);
		req.onupgradeneeded = () => req.result.createObjectStore(STORE);
		req.onsuccess = () => resolve(req.result);
		req.onerror = () => reject(req.error);
	});
	return db;
}

async function run<T>(mode: IDBTransactionMode, fn: (s: IDBObjectStore) => IDBRequest<T>): Promise<T> {
	const d = await open();
	return new Promise((resolve, reject) => {
		const tx = d.transaction(STORE, mode);
		const req = fn(tx.objectStore(STORE));
		tx.oncomplete = () => resolve(req.result);
		tx.onabort = () => reject(tx.error ?? new Error('Session transaction aborted'));
	});
}

export const kv = {
	get: <T>(key: string) => run<T | undefined>('readonly', (s) => s.get(key)),
	set: (key: string, value: unknown) => run('readwrite', (s) => s.put(value, key)),
	del: (key: string) => run('readwrite', (s) => s.delete(key))
};

/** Delete an IndexedDB database (the engine's stores, on logout). */
export function deleteDatabase(name: string): Promise<void> {
	return new Promise((resolve) => {
		const req = indexedDB.deleteDatabase(name);
		req.onsuccess = req.onerror = req.onblocked = () => resolve();
	});
}
