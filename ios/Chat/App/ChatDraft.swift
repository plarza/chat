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
    @ObservationIgnored private var pendingSave: Task<Void, Never>?
    private let save: (ChatDraft) -> Void
    private(set) var original: String {
        didSet {
            guard original != oldValue else { return }
            pendingSave?.cancel()
            pendingSave = Task { [weak self] in
                do { try await Task.sleep(for: .milliseconds(256)) } catch { return }
                self?.flush()
            }
        }
    }

    init(key: String, saved: String?, save: @escaping (ChatDraft) -> Void) {
        self.key = key
        self.save = save
        original = saved ?? ""
    }

    /// iOS can terminate a foreground scene without a phase change.
    /// Flush immediately on navigation, backgrounding and send.
    func flush() {
        pendingSave?.cancel()
        pendingSave = nil
        save(self)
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
