import { SvelteSet } from 'svelte/reactivity';

// A dialog can leave the DOM without firing a close event (including after
// an outro). Track its mounted lifetime, including nested confirmations.
export const dialogs = new SvelteSet<HTMLDialogElement>();
export function trackDialog(node: HTMLDialogElement) {
	dialogs.add(node);
	return () => { dialogs.delete(node); };
}
