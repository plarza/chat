// SDK records -> plain protocol data.

import type { ListOp, MediaInfo, MediaRef, SendState, TContent, TEmbedded, TEvent, TItem, TReaction } from '#lib/protocol.ts';
import { errorMessage } from './hub';
import {
	EmbeddedEventDetails_Tags,
	EncryptedMessage_Tags,
	UtdCause,
	EventOrTransactionId_Tags,
	EventSendState_Tags,
	MembershipChange,
	MessageFormat_Tags,
	MessageType_Tags,
	MsgLikeKind_Tags,
	OtherState_Tags,
	ProfileDetails_Tags,
	ShieldState_Tags,
	TimelineItemContent_Tags,
	VirtualTimelineItem_Tags,
	type EmbeddedEventDetails,
	type EncryptedMessage,
	type EventTimelineItem,
	type FormattedBody,
	type MediaSourceInterface,
	type MessageType,
	type ProfileDetails,
	type TimelineItemContent,
	type TimelineItemInterface
} from './sdk';

export const ts = (v: bigint | number | undefined) => (v === undefined ? 0 : Number(v));

/** One of the SDK's VectorDiffs (the room list's or a timeline's) as a list op, its values mapped. */
export function listOp<S, T>(diff: { tag: string; inner?: unknown }, map: (v: S) => T): ListOp<T> {
	const { values, value, ...rest } = (diff.inner ?? {}) as { values?: S[]; value?: S };
	const op = diff.tag[0].toLowerCase() + diff.tag.slice(1);
	return { op, ...rest, ...(values && { values: values.map(map) }), ...(value !== undefined && { value: map(value) }) } as ListOp<T>;
}

export function profileOf(p: ProfileDetails): { name?: string; avatar?: string; ambiguous?: boolean } {
	if (p.tag === ProfileDetails_Tags.Ready) {
		return { name: p.inner.displayName, avatar: p.inner.avatarUrl, ambiguous: p.inner.displayNameAmbiguous };
	}
	return {};
}

const html = (f: FormattedBody | undefined) => (f && f.format.tag === MessageFormat_Tags.Html ? f.body : undefined);
const media = (s: MediaSourceInterface) => s.toJson();
const dur = (d: { secs?: bigint; nanos?: number } | number | bigint | undefined) => {
	if (d === undefined) return undefined;
	if (typeof d === 'number' || typeof d === 'bigint') return Number(d);
	return Number(d.secs ?? 0n) * 1000 + Math.round((d.nanos ?? 0) / 1e6);
};

