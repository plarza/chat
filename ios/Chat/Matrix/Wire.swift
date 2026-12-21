import Foundation

/// What the engine sends, as protocol.ts names it (the web app reads the same JSON), and how it
/// becomes the app's own values.
nonisolated enum Wire {
    // MARK: Lists

    /// A change to an ordered list (room ids, a timeline's items).
    enum ListOp<T: Sendable>: Sendable {
        case append([T]), reset([T]), clear, popFront, popBack, pushFront(T), pushBack(T)
        case insert(Int, T), set(Int, T), remove(Int), truncate(Int)

        func map<U: Sendable>(_ f: (T) -> U) -> ListOp<U> {
            switch self {
            case .append(let v): .append(v.map(f))
            case .reset(let v): .reset(v.map(f))
            case .clear: .clear
            case .popFront: .popFront
            case .popBack: .popBack
            case .pushFront(let v): .pushFront(f(v))
            case .pushBack(let v): .pushBack(f(v))
            case .insert(let i, let v): .insert(i, f(v))
            case .set(let i, let v): .set(i, f(v))
            case .remove(let i): .remove(i)
            case .truncate(let n): .truncate(n)
            }
        }
    }

    static func apply<T>(_ ops: [ListOp<T>], to list: inout [T]) {
        for op in ops {
            switch op {
            case .append(let v): list.append(contentsOf: v)
            case .reset(let v): list = v
            case .clear: list.removeAll()
            case .popFront: if !list.isEmpty { list.removeFirst() }
            case .popBack: if !list.isEmpty { list.removeLast() }
            case .pushFront(let v): list.insert(v, at: 0)
            case .pushBack(let v): list.append(v)
            case .insert(let i, let v): if (0...list.count).contains(i) { list.insert(v, at: i) }
            case .set(let i, let v): if list.indices.contains(i) { list[i] = v }
            case .remove(let i): if list.indices.contains(i) { list.remove(at: i) }
            case .truncate(let n): if list.indices.contains(n) { list.removeSubrange(n...) }
            }
        }
    }

    static func date(_ ts: Double) -> Date { Date(timeIntervalSince1970: ts / 1000) }

    // MARK: Session and encryption

    struct Settings: Decodable, Sendable, Equatable {
        struct Privacy: Decodable, Sendable, Equatable {
            let readReceipts: Bool
            let typing: Bool
            let presence: Bool
        }
        let privacy: Privacy
        let reactions: [String]
        let spaceOrder: [String]
        let ignored: [String]
    }

    struct Session: Decodable, Sendable {
        var status: String
        var userId: String?
        var deviceId: String?
        var homeserver: String?
        var displayName: String?
        var avatarUrl: String?
        var sync: String
        var syncing: Bool
        var error: String?
    }

    struct Crypto: Decodable, Sendable, Equatable {
        var verification: String
        var recovery: String
        var backup: String?
        var hasOtherDevices: Bool?
    }

    // MARK: Rooms

    struct Hero: Decodable, Sendable {
        var userId: String
        var displayName: String?
        var avatarUrl: String?
    }

    struct Preview: Decodable, Sendable {
        var senderId: String
        var senderName: String?
        var isOwn: Bool
        var text: String
        var ts: Double
        var sending: Bool?
        var isEvent: Bool?
        var update: Bool?
        var thumb: String?

        var app: RoomSummary.Preview {
            RoomSummary.Preview(senderName: senderName ?? senderId, isOwn: isOwn, text: text, date: Wire.date(ts), sending: sending ?? false,
                                isUpdate: (update ?? false) || (isEvent ?? false), still: thumb.map { Still(media: MediaRef(json: $0)) })
        }
    }

    struct Unread: Decodable, Sendable {
        var messages: Int
        var notifications: Int
        var mentions: Int
        var marked: Bool
    }

    struct Call: Decodable, Sendable { var active: Bool }

    struct Room: Decodable, Sendable {
        var id: String
        var name: String
        var avatarUrl: String?
        var topic: String?
        var alias: String?
        var isDm: Bool
        var isSpace: Bool
        var isEncrypted: Bool
        var isFavourite: Bool
        var isLowPriority: Bool
        var membership: String
        var inviterId: String?
        var inviterName: String?
        var heroes: [Hero]
        var memberCount: Int
        var unread: Unread
        var notificationMode: String?
        var latest: Preview?
        var lastMessage: Preview?
        var call: Call
        var pinned: [String]

        var app: RoomSummary {
            let hero = isDm && heroes.count == 1 ? heroes.first : nil
            return RoomSummary(
                id: id, name: name, avatarURL: avatarUrl ?? hero?.avatarUrl, topic: topic, alias: alias, isDM: isDm, isSpace: isSpace,
                isEncrypted: isEncrypted, isFavourite: isFavourite, isLowPriority: isLowPriority, isInvite: membership == "invited",
                inviterName: inviterName ?? inviterId, dmUserId: hero?.userId, memberCount: memberCount,
                unreadMessages: unread.messages, unreadNotifications: unread.notifications, unreadMentions: unread.mentions,
                markedUnread: unread.marked,
                mode: notificationMode.flatMap { switch $0 { case "all": .all; case "mentions": .mentions; case "mute": .mute; default: nil } },
                latest: latest?.app, pinned: pinned, hasCall: call.active, lastMessage: lastMessage?.app)
        }
    }

    struct RoomsEvent: Decodable, Sendable {
        var kind: String
        var order: [String]?
        var ops: [ListOp<String>]?
        var rooms: [Room]
        var loaded: Bool
    }

    struct Space: Decodable, Sendable {
        var id: String
        var name: String
        var avatarUrl: String?
        var level: Int
        var descendants: [String]

        var app: SpaceSummary { SpaceSummary(id: id, name: name, avatarURL: avatarUrl, level: level, descendants: descendants) }
    }

    // MARK: Timelines

    struct MediaInfo: Decodable, Sendable {
        var source: String
        var thumbnail: String?
        var mimetype: String?
        var size: Int?
        var width: Int?
        var height: Int?
        var durationMs: Double?
        var animated: Bool?
    }

    struct Answer: Decodable, Sendable { var text: String }

    struct Content: Decodable, Sendable {
        var type: String
        var kind: String?
        var body: String?
        var html: String?
        var filename: String?
        var caption: String?
        var captionHtml: String?
        var media: MediaInfo?
        var question: String?
        var answers: [Answer]?
        var cause: String?
        var text: String?
        var update: Bool?

        var app: TContent {
            switch type {
            case "text":
                return .text(body: body ?? "", html: html, kind: kind == "emote" ? .emote : kind == "notice" ? .notice : .text)
            case "media":
                guard let m = media else { return .unsupported }
                let file = filename ?? ""
                let main = MediaRef(json: m.source, width: m.width, height: m.height, animated: m.animated ?? false)
                let thumb = m.thumbnail.map { MediaRef(json: $0, width: m.width, height: m.height) }
                let cap = caption.flatMap { $0.isEmpty || $0 == file ? nil : Caption(body: $0, html: captionHtml) }
                switch kind {
                case "image": return .image(media: main, thumb: thumb, caption: cap, filename: file)
                case "video": return .video(media: main, thumb: thumb, caption: cap, filename: file)
                case "audio", "voice": return .audio(media: main, filename: file, voice: kind == "voice", caption: cap)
                case "sticker": return .sticker(media: main, body: file)
                default: return .file(media: main, filename: file, size: m.size, caption: cap)
                }
            case "location": return .location(body: body ?? "")
            case "poll": return .poll(question: question ?? "", answers: (answers ?? []).map(\.text))
            case "redacted": return .redacted
            case "utd": return .utd(cause ?? "Unable to decrypt")
            case "notice": return .notice(text ?? "", update: update ?? false)
            case "call": return .call(text ?? "")
            default: return .unsupported
            }
        }
    }

    struct Reaction: Decodable, Sendable {
        var key: String
        var count: Int
        var senders: [String]
        var mine: Bool
    }

    struct Embedded: Decodable, Sendable {
        var eventId: String
        var senderId: String?
        var senderName: String?
        var preview: String
        var thumb: String?
        var state: String

        var app: TQuote {
            TQuote(eventId: eventId, senderId: senderId, senderName: senderName ?? senderId, text: preview, ready: state == "ready",
                   still: thumb.map { Still(media: MediaRef(json: $0)) })
        }
    }

    struct Read: Decodable, Sendable {
        var userId: String
        var ts: Double
    }

    struct Send: Decodable, Sendable {
        var state: String
        var error: String?
    }

    struct Thread: Decodable, Sendable {
        var count: Int
        var latest: Embedded?
    }

    struct Event: Decodable, Sendable {
        var id: String
        var eventId: String?
        var txnId: String?
        var senderId: String
        var senderName: String?
        var senderAvatar: String?
        var isOwn: Bool
        var ts: Double
        var content: Content
        var edited: Bool
        var editable: Bool
        var canReply: Bool
        var reactions: [Reaction]
        var readBy: [Read]
        var send: Send?
        var replyTo: Embedded?
        var thread: Thread?
        var jumbo: Bool?

        var app: TEvent {
            TEvent(eventId: eventId, txnId: txnId, senderId: senderId, senderName: senderName, senderAvatar: senderAvatar, isOwn: isOwn,
                   date: Wire.date(ts), content: content.app, edited: edited, editable: editable, canReply: canReply,
                   reactions: reactions.map { TReaction(key: $0.key, count: $0.count, mine: $0.mine, senders: $0.senders) },
                   readBy: readBy.filter { $0.userId != senderId }.map { TReceipt(userId: $0.userId, date: Wire.date($0.ts)) },
                   sending: send?.state == "sending", failed: send?.state == "failed", replyTo: replyTo?.app,
                   threadCount: thread?.count ?? 0,
                   threadLatest: thread?.latest.flatMap { l in l.state == "ready" ? "\(l.senderName ?? l.senderId ?? ""): \(l.preview)" : nil },
                   jumbo: jumbo ?? false)
        }
    }

    /// A timeline item: an event, or a day, the read marker or the start of the chat.
    struct Item: Decodable, Sendable {
        var app: TItem

        private enum K: String, CodingKey { case kind, id, ts }

        init(from d: Decoder) throws {
            let c = try d.container(keyedBy: K.self)
            let id = try c.decode(String.self, forKey: .id)
            switch try c.decode(String.self, forKey: .kind) {
            case "event": app = TItem(id: id, kind: .event(try Event(from: d).app))
            case "day": app = TItem(id: id, kind: .day(Wire.date(try c.decode(Double.self, forKey: .ts))))
            case "readMarker": app = TItem(id: id, kind: .readMarker)
            default: app = TItem(id: id, kind: .start)
            }
        }
    }

    /// A timeline's list: a snapshot, then diffs on it, each from one version (`base`) to the
    /// next (`v`). A diff applies only to the version it was made from (protocol.ts).
    struct TimelineEvent: Decodable, Sendable {
        var kind: String
        var v: UInt64?
        var base: UInt64?
        var items: [Item]?
        var ops: [ListOp<Item>]?
        var pagination: String?
        var state: String?
    }

    // MARK: People

    struct Member: Decodable, Sendable {
        var userId: String
        var displayName: String?
        var avatarUrl: String?
        var membership: String
        var powerLevel: Int
    }

    struct Permissions: Decodable, Sendable {
        var canSend: Bool
        var canRedactOther: Bool
        var canInvite: Bool
        var canKick: Bool
        var canBan: Bool
        var canPin: Bool
        var canChangeName: Bool
        var canChangeTopic: Bool
    }

    struct SearchPage: Decodable, Sendable {
        let hits: [Hit]
        let more: Bool
        let pending: Bool
    }

    struct Hit: Decodable, Sendable, Identifiable {
        var id: String { eventId }
        var cursor: String?
        var roomId: String
        var eventId: String
        var senderId: String
        var senderName: String?
        var senderAvatar: String?
        var ts: Double
        var text: String
        var emotes: [String: String]?
    }

    static func decode<T: Decodable>(_ type: T.Type, _ data: Data) -> T? {
        do { return try JSONDecoder().decode(T.self, from: data) } catch {
            Log.engine.error("couldn't read \(String(describing: T.self), privacy: .public): \(String(describing: error), privacy: .public)")
            return nil
        }
    }
}

