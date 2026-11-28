<script lang="ts" module>
	import type { Member } from '#lib/protocol.ts';
	import { sdk as bridge } from '#lib/client/bridge.ts';

	const memberCache = new Map<string, Promise<Member[]>>();
	export function membersOf(roomId: string): Promise<Member[]> {
		let p = memberCache.get(roomId);
		if (!p) {
			p = bridge.members(roomId).catch(() => []);
			memberCache.set(roomId, p);
			setTimeout(() => memberCache.delete(roomId), 5 * 60_000);
		}
		return p;
	}
</script>

<script lang="ts">
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import { loadEmoji, searchEmoji, useEmoji, type Emoji } from '#lib/client/emoji.ts';
	import { pending, prepare, type Pending } from '#lib/client/attachments.ts';
	import { shortName } from '#lib/client/state.svelte.ts';
	import Avatar from './Avatar.svelte';
	import { pickEmoji } from './EmojiPicker.svelte';

	let {
		roomId,
		threadRoot,
		placeholder,
		lastOwn,
		disabled = false
	}: { roomId: string; threadRoot?: string; placeholder: string; lastOwn?: () => TEvent | undefined; disabled?: boolean } = $props();

	const cs = $derived(composerFor(roomId, threadRoot));
	let text = $state('');
	let textarea = $state<HTMLTextAreaElement>();
	let files = $state<Pending[]>([]);
	let sending = $state(false);
	/** Display names inserted by mention autocomplete, to turn back into links on send. */
	let mentioned = new Map<string, string>();

	// Restore and save drafts per conversation.
	let current = '';
	$effect.pre(() => {
		const key = threadRoot ? `${roomId}|${threadRoot}` : roomId;
		if (key === current) return;
		current = key;
		text = composerFor(roomId, threadRoot).draft;
		files = [];
		mentioned = new Map();
	});
	$effect(() => {
		cs.draft = text;
	});

	// Editing loads the message into the box.
	$effect(() => {
		const e = cs.editing;
		if (e && e.content.type === 'text') {
			text = e.content.body;
			queueMicrotask(() => textarea?.setSelectionRange(text.length, text.length));
		}
	});
	$effect(() => {
		void cs.focus;
		textarea?.focus();
	});

	// Autosize.
	$effect(() => {
		void text;
		if (!textarea) return;
		textarea.style.height = 'auto';
		textarea.style.height = `${Math.min(textarea.scrollHeight, 320)}px`;
	});

	// ---- typing notices ---------------------------------------------------------------------
	let typingSent = 0;
	let typingTimer: ReturnType<typeof setTimeout>;
	function typing(on: boolean) {
		if (threadRoot) return;
		clearTimeout(typingTimer);
		if (on) {
			if (Date.now() - typingSent > 4000) {
				typingSent = Date.now();
				sdk.typing({ roomId, typing: true }).catch(() => {});
			}
			typingTimer = setTimeout(() => typing(false), 5000);
		} else if (typingSent) {
			typingSent = 0;
			sdk.typing({ roomId, typing: false }).catch(() => {});
		}
	}

	// ---- autocomplete -------------------------------------------------------------------------
	type Suggestion = { kind: 'member'; m: Member } | { kind: 'room' } | { kind: 'emoji'; e: Emoji };
	let suggestions = $state<Suggestion[]>([]);
	let selected = $state(0);
	let token = $state<{ start: number; end: number; trigger: '@' | ':' } | undefined>();
	let emoji: Emoji[] = [];

	async function updateSuggestions() {
		const el = textarea;
		if (!el) return;
		const caret = el.selectionStart;
		const before = text.slice(0, caret);
		const m = before.match(/(?:^|\s)([@:])([^\s@:]*)$/);
		if (!m) {
			suggestions = [];
			token = undefined;
			return;
		}
		const trigger = m[1] as '@' | ':';
		const q = m[2].toLowerCase();
		token = { start: caret - q.length - 1, end: caret, trigger };
		if (trigger === '@') {
			const members = (await membersOf(roomId)).filter((x) => x.membership === 'join');
			const list = members
				.filter((x) => !q || x.userId.toLowerCase().includes(q) || x.displayName?.toLowerCase().includes(q))
				.sort((a, b) => (b.powerLevel - a.powerLevel) || (a.displayName ?? a.userId).localeCompare(b.displayName ?? b.userId))
				.slice(0, 8)
				.map((x): Suggestion => ({ kind: 'member', m: x }));
			if ('room'.startsWith(q)) list.push({ kind: 'room' });
			suggestions = list;
		} else {
			if (q.length < 2) {
				suggestions = [];
				return;
			}
			if (!emoji.length) emoji = await loadEmoji();
			suggestions = searchEmoji(emoji, q, 8).map((e) => ({ kind: 'emoji', e }));
		}
		selected = 0;
	}

	function complete(s: Suggestion) {
		if (!token) return;
		let insert: string;
		if (s.kind === 'member') {
			const name = s.m.displayName ?? shortName(s.m.userId);
			insert = `@${name} `;
			mentioned.set(`@${name}`, s.m.userId);
		} else if (s.kind === 'room') {
			insert = '@room ';
		} else {
			insert = s.e.unicode;
			useEmoji(s.e.unicode);
		}
		text = text.slice(0, token.start) + insert + text.slice(token.end);
		const pos = token.start + insert.length;
		suggestions = [];
		token = undefined;
		queueMicrotask(() => {
			textarea?.focus();
			textarea?.setSelectionRange(pos, pos);
		});
	}

	function insertAtCursor(s: string) {
		const el = textarea;
		const at = el?.selectionStart ?? text.length;
		text = text.slice(0, at) + s + text.slice(el?.selectionEnd ?? at);
		queueMicrotask(() => {
			el?.focus();
			el?.setSelectionRange(at + s.length, at + s.length);
		});
	}

	// ---- sending ------------------------------------------------------------------------------

	/** Turn inserted mentions into permalinks, and collect who's mentioned. */
	function withMentions(body: string) {
		const userIds = new Set<string>();
		let out = body;
		for (const [label, userId] of mentioned) {
			if (!out.includes(label)) continue;
			userIds.add(userId);
			const name = label.slice(1).replace(/[[\]]/g, '');
			out = out.split(label).join(`[${name}](https://matrix.to/#/${userId})`);
		}
		const room = /(^|\s)@room\b/.test(body);
		return { body: out, mentions: { userIds: [...userIds], room } };
	}

	async function send() {
		const body = text.trim();
		if ((!body && !files.length) || sending) return;
		sending = true;
		typing(false);
		const replyTo = cs.replyTo?.eventId;
		const editing = cs.editing;
		const { body: md, mentions } = withMentions(body);
		const queued = files;
		text = '';
		files = [];
		mentioned = new Map();
		cs.reset();
		try {
			if (editing) {
				await sdk.edit({ roomId, threadRoot, itemId: editing.id, body: md, mentions });
			} else {
				if (md) {
					const emote = md.startsWith('/me ');
					await sdk.send({ roomId, threadRoot, body: emote ? md.slice(4) : md, kind: emote ? 'emote' : 'text', mentions, replyTo });
				}
				for (const p of queued) {
					const a = await prepare(p, { roomId, threadRoot, replyTo: md ? undefined : replyTo });
					await sdk.sendAttachment(a);
					if (p.preview) URL.revokeObjectURL(p.preview);
				}
			}
		} catch (e) {
			console.error('[composer] send failed', e);
			text = body;
		} finally {
			sending = false;
			textarea?.focus();
		}
	}

	export function addFiles(list: FileList | File[]) {
		files = [...files, ...[...list].map(pending)];
		textarea?.focus();
	}

	function onkeydown(e: KeyboardEvent) {
		if (suggestions.length) {
			if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
				e.preventDefault();
				selected = (selected + (e.key === 'ArrowDown' ? 1 : suggestions.length - 1)) % suggestions.length;
				return;
			}
			if (e.key === 'Enter' || e.key === 'Tab') {
				e.preventDefault();
				complete(suggestions[selected]);
				return;
			}
			if (e.key === 'Escape') {
				suggestions = [];
				return;
			}
		}
		if (e.key === 'Enter' && !e.shiftKey && !e.isComposing) {
			e.preventDefault();
			void send();
		} else if (e.key === 'Escape' && (cs.replyTo || cs.editing)) {
			if (cs.editing) text = '';
			cs.reset();
		} else if (e.key === 'ArrowUp' && !text && !cs.editing) {
			const last = lastOwn?.();
			if (last) {
				e.preventDefault();
				cs.edit(last);
			}
		}
	}

	function onpaste(e: ClipboardEvent) {
		const list = e.clipboardData?.files;
		if (list?.length) {
			e.preventDefault();
			addFiles(list);
		}
	}

	let picker = $state<HTMLInputElement>();