function messageContent(m: MessageType, mentions?: string[]): TContent {
	switch (m.tag) {
		case MessageType_Tags.Text:
			return { type: 'text', kind: 'text', body: m.inner.content.body, html: html(m.inner.content.formatted), mentions };
		case MessageType_Tags.Notice:
			return { type: 'text', kind: 'notice', body: m.inner.content.body, html: html(m.inner.content.formatted), mentions };
		case MessageType_Tags.Emote:
			return { type: 'text', kind: 'emote', body: m.inner.content.body, html: html(m.inner.content.formatted), mentions };
		case MessageType_Tags.Image: {
			const c = m.inner.content;
			const info: MediaInfo = {
				source: media(c.source),
				thumbnail: c.info?.thumbnailSource ? media(c.info.thumbnailSource) : undefined,
				mimetype: c.info?.mimetype,
				size: c.info?.size === undefined ? undefined : Number(c.info.size),
				width: c.info?.width === undefined ? undefined : Number(c.info.width),
				height: c.info?.height === undefined ? undefined : Number(c.info.height),
				blurhash: c.info?.blurhash,
				animated: c.info?.isAnimated
			};
			return { type: 'media', kind: 'image', filename: c.filename, caption: c.caption, captionHtml: html(c.formattedCaption), media: info };
		}
		case MessageType_Tags.Video: {
			const c = m.inner.content;
			return {
				type: 'media',
				kind: 'video',
				filename: c.filename,
				caption: c.caption,
				captionHtml: html(c.formattedCaption),
				media: {
					source: media(c.source),
					thumbnail: c.info?.thumbnailSource ? media(c.info.thumbnailSource) : undefined,
					mimetype: c.info?.mimetype,
					size: c.info?.size === undefined ? undefined : Number(c.info.size),
					width: c.info?.width === undefined ? undefined : Number(c.info.width),
					height: c.info?.height === undefined ? undefined : Number(c.info.height),
					blurhash: c.info?.blurhash,
					durationMs: dur(c.info?.duration as never)
				}
			};
		}
		case MessageType_Tags.Audio: {
			const c = m.inner.content;
			return {
				type: 'media',
				kind: c.voice ? 'voice' : 'audio',
				filename: c.filename,
				caption: c.caption,
				captionHtml: html(c.formattedCaption),
				media: {
					source: media(c.source),
					mimetype: c.info?.mimetype,
					size: c.info?.size === undefined ? undefined : Number(c.info.size),
					durationMs: dur(c.info?.duration as never)
				},
				waveform: c.audio?.waveform?.map(Number)
			};
		}
		case MessageType_Tags.File: {
			const c = m.inner.content;
			return {
				type: 'media',
				kind: 'file',
				filename: c.filename,
				caption: c.caption,
				captionHtml: html(c.formattedCaption),
				media: {
					source: media(c.source),
					thumbnail: c.info?.thumbnailSource ? media(c.info.thumbnailSource) : undefined,
					mimetype: c.info?.mimetype,
					size: c.info?.size === undefined ? undefined : Number(c.info.size)
				}
			};
		}
		case MessageType_Tags.Location:
			return { type: 'location', body: m.inner.content.body, geoUri: m.inner.content.geoUri };
		case MessageType_Tags.Gallery:
			return { type: 'text', kind: 'text', body: m.inner.content.body, html: html(m.inner.content.formatted) };
		default:
			return { type: 'text', kind: 'text', body: (m.inner as { body?: string }).body ?? '' };
	}
}

const membershipVerb: Partial<Record<MembershipChange, string>> = {
	[MembershipChange.Joined]: 'joined',
	[MembershipChange.Left]: 'left',
	[MembershipChange.Banned]: 'was banned',
	[MembershipChange.Unbanned]: 'was unbanned',
	[MembershipChange.Kicked]: 'was removed',
	[MembershipChange.Invited]: 'was invited',
	[MembershipChange.KickedAndBanned]: 'was removed and banned',
	[MembershipChange.InvitationAccepted]: 'accepted an invite',
	[MembershipChange.InvitationRejected]: 'declined an invite',
	[MembershipChange.InvitationRevoked]: 'had their invite withdrawn',
	[MembershipChange.Knocked]: 'asked to join',
	[MembershipChange.KnockAccepted]: 'was let in',
	[MembershipChange.KnockRetracted]: 'stopped asking to join',
	[MembershipChange.KnockDenied]: 'was turned away'
};

