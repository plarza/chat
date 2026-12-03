import Foundation
import MatrixRustSDK

/// A timeline item as the app shows it: plain values, made off the main actor.
nonisolated struct TItem: Identifiable, Equatable, Sendable {
    enum Kind: Equatable, Sendable {
        case event(TEvent)
        case day(Date)
        case readMarker
        case start
    }
    let id: String
    let kind: Kind

    var event: TEvent? { if case .event(let e) = kind { e } else { nil } }
}

nonisolated struct MediaRef: Equatable, Hashable, Sendable {
    /// The SDK's `MediaSource` as JSON, so it can cross threads.
    var json: String
    var width: Int?
    var height: Int?
}

/// What's written with a photo or file.
nonisolated struct Caption: Equatable, Hashable, Sendable {
    var body: String
    var html: String?
}

nonisolated enum TContent: Equatable, Sendable {
    case text(body: String, html: String?, kind: TextKind)
    case image(media: MediaRef, thumb: MediaRef?, caption: Caption?, filename: String)
    case video(media: MediaRef, thumb: MediaRef?, caption: Caption?, filename: String)
    case file(media: MediaRef, filename: String, size: Int?, caption: Caption?)
    case audio(media: MediaRef, filename: String, voice: Bool, caption: Caption?)
    case sticker(media: MediaRef, body: String)
    case location(body: String)
    case poll(question: String, answers: [String])
    /// `update`: a change to the chat itself (who's in it, names, topic, settings), not something said.
    case notice(String, update: Bool = false)
    case call(String)
    case redacted
    case utd(String)
    case unsupported

    enum TextKind: Sendable { case text, notice, emote }

    var caption: Caption? {
        switch self {
        case .image(_, _, let c, _), .video(_, _, let c, _), .file(_, _, _, let c), .audio(_, _, _, let c): c
        default: nil
        }
    }
    /// What it says in words, if anything: its text, or the caption on its photo or file.
    var words: String? { if case .text(let body, _, _) = self { body } else { caption?.body } }

    var html: String? { if case .text(_, let html, _) = self { html } else { caption?.html } }

    /// Notices and state changes sit in the middle of the timeline, small.
    var isEvent: Bool { switch self { case .notice, .call: true; default: false } }
}

/// A message's picture, for where the message is shown small (a reply, the chat list, pinned
/// messages): a photo, a video's still frame, or a sticker.
nonisolated struct Still: Equatable, Hashable, Sendable {
    var media: MediaRef
    var video = false
}

nonisolated extension TContent {
    var still: Still? {
        switch self {
        case .image(let media, let thumb, _, _): Still(media: thumb ?? media)
        case .video(_, let thumb?, _, _): Still(media: thumb, video: true)
        case .sticker(let media, _): Still(media: media)
        default: nil
        }
    }
}

nonisolated struct TQuote: Equatable, Sendable {
    var eventId: String
    var senderId: String?
    var senderName: String?
    var text: String
    var ready: Bool
    /// The picture it has, shown beside the words.
    var still: Still? = nil
}

nonisolated struct TReaction: Equatable, Sendable, Identifiable {
    var key: String
    var count: Int
    var mine: Bool
    /// Who reacted (user IDs), first first.
    var senders: [String] = []
    var id: String { key }
}

/// Someone who has read up to a message, and when. Their name and picture come with the member list.
nonisolated struct TReceipt: Equatable, Sendable, Identifiable {
    var userId: String
    var date: Date?
    var name: String?
    var avatar: String?
    var id: String { userId }
    var displayName: String { name ?? userId }
}

