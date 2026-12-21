import Foundation

/// Your four reactions, in your order: the ones offered first wherever you react, then a + for
/// any other. The first is what a double tap adds. Kept in account data, so the web app offers
/// the same four (client/reactions.svelte.ts there).
@Observable
final class Reactions {
    static let type = "network.aza.chat.reactions"
    nonisolated static let defaults = ["❤️", "👍", "😂", "😮"]
    nonisolated static let count = 4

    private(set) var list = Reactions.defaults
    var first: String { list[0] }

    @ObservationIgnored private weak var session: Session?

    @ObservationIgnored private var saving: Task<Void, Never>?
    @ObservationIgnored private var revision = UUID()

    init(session: Session) {
        self.session = session
        session.whenSettingsChange { [weak self] settings in
            guard let self, saving == nil else { return }
            let next = Self.normalised(settings.reactions)
            if next != list { list = next }
        }
        session.whenStopped { [weak self] in
            self?.saving?.cancel()
            self?.saving = nil
            self?.list = Reactions.defaults
        }
    }

    /// Four distinct keys: what was saved (its first four, if it's from when there were six),
    /// topped up from the defaults if it's short.
    static func normalised(_ saved: [Any]) -> [String] {
        var out: [String] = []
        for case let k as String in saved where !k.isEmpty && !out.contains(k) && out.count < count { out.append(k) }
        for d in defaults where out.count < count && !out.contains(d) { out.append(d) }
        return out
    }

    /// Puts `key` in slot `i`; if it's already in another slot, the two swap.
    func replace(_ i: Int, with key: String) {
        guard list.indices.contains(i), !key.isEmpty else { return }
        var next = list
        if let at = next.firstIndex(of: key) {
            if at == i { return }
            next[at] = next[i]
        }
        next[i] = key
        save(next)
    }

    func move(from: Int, to: Int) {
        guard from != to, list.indices.contains(from), list.indices.contains(to) else { return }
        var next = list
        next.insert(next.remove(at: from), at: to)
        save(next)
    }

    private func save(_ next: [String]) {
        guard let client = session?.client else { return }
        let saved = Self.normalised(next)
        list = saved
        let previous = saving
        let token = UUID()
        revision = token
        saving = Task { [weak self] in
            await previous?.value
            guard let self, session?.client === client, !Task.isCancelled else { return }
            do { try await client.call("setAccountData", ["type": Self.type, "content": ["reactions": saved]]) }
            catch {
                guard session?.client === client, revision == token else { return }
                list = Self.normalised(session?.settings?.reactions ?? [])
                Toasts.shared.error(error)
            }
            if revision == token { saving = nil }
        }
    }
}