export function itemContent(c: TimelineItemContent, senderName: string): TContent {
	switch (c.tag) {
		case TimelineItemContent_Tags.MsgLike: {
			const k = c.inner.content.kind;
			switch (k.tag) {
				case MsgLikeKind_Tags.Message:
					return messageContent(k.inner.content.msgType, k.inner.content.mentions?.userIds);
				case MsgLikeKind_Tags.Sticker:
					return {
						type: 'media',
						kind: 'sticker',
						filename: k.inner.body,
						media: {
							source: media(k.inner.source),
							mimetype: k.inner.info.mimetype,
							width: k.inner.info.width === undefined ? undefined : Number(k.inner.info.width),
							height: k.inner.info.height === undefined ? undefined : Number(k.inner.info.height)
						}
					};
				case MsgLikeKind_Tags.Poll: {
					const votes = k.inner.votes as Map<string, string[]>;
					return {
						type: 'poll',
						question: k.inner.question,
						maxSelections: Number(k.inner.maxSelections),
						ended: k.inner.endTime !== undefined,
						answers: k.inner.answers.map((a) => {
							const voters = votes.get(a.id) ?? [];
							return { id: a.id, text: a.text, votes: voters.length, mine: false };
						})
					};
				}
				case MsgLikeKind_Tags.Redacted:
					return { type: 'redacted' };
				case MsgLikeKind_Tags.UnableToDecrypt:
					return { type: 'utd', cause: utdCause(k.inner.msg) };
				case MsgLikeKind_Tags.LiveLocation:
					return { type: 'notice', text: `${senderName} is sharing their live location` };
				default:
					return { type: 'unsupported', eventType: 'message' };
			}
		}
		case TimelineItemContent_Tags.RoomMembership: {
			const who = c.inner.userDisplayName ?? c.inner.userId;
			const verb = c.inner.change === undefined ? 'changed their membership' : (membershipVerb[c.inner.change] ?? 'changed their membership');
			const reason = c.inner.reason ? `: ${c.inner.reason}` : '';
			return { type: 'notice', text: `${who} ${verb}${reason}`, userId: c.inner.userId, update: true };
		}
		case TimelineItemContent_Tags.ProfileChange: {
			const p = c.inner;
			if (p.displayName !== p.prevDisplayName) {
				if (!p.displayName) return { type: 'notice', text: `${p.prevDisplayName} removed their display name`, update: true };
				if (!p.prevDisplayName) return { type: 'notice', text: `${senderName} set their name to ${p.displayName}`, update: true };
				return { type: 'notice', text: `${p.prevDisplayName} is now ${p.displayName}`, update: true };
			}
			return { type: 'notice', text: `${senderName} changed their avatar`, update: true };
		}
		case TimelineItemContent_Tags.State:
			return { type: 'notice', text: stateText(c.inner.content, senderName), update: true };
		case TimelineItemContent_Tags.CallInvite:
			return { type: 'call', text: `${senderName} started a call`, active: false };
		case TimelineItemContent_Tags.RtcNotification:
			return { type: 'call', text: `${senderName} started a call`, active: c.inner.activeMembers.length > 0 };
		case TimelineItemContent_Tags.FailedToParseMessageLike:
			return { type: 'unsupported', eventType: c.inner.eventType };
		case TimelineItemContent_Tags.FailedToParseState:
			return { type: 'unsupported', eventType: c.inner.eventType };
		default:
			return { type: 'unsupported', eventType: 'unknown' };
	}
}

const utdReasons: Record<number, string> = {
	[UtdCause.SentBeforeWeJoined]: 'Sent before you joined',
	[UtdCause.VerificationViolation]: 'Sender identity changed',
	[UtdCause.UnsignedDevice]: 'Unverified sender device',
	[UtdCause.UnknownDevice]: 'Unknown sender device',
	[UtdCause.HistoricalMessageAndBackupIsDisabled]: 'Key storage off',
	[UtdCause.WithheldForUnverifiedOrInsecureDevice]: 'Withheld from unverified devices',
	[UtdCause.WithheldBySender]: 'Withheld by sender',
	[UtdCause.HistoricalMessageAndDeviceIsUnverified]: 'Verify to decrypt',
	[UtdCause.Malformed]: 'Damaged in sending'
};

function utdCause(msg: EncryptedMessage): string {
	if (msg.tag === EncryptedMessage_Tags.MegolmV1AesSha2) return utdReasons[msg.inner.cause] ?? 'Unable to decrypt';
	return 'Unable to decrypt';
}

