import Foundation

/// Immutable across versions. Copying a snapshot copies references, and the
/// layout pass only needs the small descriptor prepared on the decoding thread.
nonisolated final class TItem: Identifiable, Equatable, Sendable {
    enum Kind: Equatable, Sendable {
        case event(TEvent)
        case day(Date)
        case readMarker
        case start
    }
    let id: String
    let kind: Kind

    enum Layout: Equatable {
        case day, divider
        case notice(update: Bool), call
        case message(sender: String, date: Date, deleted: Bool)
    }
    let layout: Layout
    let eventId: String?

    init(id: String, kind: Kind) {
        self.id = id
        self.kind = kind
        switch kind {
        case .event(let e):
            eventId = e.eventId
            switch e.content {
            case .notice(_, let update): layout = .notice(update: update && e.threadCount == 0)
            case .call: layout = .call
            default:
                let deleted = if case .redacted = e.content { e.threadCount == 0 } else { false }
                layout = .message(sender: e.senderId, date: e.date, deleted: deleted)
            }
        case .day: layout = .day; eventId = nil
        case .readMarker, .start: layout = .divider; eventId = nil
        }
    }

    static func == (lhs: TItem, rhs: TItem) -> Bool {
        lhs === rhs || (lhs.id == rhs.id && lhs.kind == rhs.kind)
    }

    var event: TEvent? { if case .event(let e) = kind { e } else { nil } }
}

nonisolated struct MediaRef: Equatable, Hashable, Sendable {
    /// The engine's media source: an `mxc://` address, or an encrypted file's JSON.
    var json: String
    var width: Int?
    var height: Int?
    /// It moves (a GIF): the timeline plays it.
    var animated = false
    /// A blur of it, shown until it's here.
    var blurhash: String?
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
}

/// A SwiftUI row indexes a particular snapshot of the timeline. Keep the event in that
/// snapshot only, so filtering, grouping and walking identities never copy every message.
nonisolated struct TimelineRow: Identifiable {
    let id: String
    let index: Int
    let grouped: Bool
    var tail = true
    /// Three or more notices folded into one row.
    var run: [Int]?

    static func make(_ items: [TItem], deleted: Bool, updates: Bool, excluding root: String?, reveal: String? = nil) -> [TimelineRow] {
        var rows: [TimelineRow] = []
        rows.reserveCapacity(items.count)
        var previous: (sender: String, date: Date)?
        var day: Int?
        var notices: [Int] = []
        func flushNotices() {
            if notices.count >= 3 {
                let first = notices[0]
                rows.append(TimelineRow(id: "run:\(items[first].id)", index: first, grouped: false, run: notices))
            } else {
                for i in notices { rows.append(TimelineRow(id: items[i].id, index: i, grouped: false)) }
            }
            notices.removeAll(keepingCapacity: true)
        }
        for (i, item) in items.enumerated() {
            if let root, item.eventId == root { continue }
            let selected = reveal != nil && item.eventId == reveal
            switch item.layout {
            case .notice(true) where !updates && !selected, .message(_, _, true) where !deleted && !selected: continue
            case .day:
                flushNotices()
                day = i
                previous = nil
                continue
            default: break
            }
            if let index = day {
                rows.append(TimelineRow(id: items[index].id, index: index, grouped: false))
                day = nil
            }
            if case .notice = item.layout, !selected {
                previous = nil
                notices.append(i)
                continue
            }
            if !notices.isEmpty { flushNotices() }
            var grouped = false
            if case let .message(sender, date, _) = item.layout {
                grouped = previous.map { $0.sender == sender && date.timeIntervalSince($0.date) < 300 } ?? false
                if grouped { rows[rows.count - 1].tail = false }
                previous = (sender, date)
            } else {
                previous = nil
            }
            rows.append(TimelineRow(id: item.id, index: i, grouped: grouped))
        }
        flushNotices()
        return rows
    }
}


/// Lazy stack offsets are estimates. Look ahead from the visible identities
/// instead. The two edges can be visible together on a short context page.
nonisolated struct HistoryEdges: Equatable {
    var older = false
    var newer = false
    var latest = false

    init() {}

    init(rows: [TimelineRow], visible: Set<String>) {
        older = rows.isEmpty || rows.prefix(16).contains { visible.contains($0.id) }
        newer = rows.isEmpty || rows.suffix(16).contains { visible.contains($0.id) }
        latest = rows.last.map { visible.contains($0.id) } ?? true
    }
}
