// The wire protocol between the UI (any number of tabs) and the SDK worker.
//
// uniffi objects can't cross postMessage, so everything here is plain, structured-cloneable
// data. The worker owns every SDK object and sends the UI snapshots and diffs.

// ---------------------------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------------------------

export type SessionStatus = 'booting' | 'signedOut' | 'restoring' | 'ready' | 'error';
export type SyncStatus = 'idle' | 'running' | 'offline' | 'error' | 'terminated';

export interface SessionState {
	status: SessionStatus;
	userId?: string;
	deviceId?: string;
	homeserver?: string;
	displayName?: string;
	avatarUrl?: string;
	sync: SyncStatus;
	/** The SDK's debounced "something is syncing" signal, for a subtle spinner. */
	syncing: boolean;
	error?: string;
}

export const expiredLogin = 'Sign-in changed. Select the homeserver again.';

export interface LoginDetails {
	flowId: string;
	homeserver: string;
	supportsOAuth: boolean;
	supportsPassword: boolean;
	slidingSync: boolean;
}

// ---------------------------------------------------------------------------------------------
// Encryption
// ---------------------------------------------------------------------------------------------

export type VerificationStatus = 'unknown' | 'verified' | 'unverified';
export type RecoveryStatus = 'unknown' | 'enabled' | 'disabled' | 'incomplete';
export type BackupStatus =
	| 'unknown'
	| 'creating'
	| 'enabling'
	| 'resuming'
	| 'enabled'
	| 'downloading'
	| 'disabling';

export interface CryptoState {
	verification: VerificationStatus;
	recovery: RecoveryStatus;
	backup: BackupStatus;
	/** Whether another device could verify this one. */
	hasOtherDevices?: boolean;
	/** In-flight setup of recovery (key backup + secret storage). */
	enabling?: { step: string; done?: number; total?: number };
}

export interface VerificationRequestInfo {
	flowId: string;
	senderId: string;
	senderName?: string;
	deviceId: string;
	deviceName?: string;
}

export type VerificationFlow =
	| { step: 'idle' }
	| { step: 'requesting'; userId?: string }
	| { step: 'incoming'; request: VerificationRequestInfo }
	/** Both sides are ready: pick emoji or QR. `qr` is the code to show, if the other side can scan. */
	| { step: 'ready'; qr?: Uint8Array }
	| { step: 'sas'; emojis?: { symbol: string; description: string }[]; decimals?: number[] }
	/** The other device scanned our QR code: ask whether it shows a confirmation. */
	| { step: 'qrScanned' }
	| { step: 'waiting' }
	| { step: 'done' }
	| { step: 'cancelled'; reason?: string }
	| { step: 'failed'; reason?: string };

export interface IdentityReset {
	kind: 'oauth' | 'password';
	/** For OAuth: where the user approves the reset. */
	approvalUrl?: string;
}

// ---------------------------------------------------------------------------------------------
// Rooms and spaces
// ---------------------------------------------------------------------------------------------

export type Membership = 'invited' | 'joined' | 'left' | 'knocked' | 'banned';
export type NotificationMode = 'all' | 'mentions' | 'mute';

export interface MessagePreview {
	senderId: string;
	senderName?: string;
	isOwn: boolean;
	text: string;
	ts: number;
	sending?: boolean;
	/** A room event (membership, settings) rather than a message: no sender prefix. */
	isEvent?: boolean;
	/** A chat update (who joined or left, name, topic, picture): hidden with Show chat updates off. */
	update?: boolean;
	/** A photo, video or sticker: its thumbnail to show beside the preview. */
	thumb?: MediaRef;
	/** Its custom emoji, by shortcode (":box:") to mxc. */
	emotes?: Record<string, string>;
}

export interface NotificationSettingsState {
	groups: 'all' | 'mentions' | 'mute';
	dms: 'all' | 'mentions' | 'mute';
	userMention: boolean;
	roomMention: boolean;
	invites: boolean;
	calls: boolean;
	keywords: string[];
}

export interface Notice {
	/** The tab that should show it. */
	tab?: string;
	roomId: string;
	title: string;
	body: string;
	icon?: string;
	mention: boolean;
}