function stateText(s: { tag: string; inner?: any }, who: string): string {
	switch (s.tag) {
		case OtherState_Tags.RoomName:
			return s.inner.name ? `${who} renamed the room to “${s.inner.name}”` : `${who} removed the room name`;
		case OtherState_Tags.RoomTopic:
			return s.inner.topic ? `${who} changed the topic to “${s.inner.topic}”` : `${who} removed the topic`;
		case OtherState_Tags.RoomAvatar:
			return `${who} changed the room avatar`;
		case OtherState_Tags.RoomCreate:
			return `${who} created the room`;
		case OtherState_Tags.RoomEncryption:
			return `${who} turned on end-to-end encryption`;
		case OtherState_Tags.RoomJoinRules:
			return `${who} changed who can join`;
		case OtherState_Tags.RoomHistoryVisibility:
			return `${who} changed who can read history`;
		case OtherState_Tags.RoomPowerLevels:
			return `${who} changed permissions`;
		case OtherState_Tags.RoomPinnedEvents:
			return `${who} changed the pinned messages`;
		case OtherState_Tags.RoomCanonicalAlias:
			return `${who} changed the room address`;
		case OtherState_Tags.RoomTombstone:
			return `${who} upgraded this room`;
		case OtherState_Tags.RoomGuestAccess:
			return `${who} changed guest access`;
		case OtherState_Tags.RoomServerAcl:
			return `${who} changed the server access list`;
		case OtherState_Tags.RoomThirdPartyInvite:
			return `${who} invited ${s.inner.displayName ?? 'someone'}`;
		case OtherState_Tags.SpaceChild:
			return `${who} changed the space's rooms`;
		case OtherState_Tags.SpaceParent:
			return `${who} changed which spaces this room is in`;
		case OtherState_Tags.Custom:
			// Never the event's type: people read these, and "im.ponies.room_emotes" means nothing.
			return s.inner.eventType === 'im.ponies.room_emotes' ? `${who} changed the chat’s emoji` : `${who} changed the room settings`;
		default:
			return `${who} changed the room settings`;
	}
}

/** One line of text for room list previews and reply quotes. */
export function previewText(c: TimelineItemContent): string {
	return previewOf(itemContent(c, 'Someone'));
}

/** The same line, from content already converted. */
export function previewOf(t: TContent): string {
	switch (t.type) {
		case 'text':
			return t.kind === 'emote' ? `* ${t.body}` : t.body;
		case 'media':
			return t.caption || { image: 'Photo', video: 'Video', audio: 'Audio', voice: 'Voice message', file: t.filename, sticker: 'Sticker' }[t.kind];
		case 'location':
			return 'Location';
		case 'poll':
			return t.question;
		case 'redacted':
			return 'Deleted';
		case 'utd':
			return 'Encrypted message';
		case 'notice':
		case 'call':
			return t.text;
		default:
			return '';
	}
}

/** The thumbnail for a photo, video or sticker, if the content is one. */
export function thumbOf(c: TContent): MediaRef | undefined {
	if (c.type !== 'media' || !['image', 'video', 'sticker'].includes(c.kind)) return undefined;
	return c.media.thumbnail ?? (c.kind === 'video' ? undefined : c.media.source);
}

function embedded(id: string, d: EmbeddedEventDetails): TEmbedded {
	switch (d.tag) {
		case EmbeddedEventDetails_Tags.Ready: {
			const p = profileOf(d.inner.senderProfile);
			return {
				eventId: id,
				senderId: d.inner.sender,
				senderName: p.name,
				preview: previewText(d.inner.content),
				thumb: thumbOf(itemContent(d.inner.content, p.name ?? d.inner.sender)),
				state: 'ready'
			};
		}
		case EmbeddedEventDetails_Tags.Pending:
			return { eventId: id, preview: '', state: 'pending' };
		default:
			return { eventId: id, preview: '', state: 'unavailable' };
	}
}

function sendState(s: EventTimelineItem['localSendState']): SendState | undefined {
	if (!s) return undefined;
	switch (s.tag) {
		case EventSendState_Tags.NotSentYet: {
			const p = s.inner.progress?.progress;
			return { state: 'sending', progress: p ? { current: Number(p.current), total: Number(p.total) } : undefined };
		}
		case EventSendState_Tags.SendingFailed:
			return { state: 'failed', error: errorMessage(s.inner.error) || 'Failed to send', recoverable: s.inner.isRecoverable };
		case EventSendState_Tags.Sent:
			return { state: 'sent' };
	}
}

const shieldReasons: Record<string, string> = {
	AuthenticityNotGuaranteed: 'Authenticity unknown',
	UnknownDevice: 'Unknown device',
	UnsignedDevice: 'Unverified device',
	UnverifiedIdentity: 'Unverified user',
	SentInClear: 'Not encrypted',
	VerificationViolation: 'Identity changed',
	MismatchedSender: 'Sender mismatch'
};

