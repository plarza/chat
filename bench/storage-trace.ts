// Optional probe installed only inside the benchmark's isolated Chromium
// workers. Time synchronous OPFS calls without collecting paths or file data.
// A six-millisecond heartbeat identifies delayed worker turns. The timer and
// instrumentation affect scheduling, so compare ordinary runs separately.
export const storageProbe = `(() => {
	if (typeof FileSystemSyncAccessHandle === 'undefined' || self.__chatStorageTrace) return;
	self.__chatStorageTrace = true;
	let last = performance.now();
	let sample = {};
	for (const name of ['read', 'write', 'getSize', 'flush', 'truncate']) {
		const proto = FileSystemSyncAccessHandle.prototype;
		const original = proto[name];
		proto[name] = function(...args) {
			const start = performance.now();
			try { return original.apply(this, args); }
			finally {
				const ms = performance.now() - start;
				const entry = sample[name] ??= [0, 0, 0, 0];
				entry[0]++;
				entry[1] += ms;
				entry[2] = Math.max(entry[2], ms);
				entry[3] += args[0]?.byteLength || 0;
			}
		};
	}
	setInterval(() => {
		const now = performance.now();
		if (now - last > 40) console.info('[storage] ' + JSON.stringify([Math.round(now - last), sample]));
		last = now;
		sample = {};
	}, 6);
})()`;