export interface RoomSummary {
	id: string;
	name: string;
	avatarUrl?: string;
	topic?: string;
	alias?: string;
	isDm: boolean;
	isSpace: boolean;
	isEncrypted: boolean;
	isPublic?: boolean;
	isFavourite: boolean;
	isLowPriority: boolean;
	membership: Membership;
	inviterId?: string;
	inviterName?: string;
	/** Other members, for DM names and avatars. */
	heroes: { userId: string; displayName?: string; avatarUrl?: string }[];
	memberCount: number;
	unread: { messages: number; notifications: number; mentions: number; marked: boolean };
	notificationMode?: NotificationMode;
	latest?: MessagePreview;
	/** Its history was read and has no message: until then, an unknown latest is still loading. */
	empty?: boolean;
	/** When `latest` is a chat update, the latest message before it, for Show chat updates off. */
	lastMessage?: MessagePreview;
	call: { active: boolean; participants: string[] };
	successor?: string;
	/** Pinned event ids, oldest pin first. */
	pinned: string[];
}

/** A change to an ordered list (room ids, a timeline's items), mirroring the SDK's VectorDiff. */
export type ListOp<T = string> =
	| { op: 'append' | 'reset'; values: T[] }
	| { op: 'clear' | 'popFront' | 'popBack' }
	| { op: 'pushFront' | 'pushBack'; value: T }
	| { op: 'insert' | 'set'; index: number; value: T }
	| { op: 'remove'; index: number }
	| { op: 'truncate'; length: number };

/** Apply a list's ops to it, in place. */
export function applyOps<T>(out: T[], ops: ListOp<T>[]): T[] {
	for (const o of ops) {
		switch (o.op) {
			case 'reset': out.length = 0; out.push(...o.values); break;
			case 'append': out.push(...o.values); break;
			case 'clear': out.length = 0; break;
			case 'pushFront': out.unshift(o.value); break;
			case 'pushBack': out.push(o.value); break;
			case 'popFront': out.shift(); break;
			case 'popBack': out.pop(); break;
			case 'insert': out.splice(o.index, 0, o.value); break;
			case 'set': out[o.index] = o.value; break;
			case 'remove': out.splice(o.index, 1); break;
			case 'truncate': out.length = Math.min(out.length, o.length); break;
		}
	}
	return out;
}

export type RoomsEvent =
	| { kind: 'snapshot'; order: string[]; rooms: RoomSummary[]; loaded: boolean }
	| { kind: 'delta'; ops: ListOp[]; rooms: RoomSummary[]; loaded: boolean };

export interface Space {
	id: string;
	name: string;
	avatarUrl?: string;
	topic?: string;
	/** Nesting depth: 0 for top-level spaces. */
	level: number;
	/** Every room and subspace below this space, at any depth. */
	descendants: string[];
	memberCount: number;
}

export interface SpaceChild {
	id: string;
	name: string;
	avatarUrl?: string;
	topic?: string;
	isSpace: boolean;
	memberCount: number;
	joined: boolean;
	via: string[];
}

// ---------------------------------------------------------------------------------------------
// Timeline
// ---------------------------------------------------------------------------------------------

/** A serialized MediaSource (its JSON), for loading media back through the SDK. */
export type MediaRef = string;

export interface MediaInfo {
	source: MediaRef;
	thumbnail?: MediaRef;
	mimetype?: string;
	size?: number;
	width?: number;
	height?: number;
	blurhash?: string;
	durationMs?: number;
	animated?: boolean;
}

export type MessageKind = 'text' | 'notice' | 'emote';

export type TContent =
	| { type: 'text'; kind: MessageKind; body: string; html?: string; mentions?: string[] }
	| {
			type: 'media';
			kind: 'image' | 'video' | 'audio' | 'voice' | 'file' | 'sticker';
			filename: string;
			caption?: string;
			captionHtml?: string;
			media: MediaInfo;
			waveform?: number[];
	  }
	| { type: 'location'; body: string; geoUri: string }
	| {
			type: 'poll';
			question: string;
			answers: { id: string; text: string; votes: number; mine: boolean }[];
			ended: boolean;
			maxSelections: number;
	  }
	| { type: 'redacted'; reason?: string }
	| { type: 'utd'; cause: string }
	/** Room state, membership and profile changes, already described in words. */
	/** `update`: a change to the chat itself (who's in it, names, topic, settings), not something said. */
	| { type: 'notice'; text: string; userId?: string; update?: boolean }
	| { type: 'call'; text: string; active: boolean }
	| { type: 'unsupported'; eventType: string };

