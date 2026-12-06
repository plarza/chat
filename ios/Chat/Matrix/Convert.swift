import Foundation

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
    /// The engine's media source: an `mxc://` address, or an encrypted file's JSON.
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
