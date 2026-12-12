// Start the broker and engine in parallel with loading the route and mounting Svelte.
// OAuth popups only pass a callback to the original tab and never need a store.
import { connect } from '#lib/client/bridge.ts';

export function init() {
	if (!location.pathname.startsWith('/oauth/') && import.meta.env.VITE_DEMO !== '1') void connect();
}