export interface TReaction {
	key: string;
	count: number;
	senders: string[];
	mine: boolean;
}

/** A compact view of another event: the one replied to, or a thread's latest reply. */
export interface TEmbedded {
	eventId: string;
	senderId?: string;
	senderName?: string;
	preview: string;
	/** A photo, video or sticker: its thumbnail to show beside the preview. */
	thumb?: MediaRef;
	state: 'ready' | 'pending' | 'unavailable';
}

export type SendState =
	| { state: 'sending'; progress?: { current: number; total: number } }
	| { state: 'failed'; error: string; recoverable: boolean }
	| { state: 'sent' };

/** A message the search found. */
export interface MessageHit {
	/** Absent while history can still insert hits before this one. */
	cursor?: string;
	roomId: string;
	eventId: string;
	senderId: string;
	senderName?: string;
	senderAvatar?: string;
	ts: number;
	text: string;
	/** Its custom emoji, by shortcode (":box:") to mxc, as its HTML draws them. */
	emotes?: Record<string, string>;
}

export interface TEvent {
	kind: 'event';
	id: string;
	eventId?: string;
	txnId?: string;
	senderId: string;
	senderName?: string;
	senderAvatar?: string;
	/** Two members share this display name: show the user id too. */
	nameAmbiguous?: boolean;
	isOwn: boolean;
	ts: number;
	content: TContent;
	edited: boolean;
	editable: boolean;
	canReply: boolean;
	reactions: TReaction[];
	/** Users whose read receipt is on this event, most recent first. */
	/** Who has read up to here, most recent first, and when. */
	readBy: { userId: string; ts: number }[];
	send?: SendState;
	replyTo?: TEmbedded;
	threadRoot?: string;
	thread?: { count: number; latest?: TEmbedded };
	/** Encryption warning, if any. */
	shield?: { level: 'red' | 'grey'; reason: string };
	/** The SDK says the body is only emoji: show it large. */
	jumbo?: boolean;
	isLocal: boolean;
}

export type TVirtual =
	| { kind: 'day'; id: string; ts: number }
	| { kind: 'readMarker'; id: string }
	| { kind: 'start'; id: string };

export type TItem = TEvent | TVirtual;

export type ItemOp = ListOp<TItem>;

export type PaginationState = 'idle' | 'loading' | 'start';

/**
 * A timeline's list: a snapshot, then diffs on it. Each version of the list has a number (`v`), and
 * a diff goes from one (`base`) to the next: it applies only to the list it was made from. A diff
 * that doesn't follow on from what a subscriber has means its copy is wrong, and it asks for the
 * whole list again (`timelineSnapshot`), rather than showing what applying it would make.
 */
export type TimelineEvent =
	| { kind: 'snapshot'; v: number; items: TItem[]; pagination: PaginationState; fullyRead?: string | null }
	| { kind: 'diff'; base: number; v: number; ops: ItemOp[] }
	| { kind: 'pagination'; state: PaginationState };

/** A timeline as a subscriber holds it. */
export type TimelineState = Extract<TimelineEvent, { kind: 'snapshot' }>;

/**
 * The timeline after `e`: `stale` when `e` is a diff that doesn't follow on from `s` (or
 * there's no `s` yet). A snapshot older than `s` changes nothing.
 */
export function applyTimeline(s: TimelineState | undefined, e: TimelineEvent): TimelineState | 'stale' {
	switch (e.kind) {
		case 'snapshot':
			return s && s.v > e.v ? s : e;
		case 'diff':
			if (!s) return 'stale';
			// Already applied (a copy made after it): nothing to do.
			if (s.v >= e.v) return s;
			if (s.v !== e.base) return 'stale';
			return { ...s, v: e.v, items: applyOps(s.items.slice(), e.ops) };
		case 'pagination':
			return s ? { ...s, pagination: e.state } : 'stale';
	}
}

export interface Member {
	userId: string;
	displayName?: string;
	avatarUrl?: string;
	membership: 'join' | 'invite' | 'leave' | 'ban' | 'knock';
	powerLevel: number;
	role: 'admin' | 'moderator' | 'user';
	ambiguous: boolean;
}

export interface RoomPermissions {
	canSend: boolean;
	canRedactOther: boolean;
	canInvite: boolean;
	canKick: boolean;
	canBan: boolean;
	canPin: boolean;
	canStartCall: boolean;
	canChangeName: boolean;
	canChangeTopic: boolean;
}

