<script lang="ts" module>
	import type { Member } from '#lib/protocol.ts';
	import { sdk as bridge } from '#lib/client/bridge.ts';

	const memberCache = new Map<string, Promise<Member[]>>();
	export function membersOf(roomId: string): Promise<Member[]> {
		let p = memberCache.get(roomId);
		if (!p) {
			const drop = () => memberCache.get(roomId) === p && memberCache.delete(roomId);
			// A failure isn't kept: the next ask tries again.
			p = bridge.members(roomId).catch(() => (drop(), []));
			memberCache.set(roomId, p);
			setTimeout(drop, 5 * 60_000);
		}
		return p;
	}
</script>

<script lang="ts">
	import { vanish } from '#lib/client/motion.ts';
	import { shortcuts } from '#lib/client/shortcuts.svelte.ts';
	import { untrack } from 'svelte';
	import type { TEvent } from '#lib/protocol.ts';
	import { sdk } from '#lib/client/bridge.ts';
	import { composerFor } from '#lib/client/compose.svelte.ts';
	import { loadEmoji, searchEmoji, useEmoji, type Emoji } from '#lib/client/emoji.ts';
	import { bridged, compresses, pending, prepare } from '#lib/client/attachments.ts';
	import AttachmentInfo from './AttachmentInfo.svelte';
	import Avatar from './Avatar.svelte';
	import { pickEmoji } from './EmojiPicker.svelte';
	import { tip } from '#lib/client/tooltip.ts';
	import { shortName, ui } from '#lib/client/state.svelte.ts';
	import { toast } from './Toast.svelte';
	import { COMMANDS, type Command } from '#lib/client/commands.ts';
	import { emotes, type Emote } from '#lib/client/emotes.svelte.ts';
	import MxcImage from './MxcImage.svelte';
	import Thumb from './Thumb.svelte';
	import { people } from '#lib/client/people.svelte.ts';
	import { haptic, touch } from '#lib/client/device.ts';

	let {
		roomId,
		threadRoot,
		placeholder,
		lastOwn,
		disabled = false
	}: { roomId: string; threadRoot?: string; placeholder: string; lastOwn?: () => TEvent | undefined; disabled?: boolean } = $props();

	const cs = $derived(composerFor(roomId, threadRoot));
	let textarea = $state<HTMLTextAreaElement>();
	/** Display names inserted by mention autocomplete, to turn back into links on send. */
	let mentioned = new Map<string, string>();
	/** Custom emoji picked here, by shortcode: two packs can have one of the same name. */
	let picked = new Map<string, string>();
	let setAside: Map<string, string> | undefined;
	const pickedCode = (e: Emote) => (picked.set(e.shortcode, e.url), `:${e.shortcode}:`);

	// The custom emoji a message being edited already has are the ones it keeps; what was picked
	// for the draft is set aside with it.
	$effect(() => {
		const c = cs.editing?.content;
		if (setAside) picked = setAside;
		setAside = undefined;
		if (!c) return;
		setAside = picked;
		picked = new Map(picked);
		const html = c.type === 'text' ? c.html : c.type === 'media' ? c.captionHtml : undefined;
		for (const img of html ? new DOMParser().parseFromString(html, 'text/html').querySelectorAll('img[data-mx-emoticon]') : []) {
			const src = img.getAttribute('src');
			const code = img.getAttribute('alt')?.replace(/^:|:$/g, '');
			if (code && src?.startsWith('mxc://')) picked.set(code, src);
		}
	});

	// Starting an edit puts the cursor at the end of the message.
	$effect(() => {
		if (!cs.editing) return;
		untrack(() => queueMicrotask(() => textarea?.setSelectionRange(cs.text.length, cs.text.length)));
	});
	$effect(() => {
		void cs.focus;
		textarea?.focus();
	});
	// A mention picked elsewhere (the profile card).
	$effect(() => {
		const m = cs.pendingMention;
		if (!m) return;
		cs.pendingMention = undefined;
		const label = `@${m.name}`;
		mentioned.set(label, m.userId);
		const at = textarea?.selectionStart ?? cs.text.length;
		const space = at > 0 && !/\s$/.test(cs.text.slice(0, at)) ? ' ' : '';
		insertAtCursor(`${space}${label} `);
	});
	// Opening a conversation puts the cursor in it (not on touch screens: no surprise keyboard).
	$effect(() => {
		void roomId;
		if (textarea && matchMedia('(pointer: fine)').matches) textarea.focus({ preventScroll: true });
	});

	// Native sizing avoids a synchronous layout on every keystroke.
	$effect(() => {
		if (CSS.supports('field-sizing', 'content')) return;
		void cs.text;
		if (!textarea) return;
		textarea.style.height = 'auto';
		textarea.style.height = `${Math.min(textarea.scrollHeight, 320)}px`;
	});

	// ---- typing notices ---------------------------------------------------------------------
	$effect(() => {
		const room = roomId;
		const thread = threadRoot;
		return () => {
			clearTimeout(typingTimer);
			if (!thread && typingSent) sdk.typing({ roomId: room, typing: false }).catch(() => {});
			typingSent = 0;
		};
	});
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
	type Suggestion = { kind: 'member'; m: Member } | { kind: 'room' } | { kind: 'emoji'; e: Emoji } | { kind: 'custom'; e: Emote } | { kind: 'command'; c: Command };
	let suggestions = $state<Suggestion[]>([]);
	let selected = $state(0);
	let token = $state<{ start: number; end: number; trigger: '@' | ':' | '/' } | undefined>();
	let emoji: Emoji[] = [];
	/** Counts member lookups, so a slow one can't overwrite a newer one's list. */
	let lookup = 0;

	// Late autocomplete results belong to the previous conversation.
	let current = '';
	$effect.pre(() => {
		const key = threadRoot ? `${roomId}|${threadRoot}` : roomId;
		if (key === current) return;
		current = key;
		lookup++;
		suggestions = [];
		token = undefined;
		mentioned = new Map();
		picked = new Map();
		setAside = undefined;
	});

	async function updateSuggestions() {
		const el = textarea;
		if (!el) return;
		const caret = el.selectionStart;
		const asked = ++lookup;
		const before = el.value.slice(0, caret);
		const cmd = before.match(/^\/(\w*)$/);
		if (cmd && !cs.editing) {
			const q = cmd[1].toLowerCase();
			token = { start: 0, end: caret, trigger: '/' };
			suggestions = COMMANDS.filter((c) => c.name.startsWith(q)).map((c) => ({ kind: 'command', c }));
			selected = 0;
			return;
		}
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
			// A newer keystroke has asked since: its answer wins.
			if (asked !== lookup) return;
			// By name or the id's local part, never the server's ("m" isn't everyone at example.org).
			// Best first: the name starts with it, then a word in it does, then the id does, then anywhere.
			const rank = (x: (typeof members)[number]) => {
				if (!q) return 0;
				const name = (x.displayName ?? '').toLowerCase();
				const local = x.userId.slice(1).split(':')[0].toLowerCase();
				if (name.startsWith(q)) return 1;
				if (name.split(/[\s._-]+/).some((w) => w.startsWith(q))) return 2;
				if (local.startsWith(q)) return 3;
				if (name.includes(q) || local.includes(q)) return 4;
				return 0;
			};
			const list = members
				.map((x) => ({ x, r: rank(x) }))
				.filter(({ r }) => !q || r > 0)
				.sort((a, b) => a.r - b.r || b.x.powerLevel - a.x.powerLevel || (a.x.displayName ?? a.x.userId).localeCompare(b.x.displayName ?? b.x.userId))
				.slice(0, 8)
				.map(({ x }): Suggestion => ({ kind: 'member', m: x }));
			if ('room'.startsWith(q)) list.push({ kind: 'room' });
			suggestions = list;
		} else {
			if (q.length < 2) {
				suggestions = [];
				return;
			}
			if (!emoji.length) emoji = await loadEmoji();
			if (asked !== lookup) return;
			const custom = emotes.emoticons(roomId).filter((e) => e.shortcode.toLowerCase().includes(q)).slice(0, 4);
			suggestions = [...custom.map((e): Suggestion => ({ kind: 'custom', e })), ...searchEmoji(emoji, q, 8 - custom.length).map((e): Suggestion => ({ kind: 'emoji', e }))];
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
		} else if (s.kind === 'command') {
			insert = `/${s.c.name} `;
		} else if (s.kind === 'custom') {
			insert = `${pickedCode(s.e)} `;
		} else {
			insert = s.e.unicode;
			useEmoji(s.e.unicode);
		}
		cs.text = cs.text.slice(0, token.start) + insert + cs.text.slice(token.end);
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
		const at = el?.selectionStart ?? cs.text.length;
		cs.text = cs.text.slice(0, at) + s + cs.text.slice(el?.selectionEnd ?? at);
		queueMicrotask(() => {
			el?.focus();
			el?.setSelectionRange(at + s.length, at + s.length);
		});
	}

	// ---- sending ------------------------------------------------------------------------------

	/** Custom emoji in the text, by shortcode, so they're sent as images. */
	function usedEmotes(text: string): Record<string, string> | undefined {
		const codes = new Set([...text.matchAll(/:([a-z0-9_-]+):/gi)].map((m) => m[1]));
		if (!codes.size) return undefined;
		const out: Record<string, string> = {};
		for (const c of codes) if (picked.has(c)) out[c] = picked.get(c)!;
		for (const e of emotes.emoticons(roomId)) if (codes.has(e.shortcode) && !out[e.shortcode]) out[e.shortcode] = e.url;
		return Object.keys(out).length ? out : undefined;
	}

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

	/** The attachment opened to see what it is (AttachmentInfo). */
	let info = $state<string>();

	async function send() {
		const body = cs.text.trim();
		if (!body && (cs.editing || !cs.files.length)) return;
		// Moving to another conversation while this goes out: what fails comes back to this one.
		lookup++;
		suggestions = [];
		const state = cs;
		const target = { roomId, threadRoot };
		typing(false);
		const reply = cs.replyTo;
		const replyTo = reply?.eventId;
		const wasMentioned = mentioned;
		const editing = cs.editing;
		const { body: md, mentions } = withMentions(body);
		// An edit leaves the files where they are, for the message they're part of.
		let queued = editing ? [] : cs.files;
		const used = usedEmotes(md);
		const wasPicked = picked;
		const initialCount = queued.length;
		let unsent = body;
		// Sent: the box empties (an edit ends, which brings your draft back).
		if (editing) cs.stopEditing();
		else {
			cs.draft = '';
			cs.files = [];
		}
		cs.replyTo = undefined;
		mentioned = new Map();
		// After an edit, what was picked for the draft comes back with it.
		if (!editing) picked = new Map();
		function restoreDraft() {
			state.draft = [unsent, state.draft].filter(Boolean).join('\n');
			state.files = [...queued, ...state.files];
			if (queued.length === initialCount && !state.editing) state.replyTo ??= reply;
			if (cs === state) {
				picked = new Map([...wasPicked, ...picked]);
				mentioned = new Map([...wasMentioned, ...mentioned]);
			}
		}
		textarea?.focus();
		await state.enqueue(async () => {
			try {
				if (editing) {
					await sdk.edit({ ...target, itemId: editing.id, body: md, caption: editing.content.type === 'media', mentions, emotes: used });
				} else {
					const isCommand = md.startsWith('/') && !md.startsWith('//');
					const text = md.startsWith('//') ? md.slice(1) : md;
					if (isCommand) {
						if (!(await command(md, mentions, target, replyTo, used))) {
							restoreDraft();
							return;
						}
						unsent = '';
					} else if (md && !queued.length) {
						await sdk.send({ ...target, body: text, mentions, replyTo, emotes: used });
						unsent = '';
					}
					// One message: the first carries the text (and the reply); any others follow it.
					for (let first = true; queued.length; first = false) {
						const p = queued[0];
						const label = `Preparing ${p.file.name}`;
						state.preparing = label;
						const withText = first && !isCommand && !!text;
						await sdk.sendAttachment(
							await prepare(
								p,
								{
									...target,
									replyTo: first && !isCommand ? replyTo : undefined,
									...(withText ? { caption: text, mentions, emotes: used } : {})
								},
								{
									bridged: compresses(p) && !p.original && await bridged(target.roomId),
									progress: (n) => (state.preparing = n ? `${label} · ${Math.round(n * 100)}%` : label)
								}
							)
						);
						unsent = '';
						queued = queued.slice(1);
						if (p.preview) URL.revokeObjectURL(p.preview);
					}
				}
			} catch (e) {
				console.error('[composer] send failed', e);
				// Back in the box to try again: as the edit it was, or as the draft.
				toast(`Couldn’t send: ${(e as Error).message ?? e}`, 'danger');

				if (editing && !state.editing) {
					state.edit(editing);
					state.editBody = body;
				} else {
					restoreDraft();
				}
			} finally {
				state.preparing = '';
			}
		});
	}

	/** Run a slash command. False leaves the text in the box (unknown command or bad arguments). */
	async function command(input: string, mentions: { userIds: string[]; room: boolean }, { roomId, threadRoot }: { roomId: string; threadRoot?: string }, replyTo?: string, emotes?: Record<string, string>): Promise<boolean> {
		const [, name, rest = ''] = input.match(/^\/(\w+)\s*([\s\S]*)$/) ?? [];
		const c = COMMANDS.find((x) => x.name === name);
		if (!c) {
			toast(`Unknown command /${name ?? ''}`, 'danger');
			return false;
		}
		const arg = rest.trim();
		// A user argument: a full ID, or a name inserted by autocomplete (now a matrix.to link).
		const user = () => arg.match(/^\[[^\]]*\]\(https:\/\/matrix\.to\/#\/(@[^)\s]+)\)/)?.[1] ?? arg.match(/^@[^\s:]+:\S+/)?.[0];
		const reason = () => arg.replace(/^\[[^\]]*\]\([^)]*\)\s*|^\S+\s*/, '') || undefined;
		const need = (v: string | undefined) => {
			if (!v) toast(`/${c.name} ${c.args}`, 'danger');
			return v;
		};
		try {
			switch (c.name) {
				case 'me':
					if (!need(arg)) return false;
					await sdk.send({ roomId, threadRoot, body: arg, kind: 'emote', mentions, replyTo, emotes });
					break;
				case 'plain':
					if (!need(arg)) return false;
					await sdk.send({ roomId, threadRoot, body: rest, plain: true, replyTo });
					break;
				case 'shrug':
				case 'tableflip':
				case 'unflip':
				case 'lenny':
					await sdk.send({ roomId, threadRoot, body: arg ? `${arg} ${c.text}` : c.text!, plain: true, replyTo });
					break;
				case 'join': {
					const target = need(arg.split(/\s+/)[0]);
					if (!target) return false;
					ui.reveal(await sdk.joinRoom({ idOrAlias: target }));
					break;
				}
				case 'leave':
					await sdk.leaveRoom(roomId);
					break;
				case 'invite':
				case 'kick':
				case 'ban':
				case 'ignore':
				case 'unignore': {
					const userId = need(user());
					if (!userId) return false;
					if (c.name === 'invite') await sdk.invite({ roomId, userId });
					else if (c.name === 'kick') await sdk.kick({ roomId, userId, reason: reason() });
					else if (c.name === 'ban') await sdk.ban({ roomId, userId, reason: reason() });
					else await people.setIgnored(userId, c.name === 'ignore');
					toast(`${c.done} ${shortName(userId)}`);
					break;
				}
				case 'topic':
					await sdk.setRoomTopic({ roomId, topic: arg });
					break;
				case 'roomname':
					if (!need(arg)) return false;
					await sdk.setRoomName({ roomId, name: arg });
					break;
				case 'nick':
					if (!need(arg)) return false;
					await sdk.setDisplayName(arg);
					break;
			}
			return true;
		} catch (e) {
			toast((e as Error).message, 'danger');
			return false;
		}
	}

	export function addFiles(list: FileList | File[]) {
		cs.files = [...cs.files, ...[...list].map(pending)];
		textarea?.focus();
	}

	function onkeydown(e: KeyboardEvent) {
		// Keys held with a modifier are shortcuts (the window's), never the box's own keys.
		const mods = e.metaKey || e.ctrlKey || e.altKey || e.shiftKey;
		if (suggestions.length && !(e.metaKey || e.ctrlKey || e.altKey)) {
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
		// Over to the messages, to pick one with the keyboard.
		if (shortcuts.matches('selectMessages', e)) {
			const timeline = (e.currentTarget as HTMLElement).closest('section, aside')?.querySelector('[data-timeline]');
			if (timeline) {
				e.preventDefault();
				timeline.dispatchEvent(new Event('selectmessages'));
				return;
			}
		}
		// On a touch keyboard Return starts a new line; the send button sends.
		if (e.key === 'Enter' && !e.shiftKey && !e.isComposing && !touch) {
			e.preventDefault();
			void send();
		} else if (e.key === 'Escape' && !mods && (cs.replyTo || cs.editing)) {
			cs.reset();
		} else if (e.key === 'ArrowUp' && !mods && !cs.text && !cs.editing) {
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

<div class="composer relative shrink-0 px-4 pt-2 pb-4 max-md:px-2 max-md:pb-[max(8px,env(safe-area-inset-bottom))] in-data-keyboard:max-md:pb-2">
	{#if suggestions.length}
		<ul out:vanish={{ y: 4, duration: 90 }} class="floating animate-pop absolute bottom-full left-4 z-20 mb-0.5 max-h-72 w-[min(420px,calc(100%-32px))] overflow-y-auto rounded-[20px] p-1.5 max-md:left-2 max-md:w-[calc(100%-16px)]" role="listbox">
			{#each suggestions as s, i (i)}
				<li role="option" aria-selected={i === selected}>
					<button class="flex h-11 w-full items-center gap-2.5 rounded-[14px] px-2.5 text-left text-sm {i === selected ? 'bg-active' : ''}" onpointerdown={(e) => (e.preventDefault(), complete(s))} onpointerenter={() => (selected = i)}>
						{#if s.kind === 'member'}
							<Avatar mxc={s.m.avatarUrl} name={s.m.displayName ?? s.m.userId} id={s.m.userId} size={22} />
							<span class="truncate font-medium">{s.m.displayName ?? shortName(s.m.userId)}</span>
							<span class="truncate text-subtle">{s.m.userId}</span>
						{:else if s.kind === 'custom'}
							<MxcImage mxc={s.e.url} size={32} alt=":{s.e.shortcode}:" class="size-[22px] object-contain" />
							<span class="truncate">:{s.e.shortcode}:</span>
						{:else if s.kind === 'command'}
							<span class="w-[22px] text-center font-mono text-subtle">/</span>
							<span class="shrink-0 font-medium">{s.c.name}</span>
							{#if s.c.args}<span class="shrink-0 font-mono text-[13px] text-subtle">{s.c.args}</span>{/if}
							<span class="ml-auto truncate pl-3 text-muted">{s.c.label}</span>
						{:else if s.kind === 'room'}
							<span class="grid size-[22px] place-items-center rounded-full bg-warning/15"><span class="icon-[lucide--at-sign] size-3.5 text-warning"></span></span>
							<span class="font-medium">room</span>
						{:else}
							<span class="w-[22px] text-center text-lg leading-none">{s.e.unicode}</span>
							<span class="truncate">:{s.e.shortcodes[0] ?? s.e.label}:</span>
						{/if}
					</button>
				</li>
			{/each}
		</ul>
	{/if}

	{#if cs.replyTo || cs.editing}
		{@const target = cs.replyTo ?? cs.editing!}
		<div out:vanish={{ y: 4, duration: 100 }} class="floating animate-pop mb-2 flex h-9 w-max max-w-full items-center gap-2 rounded-full pr-1.5 pl-3.5 text-sm text-muted">
			<span class="{cs.editing ? 'icon-[lucide--pencil]' : 'icon-[lucide--reply]'} size-3.5 shrink-0"></span>
			<span class="shrink-0 whitespace-nowrap">
				{#if cs.editing}Editing{:else}Replying to <span class="font-medium text-fg">{target.senderName ?? shortName(target.senderId)}</span>{/if}
			</span>
			{#if !cs.editing && target.content.type === 'text'}<span class="min-w-0 max-w-64 flex-1 truncate text-subtle">{target.content.body}</span>{/if}
			{#if !cs.editing && target.content.type === 'media' && ['image', 'video', 'sticker'].includes(target.content.kind) && (target.content.media.thumbnail || target.content.kind !== 'video')}
				<Thumb source={target.content.media.thumbnail ?? target.content.media.source} size={24} />
			{/if}
			<button
				class="icon-btn size-6 rounded-full"
				aria-label="Cancel"
				onclick={() => {
					cs.reset();
				}}><span class="icon-[lucide--x] size-3.5"></span></button
			>
		</div>
	{/if}

	{#if info}
		{@const f = cs.files.find((x) => x.localId === info)}
		{#if f}
			<AttachmentInfo file={f} {roomId} onchange={(next) => (cs.files = cs.files.map((x) => (x.localId === next.localId ? next : x)))} onclose={() => (info = undefined)} />
		{/if}
	{/if}

	{#if cs.preparing}
		<p role="status" class="truncate px-3 pb-1 text-xs text-muted">{cs.preparing}</p>
	{/if}
	{#if cs.files.length && !cs.editing}
		<!-- Each attachment floats on its own; nothing behind them. -->
		<div class="-mx-1 mb-1 flex gap-2.5 overflow-x-auto px-1 pt-1.5 pb-2">
			{#each cs.files as f (f.localId)}
				<div class="group animate-pop relative shrink-0">
					<!-- Opens what it is and how it goes (AttachmentInfo). -->
					<button class="block rounded-[14px] text-left" aria-label="About {f.file.name}" onclick={() => (info = f.localId)}>
					{#if f.preview && f.kind === 'image'}
						<img src={f.preview} alt={f.file.name} class="size-[72px] rounded-[14px] object-cover shadow-[var(--shadow-float)]" />
					{:else if f.preview && f.kind === 'video'}
						<!-- svelte-ignore a11y_media_has_caption -->
						<video src={f.preview} preload="metadata" playsinline class="size-[72px] rounded-[14px] bg-black object-cover shadow-[var(--shadow-float)]" muted></video>
					{:else}
						<div class="floating flex h-[72px] max-w-56 items-center gap-2.5 rounded-[14px] pr-4 pl-3.5">
							<span class="icon-[lucide--file-text] size-5 shrink-0 text-muted"></span>
							<span class="min-w-0">
								<span class="block truncate text-[13px] font-medium text-fg">{f.file.name}</span>
								<span class="block text-[11.5px] text-subtle">{f.file.size < 1e6 ? `${Math.max(1, Math.round(f.file.size / 1e3))} KB` : `${(f.file.size / 1e6).toFixed(1)} MB`}</span>
							</span>
						</div>
					{/if}
					</button>
					{#if f.original}<span class="pointer-events-none absolute bottom-1 left-1 rounded-full bg-black/60 px-1.5 text-[10.5px] leading-4 font-semibold text-white">Original</span>{/if}
					<button
						class="hit absolute -top-1.5 -right-1.5 grid size-5 place-items-center rounded-full bg-fg text-main shadow-[0_0_0_2px_var(--color-main)]"
						aria-label="Remove {f.file.name}"
						onclick={() => {
							if (f.preview) URL.revokeObjectURL(f.preview);
							cs.files = cs.files.filter((x) => x !== f);
						}}><span class="icon-[lucide--x] size-3"></span></button
					>
				</div>
			{/each}
		</div>
	{/if}

	<div class="material flex items-end gap-1 rounded-[24px] p-1.5 shadow-[var(--shadow-float)]">
		<button class="grid size-9 shrink-0 place-items-center rounded-full bg-hover text-muted transition-colors hover:bg-active hover:text-fg disabled:opacity-50" use:tip={'Attach'} aria-label="Attach" onclick={() => picker?.click()} {disabled}>
			<span class="icon-[lucide--plus] size-5"></span>
		</button>
		<input bind:this={picker} type="file" multiple hidden onchange={(e) => (addFiles(e.currentTarget.files!), (e.currentTarget.value = ''))} />
		<!-- The placeholder drawn over it: a textarea's own can't end in an ellipsis, so a long chat name was cut mid-letter. -->
		<div class="relative flex min-w-0 flex-1">
		{#if !cs.text}<span class="pointer-events-none absolute inset-x-1.5 top-1.5 truncate text-[15px] leading-6 text-subtle" aria-hidden="true">{disabled ? 'Read only' : placeholder}</span>{/if}
		<textarea
			bind:this={textarea}
			bind:value={cs.text}
			rows="1"
			class="field-sizing-content max-h-80 min-h-9 min-w-0 flex-1 resize-none bg-transparent px-1.5 py-1.5 text-[15px] leading-6 text-fg outline-none"
			aria-label={disabled ? 'Read only' : placeholder}
			enterkeyhint={touch ? 'enter' : 'send'}
			autocapitalize="sentences"
			{disabled}
			{onkeydown}
			{onpaste}
			oninput={(e) => {
				typing(e.currentTarget.value.length > 0);
				void updateSuggestions();
			}}
			onclick={() => void updateSuggestions()}
			onblur={() => {
				lookup++;
				suggestions = [];
				typing(false);
			}}
		></textarea>
		</div>
		<button
			class="icon-btn rounded-full"
			use:tip={'Emoji'}
			aria-label="Emoji"
			onclick={(e) =>
				pickEmoji(e.currentTarget, (u, c) => insertAtCursor(c ? pickedCode(c) : u), {
					roomId,
					// A message being edited can't become a sticker.
					onsticker: cs.editing
						? undefined
						: (s) => void sdk.sendSticker({ roomId, threadRoot, url: s.url, body: s.body ?? s.shortcode, info: s.info }).catch((err) => toast(err.message, 'danger'))
				})}
			{disabled}
		>
			<span class="icon-[lucide--smile] size-5"></span>
		</button>
		{#if cs.text.trim() || (cs.files.length && !cs.editing)}
			<!-- Sends without taking focus from the box, so a touch keyboard stays up. -->
			<button
				out:vanish={{ scale: 0.6, duration: 150 }}
				class="animate-pop grid size-9 shrink-0 place-items-center rounded-full bg-fg text-main transition-[filter] hover:brightness-110 active:brightness-90"
				use:tip={cs.editing ? 'Save' : 'Send'}
				aria-label={cs.editing ? 'Save' : 'Send'}
				onpointerdown={(e) => e.preventDefault()}
				onclick={() => (haptic(), void send())}
				{disabled}
			>
				<span class="{cs.editing ? 'icon-[lucide--check]' : 'icon-[lucide--arrow-up]'} size-5"></span>
			</button>
		{/if}
	</div>
</div>
