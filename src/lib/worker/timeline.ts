// Timelines: one per open room (live, threaded replies hidden) and per open thread, plus the
// room's pinned messages (`pinned`) and a window of history around one event (`at:<eventId>`).
// The second part of a key picks which: a thread root, `pinned` or `at:<eventId>`.
//
// A timeline is opened by its first subscriber and closed by its last, across tabs. The worker
// converts every item to plain data once, keeps the converted list for late subscribers, and
// forwards the SDK's diffs as ops on that list.

import type { ItemOp, MessagePreview, OutgoingAttachment, OutgoingMessage, PaginationState, TEvent, TItem, TimelineEvent } from '#lib/protocol.ts';
import { applyOps } from '#lib/protocol.ts';
import { emit, emitDelta, handle, setSnapshot, topicStarter } from './hub';
import { getRoom, openRooms, rememberLatestAgain } from './rooms';
import { cs } from './api';
import { ctx, privacy, requireClient, whenReady, whenStopped } from './session';
import { listOp, previewOf, thumbOf, timelineItem } from './convert';
import { indexItems } from './search';
import { marked } from 'marked';
import {
	DateDividerMode,
	EditedContent,
	EventOrTransactionId,
	messageEventContentFromMarkdown,
	messageEventContentFromHtml,
	messageEventContentFromHtmlAsEmote,
	messageEventContentFromMarkdownAsEmote,
	messageEventContentNew,
	MessageType,
	PaginationStatus_Tags,
	ReceiptType,
	SendTarget,
	TimelineFilter,
	TimelineFocus,
	TimelineEventFocusThreadMode,
	TimelineReadReceiptTracking,
	UploadSource,
	type RoomMessageEventContentWithoutRelationInterface,
	createCaptionEdit,
	MessageFormat,
	type SendAttachmentJoinHandleInterface,
	type TaskHandleInterface,
	type TimelineDiff,
	type TimelineItemInterface,
	type TimelineInterface
} from './sdk';

interface Open {
	key: string;
	timeline: TimelineInterface;
	items: TItem[];
	pagination: PaginationState;
	handles: TaskHandleInterface[];
	queue: Promise<void>;
}

const open = new Map<string, Open>();
/** Timelines being opened for their topic, until they're in `open`. */
const opening = new Map<string, Promise<TimelineInterface>>();
/** Timelines created for actions on rooms nobody is viewing. */
const spare = new Map<string, Promise<TimelineInterface>>();

const keyOf = (roomId: string, threadRoot?: string) => (threadRoot ? `${roomId}|${threadRoot}` : roomId);

/** A room's own timeline, apart from the one anyone's viewing (for reading its history). */
export const historyTimeline = (roomId: string) => create(roomId);

function create(roomId: string, threadRoot?: string): Promise<TimelineInterface> {
	const room = getRoom(roomId);
	return room.timelineWithConfiguration({
		focus:
			threadRoot === 'pinned'
				? new TimelineFocus.PinnedEvents()
				: threadRoot?.startsWith('at:')
					? new TimelineFocus.Event({
							eventId: threadRoot.slice(3),
							numContextEvents: 30,
							threadMode: new TimelineEventFocusThreadMode.Automatic({ hideThreadedEvents: true })
						})
					: threadRoot
						? new TimelineFocus.Thread({ rootEventId: threadRoot })
						: new TimelineFocus.Live({ hideThreadedEvents: true }),
		filter: new TimelineFilter.All(),
		internalIdPrefix: undefined,
		dateDividerMode: DateDividerMode.Daily,
		trackReadReceipts: TimelineReadReceiptTracking.AllEvents,
		reportUtds: false
	});
}

/** The timeline for a room or thread, whether or not anyone is viewing it. */
async function timelineFor(roomId: string, threadRoot?: string): Promise<TimelineInterface> {
	const key = keyOf(roomId, threadRoot);
	const o = open.get(key);
	if (o) return o.timeline;
	// Being opened: wait for that one rather than make another (a page asked for while a room
	// opens would otherwise load into a timeline nobody sees).
	const t = opening.get(key) ?? spare.get(key);
	if (t) return t;
	// Kept a minute, for the actions that tend to follow (a reaction, then a receipt), not for good.
	const made = create(roomId, threadRoot);
	const drop = () => spare.get(key) === made && spare.delete(key);
	spare.set(key, made);
	made.then(() => setTimeout(drop, 60_000), drop);
	return made;
}

