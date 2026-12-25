import AzaStoreRows
import Foundation

// The chat list, timelines, members and search results, from the engine's rows (Rows.swift).

nonisolated extension TItem {
    convenience init(_ r: Row) {
        let kind: Kind = switch r.int(1) {
        case 1: .day(r.date(2))
        case 2: .readMarker
        case 3: .start
        default: .event(TEvent(r))
        }
        self.init(id: r.string(0), kind: kind)
    }
}

nonisolated extension TEvent {
    init(_ r: Row) {
        let sender = r.string(6), state = r.optionalInt(29)
        let latest = r.list(28, TQuote.init).first
        self.init(
            eventId: r.optionalString(4), txnId: r.optionalString(5), senderId: sender, senderName: r.optionalString(7), senderAvatar: r.optionalString(8),
            isOwn: r.has(3, bit: 0), date: r.date(2), content: TContent(r), edited: r.has(3, bit: 1), editable: r.has(3, bit: 2), canReply: r.has(3, bit: 3),
            reactions: r.list(23) {
                let senders = $0.names(2)
                return TReaction(key: $0.string(0), count: senders.count, mine: $0.bool(1), senders: senders)
            },
            readBy: r.list(24) { TReceipt(userId: $0.string(0), date: $0.date(1)) }.filter { $0.userId != sender },
            sending: state == 0, failed: state == 1 || state == 2, replyTo: r.list(25, TQuote.init).first, threadCount: r.int(27),
            threadLatest: latest.flatMap { $0.ready ? "\($0.senderName ?? $0.senderId ?? ""): \($0.text)" : nil }, jumbo: r.has(3, bit: 4),
            mentions: (0...2).contains(r.int(9)) ? r.names(21) : [],
            progress: r.optionalInt(32).flatMap { total in total > 0 ? Double(r.int(31)) / Double(total) : nil },
            duration: r.optionalInt(20).map { Double($0) / 1000 },
            threadFace: latest.flatMap { q in q.senderId.map { TEvent.Face(id: $0, name: q.senderName ?? $0) } })
    }
}

nonisolated extension TQuote {
    init(_ r: Row) {
        let sender = r.optionalString(2)
        self.init(eventId: r.string(0), senderId: sender, senderName: r.optionalString(3) ?? sender, text: r.string(4), ready: r.int(1) == 0,
                  still: r.optionalString(5).map { Still(media: MediaRef(json: $0)) })
    }
}

nonisolated extension TContent {
    init(_ r: Row) {
        let text = r.string(10), html = r.optionalString(11), kind = r.int(9)
        func size(_ json: String) -> MediaRef { MediaRef(json: json, width: r.optionalInt(17), height: r.optionalInt(18)) }
        switch kind {
        case 0, 1, 2:
            self = .text(body: text, html: html, kind: [.text, .notice, .emote][kind])
        case 3...8:
            let file = r.string(12)
            var main = size(r.string(13))
            main.animated = r.has(3, bit: 8)
            main.blurhash = r.optionalString(19)
            let thumb = r.optionalString(14).map(size)
            let caption = text.isEmpty || text == file ? nil : Caption(body: text, html: html)
            self = switch kind {
            case 3: .image(media: main, thumb: thumb, caption: caption, filename: file)
            case 4: .video(media: main, thumb: thumb, caption: caption, filename: file)
            case 5, 6: .audio(media: main, filename: file, voice: kind == 6, caption: caption)
            case 7: .file(media: main, filename: file, size: r.optionalInt(16), caption: caption)
            default: .sticker(media: main, body: file)
            }
        case 9: self = .location(body: text)
        case 10: self = .poll(question: text, answers: r.list(21) { $0.string(1) })
        case 11: self = .redacted
        case 12: self = .utd(text)
        case 13: self = .notice(text, update: r.has(3, bit: 7))
        case 14: self = .call(text)
        default: self = .unsupported
        }
    }
}

