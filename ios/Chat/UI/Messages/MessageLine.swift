import Foundation
import SwiftUI

/// A line of the conversation as it's drawn: a message with where it stands in its run, or what's between messages.
nonisolated struct MessageLine: Identifiable, Equatable, @unchecked Sendable {
    enum Kind: Equatable, Sendable {
        case message(TEvent)
        case notice(String, call: Bool)
        /// Room changes folded into one line: what it says, and each of them once opened.
        case run(String, [String]?)
        case day(String)
        case unread
        /// Under a thread's first message.
        case replies(Int)
        /// Who's writing now, under the last message.
        case typing([TEvent.Face])

        var isSaid: Bool { if case .typing = self { false } else { true } }
    }

    let id: String
    let kind: Kind
    /// Part of a run by one person, and the last of it.
    var grouped = false
    var tail = true
    var isDM = false
    var inThread = false
    var highlighted = false
    var pinned = false
    /// It names you.
    var forYou = false
    /// Your latest message says who has seen it.
    var latestOwn = false
    /// Everyone who has read this far or further, for your latest.
    var seen = 0
    var ink: CGColor?
    var quoteInk: CGColor?
    var link: LinkInfo?
    /// Photos and videos sent together, this one's first among them: shown as one grid.
    var photos: [TEvent] = []

    var event: TEvent? { if case .message(let e) = kind { e } else { nil } }

    /// One of its photos by itself, to act on.
    func only(_ i: Int) -> MessageLine {
        var l = MessageLine(id: "\(id)#\(i)", kind: .message(photos[i]), grouped: grouped, tail: tail, isDM: isDM, inThread: inThread)
        l.pinned = pinned
        return l
    }

    /// Takes in the photo sent right after this one, if the two belong together.
    mutating func join(_ next: MessageLine) -> Bool {
        guard let e = event, let n = next.event, next.grouped, e.content.isPicture, n.content.isPicture, e.senderId == n.senderId, n.date.timeIntervalSince(e.date) < 64,
              n.replyTo == nil, n.content.caption == nil, [e, n].allSatisfy({ !$0.failed && $0.threadCount == 0 && !$0.edited }) else { return false }
        photos = (photos.isEmpty ? [e] : photos) + [n]
        var all = photos[0]
        all.date = n.date
        all.sending = photos.contains(where: \.sending)
        all.progress = all.sending ? photos.map { $0.sending ? $0.progress ?? 0 : 1 }.reduce(0, +) / Double(photos.count) : nil
        all.readBy = photos.flatMap(\.readBy)
        all.reactions = []
        for r in photos.flatMap(\.reactions) {
            guard let i = all.reactions.firstIndex(where: { $0.key == r.key }) else { all.reactions.append(r); continue }
            all.reactions[i].count += r.count; all.reactions[i].mine = all.reactions[i].mine || r.mine; all.reactions[i].senders += r.senders
        }
        let first = self
        self = MessageLine(id: id, kind: .message(all), grouped: grouped, tail: next.tail, isDM: isDM, inThread: inThread)
        highlighted = first.highlighted || next.highlighted; pinned = first.pinned || next.pinned; forYou = first.forYou || next.forYou
        latestOwn = first.latestOwn || next.latestOwn; seen = max(first.seen, next.seen)
        ink = first.ink; quoteInk = first.quoteInk; photos = first.photos
        return true
    }

    static func == (a: MessageLine, b: MessageLine) -> Bool {
        a.id == b.id && a.grouped == b.grouped && a.tail == b.tail && a.isDM == b.isDM && a.inThread == b.inThread && a.highlighted == b.highlighted
            && a.pinned == b.pinned && a.forYou == b.forYou && a.latestOwn == b.latestOwn && a.seen == b.seen && a.ink == b.ink && a.quoteInk == b.quoteInk && a.link == b.link && a.kind == b.kind && a.photos == b.photos
    }
}