const toOps = (diffs: TimelineDiff[], me: string): ItemOp[] => diffs.map((d) => listOp(d, (v: TimelineItemInterface) => timelineItem(v, me)));

function snapshot(o: Open) {
	setSnapshot(`timeline:${o.key}`, { kind: 'snapshot', items: o.items, pagination: o.pagination } satisfies TimelineEvent);
}

topicStarter('timeline', async (topic, rest) => {
	const [roomId, threadRoot] = rest.split('|');
	const key = keyOf(roomId, threadRoot);
	const me = ctx.userId ?? '';
	const sparePromise = spare.get(key);
	spare.delete(key);
	// The room list syncs one event per room, so a burst of messages looks like a gap and the SDK
	// drops the cached timeline. An open room gets its own subscription with a bigger window.
	if (!threadRoot) {
		openRooms.add(roomId);
		ctx.roomList?.setRoomSubscriptions([roomId]).catch(() => {});
	}
	const pending = sparePromise ?? create(roomId, threadRoot);
	opening.set(key, pending);
	let timeline: TimelineInterface;
	try {
		timeline = await pending;
	} catch (e) {
		if (!threadRoot) {
			openRooms.delete(roomId);
			try {
				ctx.roomList?.removeRoomSubscriptions([roomId]);
			} catch {}
		}
		throw e;
	} finally {
		if (opening.get(key) === pending) opening.delete(key);
	}
	const o: Open = { key, timeline, items: [], pagination: 'idle', handles: [], queue: Promise.resolve() };
	open.set(key, o);

	let first = true;
	const asked = new Set<string>();
	o.handles.push(
		await timeline.addListener({
			onUpdate(diffs: TimelineDiff[]) {
				const ops = toOps(diffs, me);
				// In place: what goes out is copied by postMessage.
				o.items = applyOps(o.items, ops);
				// What's shown is searchable: new messages, edits and removals alike.
				const touched = ops.flatMap((op) => ('values' in op ? op.values : 'value' in op ? [op.value] : []));
				if (touched.length) void indexItems(roomId, touched);
				// Replies only know what they quote once asked: fetch any that aren't loaded.
				for (const op of ops) {
					const added = 'values' in op ? op.values : 'value' in op ? [op.value] : [];
					for (const it of added) {
						if (it.kind !== 'event' || !it.eventId || !it.replyTo || it.replyTo.state === 'ready' || asked.has(it.eventId)) continue;
						asked.add(it.eventId);
						timeline.fetchDetailsForEvent(it.eventId).catch(() => {});
					}
				}
				if (first) {
					first = false;
					emit(topic, { kind: 'snapshot', items: o.items, pagination: o.pagination } satisfies TimelineEvent);
				} else {
					emitDelta(topic, { kind: 'diff', ops } satisfies TimelineEvent);
					snapshot(o);
				}
			}
		})
	);
	// An empty timeline gets no initial diff.
	if (first) {
		first = false;
		emit(topic, { kind: 'snapshot', items: [], pagination: o.pagination } satisfies TimelineEvent);
	}

	try {
		o.handles.push(
			await timeline.subscribeToBackPaginationStatus({
				onUpdate(status: { tag: string; inner?: { hitTimelineStart?: boolean } }) {
					const state: PaginationState =
						status.tag === PaginationStatus_Tags.Paginating
							? 'loading'
							: status.inner?.hitTimelineStart
								? 'start'
								: 'idle';
					o.pagination = state;
					emitDelta(topic, { kind: 'pagination', state } satisfies TimelineEvent);
					snapshot(o);
				}
			})
		);
	} catch {
		// Not available for every focus (e.g. threads paginate without a status stream).
	}

	return () => {
		for (const h of o.handles) h.cancel();
		open.delete(key);
		if (!threadRoot) {
			openRooms.delete(roomId);
			try {
				ctx.roomList?.removeRoomSubscriptions([roomId]);
			} catch {}
		}
	};
	// A room you just left stays open a minute: a quick look elsewhere and back (or hovering it
	// first) is instant. Only two: each open timeline holds its share of the SDK's memory, and
	// six cost some 60 MB for little gain over two.
}, { ms: 60_000, max: 2, only: (rest) => !rest.includes('|') });

// The session is ready (and rooms can open) a moment before the room list service exists: rooms
// opened in that moment get their subscription now.
whenReady(() => {
	if (openRooms.size) ctx.roomList?.setRoomSubscriptions([...openRooms]).catch(() => {});
});