nonisolated struct TEvent: Equatable, Sendable {
    var eventId: String?
    var txnId: String?
    var senderId: String
    var senderName: String?
    var senderAvatar: String?
    var isOwn: Bool
    var date: Date
    var content: TContent
    var edited: Bool
    var editable: Bool
    var canReply: Bool
    var reactions: [TReaction]
    /// Who has read this far and no further, latest first.
    var readBy: [TReceipt]
    var sending: Bool
    var failed: Bool
    var replyTo: TQuote?
    var threadCount: Int
    var threadLatest: String?
    var jumbo: Bool

    var displayName: String { senderName ?? senderId }
}

nonisolated enum Convert {
    static func date(_ ts: UInt64) -> Date { Date(timeIntervalSince1970: TimeInterval(ts) / 1000) }

    static func name(_ p: ProfileDetails) -> String? {
        if case .ready(let displayName, _, _, _, _) = p { return displayName }
        return nil
    }

    static func avatar(_ p: ProfileDetails) -> String? {
        if case .ready(_, _, let avatarUrl, _, _) = p { return avatarUrl }
        return nil
    }

    private static func html(_ f: FormattedBody?) -> String? {
        guard let f, case .html = f.format else { return nil }
        return f.body
    }

    private static func ref(_ s: MediaSource, _ w: UInt64?, _ h: UInt64?) -> MediaRef {
        MediaRef(json: s.toJson(), width: w.map(Int.init), height: h.map(Int.init))
    }

    /// Some clients repeat the file's name as its caption: that's none.
    private static func caption(_ body: String?, _ formatted: FormattedBody?, _ filename: String) -> Caption? {
        guard let body, !body.isEmpty, body != filename else { return nil }
        return Caption(body: body, html: html(formatted))
    }

    static func message(_ m: MessageType) -> TContent {
        switch m {
        case .text(let c): return .text(body: c.body, html: html(c.formatted), kind: .text)
        case .notice(let c): return .text(body: c.body, html: html(c.formatted), kind: .notice)
        case .emote(let c): return .text(body: c.body, html: html(c.formatted), kind: .emote)
        case .image(let c):
            return .image(media: ref(c.source, c.info?.width, c.info?.height),
                          thumb: c.info?.thumbnailSource.map { ref($0, c.info?.thumbnailInfo?.width ?? c.info?.width, c.info?.thumbnailInfo?.height ?? c.info?.height) },
                          caption: caption(c.caption, c.formattedCaption, c.filename), filename: c.filename)
        case .video(let c):
            return .video(media: ref(c.source, c.info?.width, c.info?.height),
                          thumb: c.info?.thumbnailSource.map { ref($0, c.info?.width, c.info?.height) },
                          caption: caption(c.caption, c.formattedCaption, c.filename), filename: c.filename)
        case .file(let c): return .file(media: ref(c.source, nil, nil), filename: c.filename, size: c.info?.size.map(Int.init), caption: caption(c.caption, c.formattedCaption, c.filename))
        case .audio(let c): return .audio(media: ref(c.source, nil, nil), filename: c.filename, voice: c.voice != nil, caption: caption(c.caption, c.formattedCaption, c.filename))
        case .location(let c): return .location(body: c.body)
        case .gallery(let c): return .text(body: c.body, html: html(c.formatted), kind: .text)
        case .other(_, let body): return .text(body: body, html: nil, kind: .text)
        }
    }

    static func content(_ c: TimelineItemContent, sender: String) -> TContent {
        switch c {
        case .msgLike(let m):
            switch m.kind {
            case .message(let content): return message(content.msgType)
            case .sticker(let body, let info, let source): return .sticker(media: ref(source, info.width, info.height), body: body)
            case .poll(let question, _, _, let answers, _, _, _): return .poll(question: question, answers: answers.map(\.text))
            case .redacted: return .redacted
            case .unableToDecrypt(let msg): return .utd(utd(msg))
            case .liveLocation: return .notice("\(sender) is sharing their live location")
            case .other: return .unsupported
            }
        case .roomMembership(let userId, let name, let change, let reason):
            let who = name ?? userId
            let verb: String = switch change {
            case .joined: "joined"
            case .left: "left"
            case .banned: "was banned"
            case .unbanned: "was unbanned"
            case .kicked: "was removed"
            case .invited: "was invited"
            case .kickedAndBanned: "was removed and banned"
            case .invitationAccepted: "accepted an invite"
            case .invitationRejected: "declined an invite"
            case .invitationRevoked: "had their invite withdrawn"
            case .knocked: "asked to join"
            case .knockAccepted: "was let in"
            case .knockRetracted: "stopped asking to join"
            case .knockDenied: "was turned away"
            default: "changed their membership"
            }
            return .notice("\(who) \(verb)" + (reason.map { ": \($0)" } ?? ""), update: true)
        case .profileChange(let displayName, let prev, _, _):
            if displayName != prev {
                if let displayName, let prev { return .notice("\(prev) is now \(displayName)", update: true) }
                if let displayName { return .notice("\(sender) set their name to \(displayName)", update: true) }
                return .notice("\(prev ?? sender) removed their display name", update: true)
            }
            return .notice("\(sender) changed their avatar", update: true)
        case .state(_, let content): return .notice(state(content, sender), update: true)
        case .callInvite: return .call("\(sender) started a call")
        case .rtcNotification: return .call("\(sender) started a call")
        case .failedToParseMessageLike, .failedToParseState: return .unsupported
        }
    }

    private static func utd(_ msg: EncryptedMessage) -> String {
        guard case .megolmV1AesSha2(_, let cause) = msg else { return "Unable to decrypt" }
        return switch cause {
        case .sentBeforeWeJoined: "Sent before you joined"
        case .verificationViolation: "Sender identity changed"
        case .unsignedDevice: "Unverified sender device"
        case .unknownDevice: "Unknown sender device"
        case .historicalMessageAndBackupIsDisabled: "Key storage off"
        case .withheldForUnverifiedOrInsecureDevice: "Withheld from unverified devices"
        case .withheldBySender: "Withheld by sender"
        case .historicalMessageAndDeviceIsUnverified: "Verify to decrypt"
        case .malformed: "Damaged in sending"
        default: "Unable to decrypt"
        }
    }

    private static func state(_ s: OtherState, _ who: String) -> String {
        switch s {
        case .roomName(let name): name.map { "\(who) renamed the room to “\($0)”" } ?? "\(who) removed the room name"
        case .roomTopic(let topic): topic.map { "\(who) changed the topic to “\($0)”" } ?? "\(who) removed the topic"
        case .roomAvatar: "\(who) changed the room avatar"
        case .roomCreate: "\(who) created the room"
        case .roomEncryption: "\(who) turned on end-to-end encryption"
        case .roomJoinRules: "\(who) changed who can join"
        case .roomHistoryVisibility: "\(who) changed who can read history"
        case .roomPowerLevels: "\(who) changed permissions"
        case .roomPinnedEvents: "\(who) changed the pinned messages"
        case .roomCanonicalAlias: "\(who) changed the room address"
        case .roomTombstone: "\(who) upgraded this room"
        case .roomGuestAccess: "\(who) changed guest access"
        case .roomServerAcl: "\(who) changed the server access list"
        case .roomThirdPartyInvite(let name): "\(who) invited \(name ?? "someone")"
        case .spaceChild: "\(who) changed the space's rooms"
        case .spaceParent: "\(who) changed which spaces this room is in"
        // Never the event's type: people read these, and "im.ponies.room_emotes" means nothing.
        case .custom(let type): type == "im.ponies.room_emotes" ? "\(who) changed the chat’s emoji" : "\(who) changed the room settings"
        default: "\(who) changed the room settings"
        }
    }

    /// A line about the chat itself, rather than something said.
    static func isUpdate(_ c: TimelineItemContent) -> Bool {
        if case .notice(_, update: true) = content(c, sender: "") { true } else { false }
    }

    /// One line, for the room list and reply quotes.
    static func preview(_ t: TContent) -> String {
        switch t {
        case .text(let body, _, let kind): kind == .emote ? "* \(body)" : body
        case .image(_, _, let caption, _): caption?.body ?? "Photo"
        case .video(_, _, let caption, _): caption?.body ?? "Video"
        case .file(_, let filename, _, let caption): caption?.body ?? filename
        case .audio(_, _, let voice, let caption): caption?.body ?? (voice ? "Voice message" : "Audio")
        case .sticker: "Sticker"
        case .location: "Location"
        case .poll(let q, _): q
        case .redacted: "Deleted"
        case .utd: "Encrypted message"
        case .notice(let s, _), .call(let s): s
        case .unsupported: ""
        }
    }

    private static func quote(_ id: String, _ d: EmbeddedEventDetails) -> TQuote {
        if case .ready(let content, let sender, let profile, _, _) = d {
            let name = name(profile) ?? sender
            let c = self.content(content, sender: name)
            return TQuote(eventId: id, senderId: sender, senderName: name, text: preview(c), ready: true, still: c.still)
        }
        return TQuote(eventId: id, senderName: nil, text: "", ready: false)
    }

    static func event(_ e: EventTimelineItem, me: String) -> TEvent {
        let name = name(e.senderProfile)
        let content = content(e.content, sender: name ?? e.sender)
        var msg: MsgLikeContent?
        if case .msgLike(let m) = e.content { msg = m }
        var edited = false
        if case .message(let c)? = msg?.kind { edited = c.isEdited }
        var eventId: String?
        var txnId: String?
        switch e.eventOrTransactionId {
        case .eventId(let id): eventId = id
        case .transactionId(let id): txnId = id
        }
        var sending = !e.isRemote
        var failed = false
        switch e.localSendState {
        case .notSentYet?: sending = true
        case .sendingFailed?: failed = true; sending = false
        case .sent?: sending = false
        case nil: break
        }
        var jumbo = false
        if case .text(let body, let html, _) = content, html == nil, body.count <= 32 { jumbo = e.lazyProvider.containsOnlyEmojis() }
        // Not yours, and not the sender's: whoever wrote it has read it.
        let receipts = e.readReceipts.filter { $0.key != me && $0.key != e.sender }.sorted { ($0.value.timestamp ?? 0) > ($1.value.timestamp ?? 0) }
            .map { TReceipt(userId: $0.key, date: $0.value.timestamp.map(date)) }
        return TEvent(
            eventId: eventId, txnId: txnId, senderId: e.sender, senderName: name, senderAvatar: avatar(e.senderProfile),
            isOwn: e.isOwn, date: date(e.timestamp), content: content, edited: edited, editable: e.isEditable,
            canReply: e.canBeRepliedTo,
            reactions: e.reactions.map { r in TReaction(key: r.key, count: r.senders.count, mine: r.senders.contains { $0.senderId == me }, senders: r.senders.map(\.senderId)) },
            readBy: receipts, sending: sending, failed: failed,
            replyTo: msg?.inReplyTo.map { quote($0.eventId(), $0.event()) },
            threadCount: msg?.threadSummary.map { Int($0.numReplies()) } ?? 0,
            threadLatest: msg?.threadSummary.flatMap { s in
                let q = quote("", s.latestEvent())
                return q.ready ? "\(q.senderName ?? ""): \(q.text)" : nil
            },
            jumbo: jumbo
        )
    }

    static func item(_ item: TimelineItem, me: String) -> TItem {
        let id = item.uniqueId().id
        if let e = item.asEvent() { return TItem(id: id, kind: .event(event(e, me: me))) }
        switch item.asVirtual() {
        case .dateDivider(let ts)?: return TItem(id: id, kind: .day(date(ts)))
        case .readMarker?: return TItem(id: id, kind: .readMarker)
        default: return TItem(id: id, kind: .start)
        }
    }
}