</script>

<div class="relative shrink-0 px-4 pb-4">
	{#if suggestions.length}
		<ul class="floating animate-pop absolute right-4 bottom-full left-4 z-20 mb-1 max-h-72 overflow-y-auto p-1.5" role="listbox">
			<li class="label px-2 pt-1 pb-1.5">{token?.trigger === '@' ? 'Members' : 'Emoji'}</li>
			{#each suggestions as s, i (i)}
				<li role="option" aria-selected={i === selected}>
					<button class="row h-9 w-full {i === selected ? 'bg-active text-fg' : ''}" onpointerdown={(e) => (e.preventDefault(), complete(s))} onpointerenter={() => (selected = i)}>
						{#if s.kind === 'member'}
							<Avatar mxc={s.m.avatarUrl} name={s.m.displayName ?? s.m.userId} id={s.m.userId} size={24} />
							<span class="truncate text-fg">{s.m.displayName ?? shortName(s.m.userId)}</span>
							<span class="truncate text-xs text-subtle">{s.m.userId}</span>
						{:else if s.kind === 'room'}
							<span class="icon-[lucide--megaphone] size-5 text-warning"></span>
							<span class="text-fg">@room</span><span class="text-xs text-subtle">Notify everyone here</span>
						{:else}
							<span class="text-xl leading-none">{s.e.unicode}</span>
							<span class="truncate text-fg">:{s.e.shortcodes[0] ?? s.e.label}:</span>
						{/if}
					</button>
				</li>
			{/each}
		</ul>
	{/if}

	<div class="rounded-lg bg-raised focus-within:ring-1 focus-within:ring-line-strong">
		{#if cs.replyTo || cs.editing}
			{@const target = cs.replyTo ?? cs.editing!}
			<div class="flex items-center gap-2 border-b border-line px-3 py-2 text-sm text-muted">
				<span class="{cs.editing ? 'icon-[lucide--pencil]' : 'icon-[lucide--reply]'} size-4 shrink-0"></span>
				<span class="min-w-0 flex-1 truncate">
					{#if cs.editing}Editing message{:else}Replying to <span class="font-semibold text-fg">{target.senderName ?? shortName(target.senderId)}</span>{/if}
				</span>
				<button
					class="icon-btn size-6"
					aria-label="Cancel"
					onclick={() => {
						if (cs.editing) text = '';
						cs.reset();
					}}><span class="icon-[lucide--x] size-4"></span></button
				>
			</div>
		{/if}

		{#if files.length}
			<div class="flex gap-2 overflow-x-auto border-b border-line p-3">
				{#each files as f (f.localId)}
					<div class="group relative shrink-0">
						{#if f.preview && f.kind === 'image'}
							<img src={f.preview} alt={f.file.name} class="size-24 rounded-md bg-rail object-cover" />
						{:else if f.preview && f.kind === 'video'}
							<!-- svelte-ignore a11y_media_has_caption -->
							<video src={f.preview} class="size-24 rounded-md bg-black object-cover" muted></video>
						{:else}
							<div class="flex size-24 flex-col items-center justify-center gap-1 rounded-md bg-rail p-2 text-center">
								<span class="icon-[lucide--file] size-7 text-accent"></span>
								<span class="w-full truncate text-[11px] text-muted">{f.file.name}</span>
							</div>
						{/if}
						<button
							class="absolute -top-1.5 -right-1.5 grid size-6 place-items-center rounded-full bg-danger text-white shadow"
							aria-label="Remove {f.file.name}"
							onclick={() => {
								if (f.preview) URL.revokeObjectURL(f.preview);
								files = files.filter((x) => x !== f);
							}}><span class="icon-[lucide--x] size-3.5"></span></button
						>
					</div>
				{/each}
			</div>
		{/if}

		<div class="flex items-end gap-1 px-1.5 py-1.5">
			<button class="icon-btn size-9" title="Attach files" onclick={() => picker?.click()} {disabled}>
				<span class="icon-[lucide--circle-plus] size-[22px]"></span>
			</button>
			<input bind:this={picker} type="file" multiple hidden onchange={(e) => (addFiles(e.currentTarget.files!), (e.currentTarget.value = ''))} />
			<textarea
				bind:this={textarea}
				bind:value={text}
				rows="1"
				class="max-h-80 min-h-9 flex-1 resize-none bg-transparent py-[7px] leading-[22px] text-fg outline-none placeholder:text-subtle"
				placeholder={disabled ? "You can't send messages here" : placeholder}
				{disabled}
				{onkeydown}
				{onpaste}
				oninput={() => {
					typing(text.length > 0);
					void updateSuggestions();
				}}
				onclick={() => void updateSuggestions()}
				onblur={() => {
					suggestions = [];
					typing(false);
				}}
			></textarea>
			<button class="icon-btn size-9" title="Emoji" onclick={(e) => pickEmoji(e.currentTarget, insertAtCursor)} {disabled}>
				<span class="icon-[lucide--smile] size-[22px]"></span>
			</button>
			{#if text.trim() || files.length}
				<button class="animate-pop grid size-9 shrink-0 place-items-center rounded-md bg-accent text-accent-fg hover:brightness-110" title="Send" onclick={send}>
					<span class="icon-[lucide--send-horizontal] size-5"></span>
				</button>
			{/if}
		</div>
	</div>
</div>