nonisolated extension Wire.ListOp: Decodable where T: Decodable {
    private enum K: String, CodingKey { case op, values, value, index, length }

    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: K.self)
        switch try c.decode(String.self, forKey: .op) {
        case "append": self = .append(try c.decode([T].self, forKey: .values))
        case "reset": self = .reset(try c.decode([T].self, forKey: .values))
        case "clear": self = .clear
        case "popFront": self = .popFront
        case "popBack": self = .popBack
        case "pushFront": self = .pushFront(try c.decode(T.self, forKey: .value))
        case "pushBack": self = .pushBack(try c.decode(T.self, forKey: .value))
        case "insert": self = .insert(try c.decode(Int.self, forKey: .index), try c.decode(T.self, forKey: .value))
        case "set": self = .set(try c.decode(Int.self, forKey: .index), try c.decode(T.self, forKey: .value))
        case "remove": self = .remove(try c.decode(Int.self, forKey: .index))
        case "truncate": self = .truncate(try c.decode(Int.self, forKey: .length))
        case let other: throw DecodingError.dataCorruptedError(forKey: .op, in: c, debugDescription: "No op \(other)")
        }
    }
}

import os

nonisolated enum Log {
    static let engine = Logger(subsystem: "network.aza.chat", category: "engine")
}