whenStopped(() => {
	for (const o of open.values()) for (const h of o.handles) h.cancel();
	open.clear();
	spare.clear();
});

// ---------------------------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------------------------

function itemRef(o: Open | undefined, itemId: string): InstanceType<typeof EventOrTransactionId.EventId> | InstanceType<typeof EventOrTransactionId.TransactionId> {
	const item = o?.items.find((i) => i.id === itemId);
	if (item?.kind === 'event') {
		if (item.eventId) return new EventOrTransactionId.EventId({ eventId: item.eventId });
		if (item.txnId) return new EventOrTransactionId.TransactionId({ transactionId: item.txnId });
	}
	// Fall back to treating it as an event id (e.g. from a permalink).
	return new EventOrTransactionId.EventId({ eventId: itemId });
}

// Searching an encrypted room: the server can't read it, so walk its history here, decrypted,
// on a timeline of its own. Pages land in the SDK's event cache, so later searches are quicker.
// Progress and results so far go out on `search:<id>` after every page; `cancelSearch` stops it.
const searches = new Set<string>();

handle('cancelSearch', (id: string) => void searches.delete(id));

handle('searchRoom', async (a: { id: string; roomId: string; term: string; maxEvents?: number }) => {
	const me = ctx.userId ?? '';
	searches.add(a.id);
	const timeline = await create(a.roomId).catch((e) => {
		searches.delete(a.id);
		throw e;
	});
	const items: TItem[] = [];
	const h = await timeline.addListener({ onUpdate: (diffs: TimelineDiff[]) => void applyOps(items, toOps(diffs, me)) });
	const words = a.term.toLowerCase().split(/\s+/).filter(Boolean);
	const text = (e: TItem) => {
		if (e.kind !== 'event') return '';
		const c = e.content;
		return (c.type === 'text' ? c.body : c.type === 'media' ? `${c.caption ?? ''} ${c.filename}` : c.type === 'poll' ? c.question : '').toLowerCase();
	};
	const report = (done: boolean, complete: boolean) => {
		const events = items.filter((e): e is TEvent => e.kind === 'event');
		const hits = events.filter((e) => !!e.eventId && words.every((w) => text(e).includes(w)));
		emit(`search:${a.id}`, { results: hits.toReversed().slice(0, 200), scanned: events.length, done, complete }, { snapshot: false });
	};
	try {
		const max = a.maxEvents ?? 5000;
		let complete = false;
		while (!complete && searches.has(a.id) && items.length < max) {
			complete = await timeline.paginateBackwards(100);
			void indexItems(a.roomId, items);
			report(false, complete);
		}
		report(true, complete);
	} finally {
		searches.delete(a.id);
		h.cancel();
	}
});

/**
 * The latest message in a room that isn't a chat update, for the room list when its latest event
 * is one and updates are hidden: from what the room has cached, then up to three pages more.
 */
export async function lastMessage(roomId: string): Promise<MessagePreview | undefined> {
	const me = ctx.userId ?? '';
	const timeline = await create(roomId);
	const items: TItem[] = [];
	let arrived!: () => void;
	const first = new Promise<void>((r) => (arrived = r));
	const h = await timeline.addListener({
		onUpdate: (diffs: TimelineDiff[]) => {
			applyOps(items, toOps(diffs, me));
			arrived();
		}
	});
	const find = () => items.findLast((i): i is TEvent => i.kind === 'event' && !(i.content.type === 'notice' && i.content.update) && i.content.type !== 'unsupported');
	try {
		// An empty cache sends nothing: don't wait on it for long.
		await Promise.race([first, new Promise((r) => setTimeout(r, 1500))]);
		for (let page = 0; !find() && page < 3; page++) {
			const start = await timeline.paginateBackwards(20);
			// The page's items can arrive just after it says it's done.
			await new Promise((r) => setTimeout(r, 200));
			if (start) break;
		}
		const e = find();
		if (!e) return undefined;
		return {
			senderId: e.senderId,
			senderName: e.senderName,
			isOwn: e.isOwn,
			text: previewOf(e.content),
			ts: e.ts,
			isEvent: e.content.type === 'notice' || e.content.type === 'call',
			thumb: thumbOf(e.content)
		};
	} finally {
		h.cancel();
	}
}

handle('paginateForward', async (a: { roomId: string; threadRoot: string; count: number }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	return t.paginateForwards(a.count);
});

