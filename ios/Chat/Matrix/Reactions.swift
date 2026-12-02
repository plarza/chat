import Foundation
import MatrixRustSDK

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

    init(session: Session) {
        self.session = session
        session.whenStarted { [weak self] client, _ in await self?.load(client) }
        session.whenStopped { [weak self] in self?.list = Reactions.defaults }
    }

    private func load(_ client: Client) async {
        guard let json = try? await client.accountData(eventType: Self.type),
              let obj = try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any] else { return }
        list = Self.normalised(obj["reactions"] as? [Any] ?? [])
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
        let before = list
        list = Self.normalised(next)
        guard let client = session?.client, let data = try? JSONSerialization.data(withJSONObject: ["reactions": list]) else { return }
        Task {
            do { try await client.setAccountData(eventType: Self.type, content: String(decoding: data, as: UTF8.self)) }
            catch { list = before; Toasts.shared.error(error) }
        }
    }
}
