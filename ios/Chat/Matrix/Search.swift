import Foundation
import Observation

/// Message search across every chat: the engine's index on this phone, which holds every chat's
/// whole history (read in the background, encrypted chats too). Newest first, a page at a time.
@MainActor @Observable
final class MessageSearch {
    struct Hit: Identifiable, Equatable {
        let id: String
        let roomId: String
        let sender: String
        let senderName: String
        let avatar: String?
        let text: String
        let date: Date
        /// Its custom emoji, by shortcode (without colons) to mxc, as its HTML draws them.
        var emotes: [String: String] = [:]
        /// When it was sent (ms): where the next page starts.
        var ts: Double = 0
    }

    private(set) var hits: [Hit] = []
    private(set) var query = ""
    /// A page is on its way.
    private(set) var loading = false
    /// Every match for the query is in.
    private(set) var ended = false

    /// One chat's messages only, when searching in it.
    let roomId: String?
    init(roomId: String? = nil) { self.roomId = roomId }

    private static let page = 100
    @ObservationIgnored private var asked: Task<Void, Never>?
    @ObservationIgnored private var client: EngineClient?

    /// Searches for `text` a moment after the last key (an empty one clears).
    func search(_ text: String, client: EngineClient?) {
        let q = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard q != query else { return }
        query = q
        asked?.cancel()
        hits = []
        self.client = client
        guard !q.isEmpty, client != nil else { ended = true; loading = false; return }
        ended = false
        fetch(q, before: nil, after: .milliseconds(200))
    }

    /// The next page, when the list reaches its end.
    func more() {
        guard !loading, !ended, !query.isEmpty, let last = hits.last else { return }
        fetch(query, before: last.ts, after: .zero)
    }

    private func fetch(_ q: String, before: Double?, after delay: Duration) {
        guard let client else { return }
        loading = true
        let roomId = roomId
        asked = Task { [weak self] in
            if delay > .zero { try? await Task.sleep(for: delay) }
            guard !Task.isCancelled else { return }
            var arg: [String: Any] = ["term": q, "limit": Self.page]
            if let roomId { arg["roomId"] = roomId }
            if let before { arg["before"] = before }
            let found = (try? await client.call("searchMessages", arg, as: [Wire.Hit].self)) ?? []
            guard let self, !Task.isCancelled, self.query == q else { return }
            self.hits += found.map(Self.hit)
            // The engine answers none only once there are no more: a short page isn't the end.
            self.ended = found.isEmpty
            self.loading = false
        }
    }

    private static func hit(_ h: Wire.Hit) -> Hit {
        Hit(id: h.eventId, roomId: h.roomId, sender: h.senderId, senderName: h.senderName ?? String(h.senderId.dropFirst().prefix { $0 != ":" }),
            avatar: h.senderAvatar, text: h.text, date: Wire.date(h.ts), emotes: h.emotes ?? [:], ts: h.ts)
    }

    func stop() {
        asked?.cancel()
        hits = []
        query = ""
        loading = false
    }
}