handle('pin', async (a: { roomId: string; eventId: string; pinned: boolean }) => {
	const t = await timelineFor(a.roomId);
	if (a.pinned) await t.pinEvent(a.eventId);
	else await t.unpinEvent(a.eventId);
});

handle('paginate', async (a: { roomId: string; threadRoot?: string; count: number }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	const o = open.get(keyOf(a.roomId, a.threadRoot));
	if (o && a.threadRoot) {
		o.pagination = 'loading';
		emitDelta(`timeline:${o.key}`, { kind: 'pagination', state: 'loading' } satisfies TimelineEvent);
	}
	let hitStart = false;
	try {
		hitStart = await t.paginateBackwards(a.count);
	} finally {
		// Pages served from the local cache don't go through the status stream, so settle it here
		// (and after a failure, which would otherwise leave it loading).
		if (o) {
			o.pagination = hitStart ? 'start' : 'idle';
			emitDelta(`timeline:${o.key}`, { kind: 'pagination', state: o.pagination } satisfies TimelineEvent);
			snapshot(o);
		}
	}
	return hitStart;
});

const escapeAttr = (s: string) => s.replace(/[&"<>]/g, (c) => ({ '&': '&amp;', '"': '&quot;', '<': '&lt;', '>': '&gt;' })[c]!);

/** Markdown to HTML with custom emoji as inline images (the SDK's own Markdown can't add them). */
function withEmotes(body: string, emotes: Record<string, string>): string | undefined {
	// Characters of no use in a message stand in for the emoji, so Markdown leaves their names alone.
	const used: string[] = [];
	const md = body.replace(/:([a-z0-9_-]+):/gi, (all, code: string) => (emotes[code] ? String.fromCodePoint(0xf0000 + used.push(code) - 1) : all));
	if (!used.length) return undefined;
	const each = (s: string, f: (code: string) => string) => s.replace(/[\u{f0000}-\u{ffffd}]/gu, (c) => (used[c.codePointAt(0)! - 0xf0000] ? f(used[c.codePointAt(0)! - 0xf0000]) : c));
	// In code and inside tags (a link's address) they're what was typed.
	const typed = (marked.parse(md, { async: false, gfm: true, breaks: true }) as string).replace(/<code[^>]*>[\s\S]*?<\/code>|<[^>]*>/g, (m) => each(m.replace(/%F3%B[0-9A-F](?:%[89AB][0-9A-F]){2}/g, decodeURIComponent), (c) => `:${c}:`));
	const html = each(typed, (c) => `<img data-mx-emoticon src="${escapeAttr(emotes[c])}" alt=":${escapeAttr(c)}:" title=":${escapeAttr(c)}:" height="32" />`).trim();
	// A single paragraph goes without its <p>, as the SDK's own Markdown does.
	const single = html.match(/^<p>([\s\S]*)<\/p>$/);
	return single && !single[1].includes('<p>') ? single[1] : html;
}

function content(
	body: string,
	kind: OutgoingMessage['kind'],
	mentions?: OutgoingMessage['mentions'],
	plain = false,
	emotes?: Record<string, string>
): RoomMessageEventContentWithoutRelationInterface {
	const html = !plain && emotes ? withEmotes(body, emotes) : undefined;
	let c = html
		? kind === 'emote'
			? messageEventContentFromHtmlAsEmote(body, html)
			: messageEventContentFromHtml(body, html)
		: plain
		? messageEventContentNew(kind === 'emote' ? new MessageType.Emote({ content: { body, formatted: undefined } }) : new MessageType.Text({ content: { body, formatted: undefined } }))
		: kind === 'emote'
			? messageEventContentFromMarkdownAsEmote(body)
			: messageEventContentFromMarkdown(body);
	if (mentions) c = c.withMentions({ userIds: mentions.userIds, room: mentions.room });
	return c;
}

/** A caption's HTML when it has custom emoji; without, the SDK makes it from the Markdown. */
function formattedCaption(caption: string | undefined, emotes?: Record<string, string>) {
	const html = caption && emotes ? withEmotes(caption, emotes) : undefined;
	return html ? { format: new MessageFormat.Html(), body: html } : undefined;
}

handle('send', async (m: OutgoingMessage) => {
	const t = await timelineFor(m.roomId, m.threadRoot);
	const c = content(m.body, m.kind, m.mentions, m.plain, m.emotes);
	if (m.replyTo) await t.sendReply(c, m.replyTo);
	else await t.send(c);
});

handle('edit', async (a: { roomId: string; threadRoot?: string; itemId: string; body: string; caption?: boolean; mentions?: OutgoingMessage['mentions']; emotes?: Record<string, string> }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	const o = open.get(keyOf(a.roomId, a.threadRoot));
	await t.edit(
		itemRef(o, a.itemId),
		a.caption
			? createCaptionEdit(a.body, formattedCaption(a.body, a.emotes), a.mentions)
			: new EditedContent.RoomMessage({ content: content(a.body, 'text', a.mentions, false, a.emotes) })
	);
});

handle('sendSticker', async (a: { roomId: string; threadRoot?: string; url: string; body: string; info?: Record<string, unknown> }) => {
	const c: Record<string, unknown> = { body: a.body, url: a.url, info: a.info ?? {} };
	if (a.threadRoot) c['m.relates_to'] = { rel_type: 'm.thread', event_id: a.threadRoot, is_falling_back: true, 'm.in_reply_to': { event_id: a.threadRoot } };
	await getRoom(a.roomId).sendRaw('m.sticker', JSON.stringify(c), undefined);
});

handle('redact', async (a: { roomId: string; threadRoot?: string; itemId: string; reason?: string }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	await t.redactEvent(itemRef(open.get(keyOf(a.roomId, a.threadRoot)), a.itemId), a.reason);
});

handle('react', async (a: { roomId: string; threadRoot?: string; itemId: string; key: string }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	await t.toggleReaction(itemRef(open.get(keyOf(a.roomId, a.threadRoot)), a.itemId), a.key);
	void requireClient().addRecentEmoji(a.key).catch(() => {});
});

handle('retrySend', async (a: { roomId: string; threadRoot?: string; itemId: string }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	await t.retrySend(itemRef(open.get(keyOf(a.roomId, a.threadRoot)), a.itemId), new SendTarget.Event());
});

// A read receipt says what you've seen. `fully` also moves your fully-read marker, which is
// where the "New" divider sits: done when you mark a room read, or leave it having read it.
// A chat's own receipt (its conversation hides thread replies) is for the main thread only, and
// a server counts newer replies in threads as unread after it: a chat with new thread replies
// stayed unread once you'd read it. The chat as a whole is marked with the room's receipt, which
// is unthreaded, on its newest event.
handle('markRead', async (a: { roomId: string; threadRoot?: string; fully?: boolean }) => {
	const type = (await privacy()).readReceipts === false ? ReceiptType.ReadPrivate : ReceiptType.Read;
	// Both, for the chat: the conversation's own receipt is the one the SDK counts this client's
	// unread from (it can't place the room's when that's on a thread reply), and the room's is the
	// one the server counts from.
	await (await timelineFor(a.roomId, a.threadRoot)).markAsRead(type);
	if (!a.threadRoot) await getRoom(a.roomId).markAsRead(type);
	if (a.fully && !a.threadRoot) {
		// The SDK's markAsRead doesn't move the fully-read marker; set it on the newest event.
		const o = open.get(keyOf(a.roomId));
		let latest = o?.items.findLast((i) => i.kind === 'event' && !!i.eventId && !i.isLocal);
		let eventId = latest?.kind === 'event' ? latest.eventId : undefined;
		if (!eventId) {
			const page = await cs<{ chunk: { event_id: string }[] }>('GET', `/_matrix/client/v3/rooms/${encodeURIComponent(a.roomId)}/messages?dir=b&limit=1`);
			eventId = page.chunk[0]?.event_id;
		}
		if (eventId) await cs('POST', `/_matrix/client/v3/rooms/${encodeURIComponent(a.roomId)}/read_markers`, { 'm.fully_read': eventId });
	}
});

handle('pollVote', async (a: { roomId: string; pollId: string; answers: string[] }) => {
	const t = await timelineFor(a.roomId);
	await t.sendPollResponse(a.pollId, a.answers);
});

handle('eventSource', async (a: { roomId: string; threadRoot?: string; eventId: string }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	const item = await t.getEventTimelineItemByEventId(a.eventId);
	return { original: item.lazyProvider.debugInfo().originalJson, latest: item.lazyProvider.latestJson() };
});

// Forwarding sends the message's content again, as is, without its relations (reply, thread, edit).
handle('forward', async (a: { roomId: string; threadRoot?: string; eventId: string; to: string }) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	const item = await t.getEventTimelineItemByEventId(a.eventId);
	const json = item.lazyProvider.latestJson() ?? item.lazyProvider.debugInfo().originalJson;
	if (!json) throw new Error('Message not available');
	const event = JSON.parse(json) as { type: string; content: Record<string, unknown> };
	let c = (event.content['m.new_content'] as Record<string, unknown> | undefined) ?? event.content;
	c = { ...c };
	delete c['m.relates_to'];
	delete c['m.new_content'];
	await getRoom(a.to).sendRaw(event.type === 'm.room.encrypted' ? 'm.room.message' : event.type, JSON.stringify(c), undefined);
});

handle('report', (a: { roomId: string; eventId: string; reason?: string }) => getRoom(a.roomId).reportContent(a.eventId, a.reason));
handle('ignoreUser', (userId: string) => (rememberLatestAgain(), requireClient().ignoreUser(userId)));
handle('unignoreUser', (userId: string) => (rememberLatestAgain(), requireClient().unignoreUser(userId)));
handle('ignoredUsers', () => requireClient().ignoredUsers());

handle('typing', async (a: { roomId: string; typing: boolean }) => {
	if (a.typing && (await privacy()).typing === false) return;
	await getRoom(a.roomId).typingNotice(a.typing);
});

handle('recentEmojis', async () => (await requireClient().getRecentEmojis()).map((e: { emoji: string }) => e.emoji));

// Uploads ----------------------------------------------------------------------------------

const uploads = new Map<string, SendAttachmentJoinHandleInterface>();

handle('sendAttachment', async (a: OutgoingAttachment) => {
	const t = await timelineFor(a.roomId, a.threadRoot);
	const params = {
		source: new UploadSource.Data({ bytes: a.data, filename: a.filename }),
		caption: a.caption || undefined,
		formattedCaption: formattedCaption(a.caption, a.emotes),
		mentions: a.caption ? a.mentions : undefined,
		inReplyTo: a.replyTo,
		extraContentJson: undefined
	};
	const thumb = a.thumbnail ? new UploadSource.Data({ bytes: a.thumbnail.data, filename: `thumbnail-${a.filename}.jpg` }) : undefined;
	const size = BigInt(a.data.byteLength);
	let job: SendAttachmentJoinHandleInterface;
	switch (a.kind) {
		case 'image':
			job = t.sendImage(params, thumb, {
				height: a.height === undefined ? undefined : BigInt(a.height),
				width: a.width === undefined ? undefined : BigInt(a.width),
				mimetype: a.mimetype,
				size,
				thumbnailInfo: a.thumbnail
					? { height: BigInt(a.thumbnail.height), width: BigInt(a.thumbnail.width), mimetype: a.thumbnail.mimetype, size: BigInt(a.thumbnail.data.byteLength) }
					: undefined,
				thumbnailSource: undefined,
				blurhash: a.blurhash,
				isAnimated: a.mimetype === 'image/gif' ? true : undefined
			});
			break;
		case 'video':
			job = t.sendVideo(params, thumb, {
				duration: a.durationMs,
				height: a.height === undefined ? undefined : BigInt(a.height),
				width: a.width === undefined ? undefined : BigInt(a.width),
				mimetype: a.mimetype,
				size,
				thumbnailInfo: a.thumbnail
					? { height: BigInt(a.thumbnail.height), width: BigInt(a.thumbnail.width), mimetype: a.thumbnail.mimetype, size: BigInt(a.thumbnail.data.byteLength) }
					: undefined,
				thumbnailSource: undefined,
				blurhash: a.blurhash,
				circle: false
			});
			break;
		case 'audio':
			job = t.sendAudio(params, { duration: a.durationMs, size, mimetype: a.mimetype });
			break;
		default:
			job = t.sendFile(params, { mimetype: a.mimetype, size, thumbnailInfo: undefined, thumbnailSource: undefined });
	}
	uploads.set(a.localId, job);
	// Progress shows on the local echo in the timeline; this resolves once the upload is queued, so
	// several go out in the order they were added, and one that can't be queued says so.
	try {
		await job.join();
		emit(`upload:${a.localId}`, { current: 1, total: 1, done: true }, { snapshot: false });
	} catch (e) {
		emit(`upload:${a.localId}`, { current: 0, total: 1, error: String(e) }, { snapshot: false });
		throw e;
	} finally {
		uploads.delete(a.localId);
	}
});

handle('cancelAttachment', (localId: string) => {
	uploads.get(localId)?.cancel();
	uploads.delete(localId);
});