function eventItem(e: EventTimelineItem, uniqueId: string, me: string): TEvent {
	const profile = profileOf(e.senderProfile);
	const name = profile.name ?? e.sender;
	const content = itemContent(e.content, name);
	const msg =
		e.content.tag === TimelineItemContent_Tags.MsgLike ? e.content.inner.content : undefined;

	const reactions: TReaction[] = e.reactions.map((r) => ({
		key: r.key,
		count: r.senders.length,
		senders: r.senders.map((s) => s.senderId),
		mine: r.senders.some((s) => s.senderId === me)
	}));

	const receipts = [...(e.readReceipts as Map<string, { timestamp?: bigint }>).entries()]
		// Not yours, and not the sender's: whoever wrote it has read it.
		.filter(([user]) => user !== me && user !== e.sender)
		.sort((a, b) => ts(b[1].timestamp) - ts(a[1].timestamp))
		.map(([userId, r]) => ({ userId, ts: ts(r.timestamp) }));

	let shield: TEvent['shield'];
	try {
		const s = e.lazyProvider.getShields(false);
		if (s.tag === ShieldState_Tags.Red || s.tag === ShieldState_Tags.Grey) {
			const code = String((s.inner as { code: unknown }).code);
			shield = { level: s.tag === ShieldState_Tags.Red ? 'red' : 'grey', reason: shieldReasons[code] ?? code };
		}
	} catch {}

	let jumbo = false;
	if (content.type === 'text' && !content.html && content.body.length <= 32) {
		try {
			jumbo = e.lazyProvider.containsOnlyEmojis();
		} catch {}
	}

	const id = e.eventOrTransactionId;
	const eventId = id.tag === EventOrTransactionId_Tags.EventId ? id.inner.eventId : undefined;
	const txnId = id.tag === EventOrTransactionId_Tags.TransactionId ? id.inner.transactionId : undefined;

	let edited = false;
	if (msg && msg.kind.tag === MsgLikeKind_Tags.Message) edited = msg.kind.inner.content.isEdited;
	if (msg && msg.kind.tag === MsgLikeKind_Tags.Poll) edited = msg.kind.inner.hasBeenEdited;

	return {
		kind: 'event',
		id: uniqueId,
		eventId,
		txnId,
		senderId: e.sender,
		senderName: profile.name,
		senderAvatar: profile.avatar,
		nameAmbiguous: profile.ambiguous,
		isOwn: e.isOwn,
		ts: ts(e.timestamp),
		content,
		edited,
		editable: e.isEditable,
		canReply: e.canBeRepliedTo,
		reactions,
		readBy: receipts,
		send: sendState(e.localSendState) ?? (e.isRemote ? undefined : { state: 'sending' }),
		replyTo: msg?.inReplyTo ? embedded(msg.inReplyTo.eventId(), msg.inReplyTo.event()) : undefined,
		threadRoot: msg?.threadRoot,
		thread: msg?.threadSummary
			? {
					count: Number(msg.threadSummary.numReplies()),
					latest: embedded('', msg.threadSummary.latestEvent())
				}
			: undefined,
		shield,
		jumbo,
		isLocal: !e.isRemote
	};
}

/** Convert a timeline item. Frees the SDK object: it isn't needed once converted. */
export function timelineItem(item: TimelineItemInterface, me: string): TItem {
	const uid = item.uniqueId().id;
	try {
		const ev = item.asEvent();
		if (ev) return eventItem(ev, uid, me);
		const v = item.asVirtual();
		if (v) {
			switch (v.tag) {
				case VirtualTimelineItem_Tags.DateDivider:
					return { kind: 'day', id: uid, ts: ts(v.inner.ts) };
				case VirtualTimelineItem_Tags.ReadMarker:
					return { kind: 'readMarker', id: uid };
				case VirtualTimelineItem_Tags.TimelineStart:
					return { kind: 'start', id: uid };
			}
		}
		return { kind: 'start', id: uid };
	} finally {
		(item as { uniffiDestroy?: () => void }).uniffiDestroy?.();
	}
}