// ---------------------------------------------------------------------------------------------
// Sending
// ---------------------------------------------------------------------------------------------

export interface OutgoingMessage {
	transactionId?: string;
	roomId: string;
	/** Send into this thread. */
	threadRoot?: string;
	/** Markdown. */
	body: string;
	kind?: MessageKind;
	/** Send the body as it is, without Markdown. */
	plain?: boolean;
	/** Custom emoji used in the body, `shortcode -> mxc://`, shown as images. */
	emotes?: Record<string, string>;
	mentions?: { userIds: string[]; room: boolean };
	replyTo?: string;
}

export interface OutgoingAttachment {
	roomId: string;
	threadRoot?: string;
	replyTo?: string;
	/** Client-side id, to match upload progress to the composer tray. */
	localId: string;
	filename: string;
	mimetype: string;
	data: ArrayBuffer;
	/** The message's text (Markdown), with its mentions and custom emoji as in an OutgoingMessage. */
	caption?: string;
	mentions?: OutgoingMessage['mentions'];
	emotes?: OutgoingMessage['emotes'];
	kind: 'image' | 'video' | 'audio' | 'file';
	width?: number;
	height?: number;
	durationMs?: number;
	blurhash?: string;
	/** It moves (an animated WebP): sent with `is_animated`, so clients play it in the timeline. */
	animated?: boolean;
	thumbnail?: { data: ArrayBuffer; mimetype: string; width: number; height: number };
}

// ---------------------------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------------------------

export interface CallStart {
	roomId: string;
	/** Where the Element Call build is served (absolute URL). */
	elementCallUrl: string;
	parentUrl: string;
	intent: 'start' | 'join';
	voiceOnly?: boolean;
	theme: 'light' | 'dark';
	language: string;
}

type CallEvent = { kind: 'toWidget'; message: string } | { kind: 'ended' };

// ---------------------------------------------------------------------------------------------
// RPC
// ---------------------------------------------------------------------------------------------

export interface OAuthStart {
	url: string;
}

/** Every request the UI can make. Each takes one argument and resolves to the return type. */
export interface Api {
	// session
	discover(server: string): LoginDetails;
	startOAuth(args: { flowId: string; redirectUri: string; clientUri: string; clientName: string; logoUri?: string }): OAuthStart;
	finishOAuth(args: { flowId: string; callbackUrl: string }): void;
	abortOAuth(flowId: string): void;
	loginPassword(args: { flowId: string; username: string; password: string; deviceName: string }): void;
	logout(): void;
	accountUrl(): string | undefined;
	setDisplayName(name: string): void;
	setAvatar(args: { data: ArrayBuffer; mimetype: string }): void;
	/** You're using the app: online now, away after five minutes without. */
	presenceActive(): void;
	/** Global account data, as JSON. */
	getAccountData(type: string): unknown;
	setAccountData(args: { type: string; content: unknown }): void;

	// crypto
	recover(key: string): void;
	enableRecovery(passphrase?: string): string;
	resetRecoveryKey(): string;
	resetIdentity(): IdentityReset | undefined;
	confirmIdentityReset(args: { password?: string }): void;
	cancelIdentityReset(): void;
	requestVerification(userId?: string): void;
	acceptVerification(): void;
	startSas(): void;
	scanQr(data: Uint8Array): void;
	confirmQr(): void;
	confirmSas(match: boolean): void;
	cancelVerification(): void;
	dismissVerification(): void;

