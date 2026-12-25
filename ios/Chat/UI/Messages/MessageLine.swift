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

    var event: TEvent? { if case .message(let e) = kind { e } else { nil } }

    static func == (a: MessageLine, b: MessageLine) -> Bool {
        a.id == b.id && a.grouped == b.grouped && a.tail == b.tail && a.isDM == b.isDM && a.inThread == b.inThread && a.highlighted == b.highlighted
            && a.pinned == b.pinned && a.forYou == b.forYou && a.latestOwn == b.latestOwn && a.seen == b.seen && a.ink == b.ink && a.quoteInk == b.quoteInk && a.link == b.link && a.kind == b.kind
    }
}