nonisolated extension RoomSummary {
    init(_ r: Row) {
        let heroes = r.list(9) { (id: $0.string(0), avatar: $0.optionalString(2)) }
        let isDM = r.has(5, bit: 0), hero = isDM && heroes.count == 1 ? heroes.first : nil
        self.init(
            id: r.string(0), name: r.string(1), avatarURL: r.optionalString(2) ?? hero?.avatar, topic: r.optionalString(3), alias: r.optionalString(4),
            isDM: isDM, isSpace: r.has(5, bit: 1), isEncrypted: r.has(5, bit: 2), isFavourite: r.has(5, bit: 4), isLowPriority: r.has(5, bit: 5),
            isInvite: r.int(6) == 1, inviterName: r.optionalString(8) ?? r.optionalString(7), dmUserId: hero?.id, memberCount: r.int(10),
            unreadMessages: r.int(11), unreadNotifications: r.int(12), unreadMentions: r.int(13), markedUnread: r.has(5, bit: 7),
            mode: ["all": .all, "mentions": .mentions, "mute": .mute][r.string(14)],
            latest: r.list(18, Preview.init).first, pinned: r.names(16), hasCall: r.has(5, bit: 8), lastMessage: r.list(19, Preview.init).first, typing: r.names(20))
    }
}

nonisolated extension RoomSummary.Preview {
    init(_ r: Row) {
        self.init(senderName: r.optionalString(1) ?? r.string(0), isOwn: r.has(4, bit: 0), text: r.string(2), date: r.date(3), sending: r.has(4, bit: 1), failed: r.has(4, bit: 4),
                  isUpdate: r.has(4, bit: 2) || r.has(4, bit: 3), still: r.optionalString(5).map { Still(media: MediaRef(json: $0)) })
    }
}

nonisolated extension SpaceSummary {
    init(_ r: Row) {
        self.init(id: r.string(0), name: r.string(1), avatarURL: r.optionalString(2), level: r.int(4), descendants: r.names(6))
    }
}

/// A change to the chat list, read away from the main thread.
nonisolated struct RoomsChange: Sendable {
    var first = false
    var edits: [Edit] = []
    var rooms: [RoomSummary] = []
    var loaded: Bool?

    init(_ u: TopicUpdate) {
        first = u.first
        for c in u.changes {
            if c.view == 0 { (edits, rooms) = (c.edits, c.rows.map(RoomSummary.init)) }
            else { loaded = c.rows.first?.bool(0) }
        }
    }
}

nonisolated struct RoomMember: Sendable, Identifiable {
    var id: String { userId }
    let userId: String
    let displayName: String?
    let avatarUrl: String?
    let membership: String
    let powerLevel: Int

    init(_ r: Row) {
        (userId, displayName, avatarUrl, membership, powerLevel) = (r.string(0), r.optionalString(1), r.optionalString(2), r.string(3), r.int(4))
    }
}

/// A message found.
nonisolated struct Hit: Sendable, Identifiable, Equatable {
    var id: String { eventId }
    let eventId: String
    let roomId: String
    let senderId: String
    let senderName: String?
    let senderAvatar: String?
    let date: Date
    let text: String
    let emotes: [String: String]
    /// Where the next page starts. Nil while history can still bring one in before it.
    let cursor: String?

    init(_ r: Row) {
        (eventId, roomId, senderId, senderName, senderAvatar) = (r.string(0), r.string(1), r.string(2), r.optionalString(3), r.optionalString(4))
        (date, text, cursor) = (r.date(5), r.string(6), r.optionalString(8))
        emotes = Dictionary(r.list(7) { ($0.string(0), $0.string(1)) }, uniquingKeysWith: { _, last in last })
    }
}

nonisolated extension EngineClient {
    func members(_ room: String) async throws -> [RoomMember] {
        try await list("members", room).first?.rows.map(RoomMember.init) ?? []
    }

    func search(_ query: [String: Any]) async throws -> (hits: [Hit], more: Bool, pending: Bool) {
        let changes = try await list("searchPage", query)
        let about = changes.last?.rows.first
        return (changes.first?.rows.map(Hit.init) ?? [], about?.bool(0) ?? false, about?.bool(1) ?? false)
    }
}