	// rooms
	joinRoom(args: { idOrAlias: string; via?: string[] }): string;
	leaveRoom(roomId: string): void;
	leftRooms(): { id: string; name: string; avatarUrl?: string; isSpace: boolean; banned: boolean }[];
	forgetRoom(roomId: string): void;
	rejectInvite(roomId: string): void;
	createRoom(args: {
		name?: string;
		topic?: string;
		isPublic: boolean;
		encrypted: boolean;
		invite: string[];
		isDm: boolean;
		isSpace?: boolean;
		/** Add the new room to this space. */
		spaceId?: string;
	}): string;
	dmRoom(userId: string): string | undefined;
	/** `fully` also moves the fully-read marker (the "New" divider). */
	markRead(args: { roomId: string; threadRoot?: string; fully?: boolean }): void;
	setFavourite(args: { roomId: string; favourite: boolean }): void;
	setLowPriority(args: { roomId: string; lowPriority: boolean }): void;
	setMarkedUnread(args: { roomId: string; unread: boolean }): void;
	setNotificationMode(args: { roomId: string; mode: NotificationMode | 'default' }): void;
	setRoomName(args: { roomId: string; name: string }): void;
	setRoomTopic(args: { roomId: string; topic: string }): void;
	invite(args: { roomId: string; userId: string }): void;
	kick(args: { roomId: string; userId: string; reason?: string }): void;
	ban(args: { roomId: string; userId: string; reason?: string }): void;
	roomPacks(roomId: string): { type: string; state_key: string; content: Record<string, unknown> }[];
	isBridged(roomId: string): boolean;
	permissions(roomId: string): RoomPermissions;
	members(roomId: string): Member[];
	searchUsers(args: { term: string; limit: number }): { userId: string; displayName?: string; avatarUrl?: string }[];
	profile(userId: string): { userId: string; displayName?: string; avatarUrl?: string };
	spaceChildren(spaceId: string): SpaceChild[];
	/** Puts a room in a space; `move` takes it out of the other spaces it was in first. */
	addToSpace(args: { roomId: string; spaceId: string; move?: boolean }): void;
	removeFromSpace(args: { roomId: string; spaceId: string }): void;
	/** The ids of the spaces you can put rooms in. */
	editableSpaces(): string[];
	permalink(args: { roomId: string; eventId?: string }): string;

	// timeline
	/** Resolves true once the start of the room is reached. */
	paginate(args: { roomId: string; threadRoot?: string; count: number }): boolean;
	/** A timeline topic's whole list again, sent on it to every subscriber (see `TimelineEvent`). */
	timelineSnapshot(args: { topic: string }): void;
	/** For timelines around an event: load newer history. Resolves true at the live end. */
	paginateForward(args: { roomId: string; threadRoot: string; count: number }): boolean;
	pin(args: { roomId: string; eventId: string; pinned: boolean }): void;
	/** Every chat's messages (or one chat's), from this device's own index: the best matches first. */
	/** Newest first. Continue with the last cursor, or recheck the visible prefix while history loads. */
	roomPreview(roomId: string): TItem[];
	searchPage(args: { term: string; roomIds?: string[]; before?: string; showing?: number; limit?: number; advance?: boolean }): {
		hits: MessageHit[]; more: boolean; pending: boolean;
	};
	searchMessages(args: { term: string; roomIds?: string[]; before?: string; showing?: number; limit?: number }): MessageHit[];
	send(message: OutgoingMessage): void;
	sendAttachment(attachment: OutgoingAttachment): void;
	/** `caption`: the message is a photo or file, and the body its caption. */
	edit(args: { roomId: string; threadRoot?: string; itemId: string; body: string; caption?: boolean; mentions?: { userIds: string[]; room: boolean }; emotes?: Record<string, string> }): void;
	sendSticker(args: { transactionId?: string; roomId: string; threadRoot?: string; replyTo?: string; url: string; body: string; info?: Record<string, unknown> }): void;
	redact(args: { roomId: string; threadRoot?: string; itemId: string; reason?: string }): void;
	react(args: { roomId: string; threadRoot?: string; itemId: string; key: string }): void;
	retrySend(args: { roomId: string; threadRoot?: string; itemId: string }): void;
	typing(args: { roomId: string; typing: boolean }): void;
	pollVote(args: { roomId: string; pollId: string; answers: string[] }): void;
	/** The event's JSON as received, and its latest version if it was edited. */
	eventSource(args: { roomId: string; threadRoot?: string; eventId: string }): { original?: string; latest?: string };
	forward(args: { roomId: string; threadRoot?: string; eventId: string; to: string }): void;
	report(args: { roomId: string; eventId: string; reason?: string }): void;
	ignoreUser(userId: string): void;
	unignoreUser(userId: string): void;
	ignoredUsers(): string[];

	/** Any client-server API request, authenticated as the session. Paths start with /_matrix/. */
	api(args: { method: 'GET' | 'POST' | 'PUT' | 'DELETE'; path: string; body?: unknown }): any;
	/** Sign out devices. Says what's needed if the server wants a password, or can't do it here. */
	deleteDevices(args: { deviceIds: string[]; password?: string }): 'done' | 'password' | 'unsupported';
	/** This tab gained or lost focus, or changed room: decides which tab shows notifications. */
	tabFocus(args: { focused: boolean; roomId?: string }): void;
	notificationSettings(): NotificationSettingsState;
	setNotificationSetting(args: { key: keyof NotificationSettingsState; value: unknown }): void;
	setKeyword(args: { keyword: string; on: boolean }): void;
	/** Upload to the media repository; resolves to the mxc:// URI. */
	uploadMedia(args: { data: ArrayBuffer; mimetype: string }): string;

