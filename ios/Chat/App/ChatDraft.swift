import Foundation

/// Owned by the account. Editing never mutates the text, selected emoji or
/// pending attachments of the next outgoing message.
@Observable
final class ChatDraft {
    private enum Target {
        case edit(TEvent)
        case reply(TEvent)
    }
    let key: String
    private var target: Target?
    private var correction = ""
    private var originalEmoji = [String: String]()
    private var correctionEmoji = [String: String]()
    private(set) var original: String

    init(key: String, saved: String?) {
        self.key = key
        original = saved ?? ""
    }

    var editing: TEvent? {
        if case let .edit(event) = target { return event }
        return nil
    }

    var replying: TEvent? {
        if case let .reply(event) = target { return event }
        return nil
    }

    var text: String {
        get { editing == nil ? original : correction }
        set {
            if editing == nil { original = newValue }
            else { correction = newValue }
        }
    }

    var emoji: [String: String] {
        get { editing == nil ? originalEmoji : correctionEmoji }
        set {
            if editing == nil { originalEmoji = newValue }
            else { correctionEmoji = newValue }
        }
    }

    func edit(_ item: TEvent) {
        guard let body = item.content.words else { return }
        correction = body
        correctionEmoji = item.content.html.map(RichText.emotes) ?? [:]
        target = .edit(item)
    }

    func reply(_ item: TEvent) {
        cancel()
        target = .reply(item)
    }

    func cancel() {
        target = nil
        correction = ""
        correctionEmoji = [:]
    }

    func clearSent() {
        original = ""
        originalEmoji = [:]
        cancel()
    }

    func restore(_ text: String, emoji: [String: String], reply: TEvent?) {
        if !text.isEmpty {
            original = original.isEmpty ? text : "\(text)\n\(original)"
            originalEmoji.merge(emoji) { current, _ in current }
        }
        if target == nil, let reply { target = .reply(reply) }
    }
}