	// media
	media(args: { source: MediaRef; width?: number; height?: number; animated?: boolean; reload?: boolean }): { data: ArrayBuffer; mimetype?: string };
	mxcThumbnail(args: { mxc: string; size: number }): { data: ArrayBuffer };

	// calls
	startCall(args: CallStart): { callId: string; url: string };
	callMessage(args: { callId: string; message: string }): void;
	endCall(callId: string): void;
}

export type ApiMethod = keyof Api;
export type ApiArg<M extends ApiMethod> = Parameters<Api[M]>[0];

/** Account choices synchronized through Matrix, with defaults applied by the engine. */
export interface SyncedSettings {
	reactions: string[];
	spaceOrder: string[];
	ignored: string[];
	privacy: { readReceipts: boolean; typing: boolean; presence: boolean };
}

/** Topics the UI can subscribe to, and the events each one carries. */
export interface Topics {
	session: SessionState;
	settings: SyncedSettings;
	crypto: CryptoState;
	verification: VerificationFlow;
	rooms: RoomsEvent;
	spaces: Space[];
	/** `timeline:<roomId>` or `timeline:<roomId>|<threadRootId>` */
	timeline: TimelineState;
	/** `typing:<roomId>`: user ids */
	typing: string[];
	/** `call:<callId>` */
	call: CallEvent;
	/** `upload:<localId>` */
	upload: { current: number; total: number; done?: boolean; error?: string };
	/** Something to show as a desktop notification. */
	notify: Notice;
}

export type TopicName = keyof Topics;
export type TopicKey = TopicName | `${TopicName}:${string}`;
export type TopicData<K extends string> = K extends `${infer N}:${string}`
	? N extends TopicName
		? Topics[N]
		: never
	: K extends TopicName
		? Topics[K]
		: never;

export type ToWorker =
	| { t: 'hello'; tabId: string }
	| { t: 'bye' }
	| { t: 'req'; id: number; method: ApiMethod; arg: unknown }
	| { t: 'sub'; topic: string }
	| { t: 'unsub'; topic: string }
	/** Are you there? Answered with `pong` by the worker's own JavaScript, not the SDK. */
	| { t: 'ping' }
	/** Something the worker should have answered never was: close, and have another started. */
	| { t: 'restart'; reason: string };

/** A tab to the broker (worker/broker.ts), which connects every tab to the engine. */
export type ToBroker =
	| { t: 'join'; tabId: string }
	/** This tab runs the engine now. */
	| { t: 'leader'; tabId: string }
	/** This tab's channel to the engine stopped answering: a new one. */
	| { t: 'reconnect'; tabId: string }
	/** The engine is stuck: have the tab running it start another. */
	| { t: 'respawn'; reason: string };

/** The broker to a tab. */
export type FromBroker =
	| { t: 'ready' }
	/** A channel to the engine (the message's one port): use it from now on. */
	| { t: 'port' }
	/** To the tab running the engine: hand the engine this channel (the message's port) to a tab. */
	| { t: 'connect'; tabId: string }
	/** To the tab running the engine: start another. */
	| { t: 'respawn'; reason: string };

/** The tab running the engine, to its worker: a channel to a tab (the message's port). */
export type ToEngine = { t: 'connect' };
/** The engine's worker, to the tab running it: it broke, and is closing. */
export type FromEngine = { t: 'fatal'; reason: string };

export type FromWorker =
	| { t: 'res'; id: number; ok: true; value: unknown }
	| { t: 'res'; id: number; ok: false; error: string }
	| { t: 'ev'; topic: string; data: unknown }
	| { t: 'log'; level: 'info' | 'warn' | 'error'; message: string }
	/** The SDK broke beyond repair (a wasm trap or panic): the worker is closing, and another starts. */
	| { t: 'fatal'; reason: string }
	/** A newer version's worker is waiting for the store: reload onto it. */
	| { t: 'reload' }
	| { t: 'pong' };
