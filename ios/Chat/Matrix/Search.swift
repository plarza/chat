import Foundation
import Observation

/// Message search across every chat: the engine's index on this phone (three months of every
/// chat, read in the background, encrypted chats too: the server can't search those), then the
/// server's matches it doesn't have. The best matches first.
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
    }

    /// The index's matches (best first), then the server's that it doesn't have (newest first).
    var hits: [Hit] {
        let mine = Set(indexHits.map(\.id))
        return indexHits + serverHits.filter { !mine.contains($0.id) }
    }
    private var indexHits: [Hit] = []
    /// The server's: every chat it can read (not encrypted ones), their whole history, at once.
    private var serverHits: [Hit] = []
    private(set) var query = ""
    /// Matches are on their way, from the index or the server.
    var loading: Bool { paging || asking }
    private var paging = false
    private var asking = false
    /// Every match for the query is in.
    private(set) var ended = false

    /// One chat's messages only, when searching in it.
    let roomId: String?
    init(roomId: String? = nil) { self.roomId = roomId }

    @ObservationIgnored private var asked: Task<Void, Never>?

    /// Searches for `text` a moment after the last key (an empty one clears).
    func search(_ text: String, client: EngineClient?) {
        let q = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard q != query else { return }
        query = q
        asked?.cancel()
        serverHits = []
        guard !q.isEmpty, let client else { indexHits = []; ended = true; asking = false; paging = false; return }
        paging = true
        asking = true
        ended = false
        let roomId = roomId
        asked = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            guard !Task.isCancelled else { return }
            async let server = Self.server(q, roomId: roomId, client: client)
            var arg: [String: Any] = ["term": q, "limit": 200]
            if let roomId { arg["roomId"] = roomId }
            let found = (try? await client.call("searchMessages", arg, as: [Wire.Hit].self)) ?? []
            guard let self, !Task.isCancelled, self.query == q else { return }
            self.indexHits = found.map(Self.hit)
            self.paging = false
            self.ended = true
            let fromServer = await server
            if !Task.isCancelled, self.query == q { self.serverHits = fromServer; self.asking = false }
        }
    }

    private static func hit(_ h: Wire.Hit) -> Hit {
        Hit(id: h.eventId, roomId: h.roomId, sender: h.senderId, senderName: h.senderName ?? String(h.senderId.dropFirst().prefix { $0 != ":" }),
            avatar: h.senderAvatar, text: h.text, date: Wire.date(h.ts), emotes: h.emotes ?? [:])
    }

    /// The server's search, newest first (nothing when it can't).
    private static func server(_ q: String, roomId: String?, client: EngineClient) async -> [Hit] {
        var events: [String: Any] = ["search_term": q, "keys": ["content.body"], "order_by": "recent",
                                     "event_context": ["before_limit": 0, "after_limit": 0, "include_profile": true]]
        if let roomId { events["filter"] = ["rooms": [roomId]] }
        guard let res = try? await API.call(client, "POST", "/_matrix/client/v3/search", ["search_categories": ["room_events": events]]) as? [String: Any],
              let results = ((res["search_categories"] as? [String: Any])?["room_events"] as? [String: Any])?["results"] as? [[String: Any]] else { return [] }
        return results.compactMap { r in
            guard let e = r["result"] as? [String: Any], let id = e["event_id"] as? String, let room = e["room_id"] as? String,
                  let sender = e["sender"] as? String, let content = e["content"] as? [String: Any], let body = content["body"] as? String else { return nil }
            let profile = ((r["context"] as? [String: Any])?["profile_info"] as? [String: Any])?[sender] as? [String: Any]
            let name = profile?["displayname"] as? String ?? String(sender.dropFirst().prefix { $0 != ":" })
            let html = content["formatted_body"] as? String
            return Hit(id: id, roomId: room, sender: sender, senderName: name, avatar: profile?["avatar_url"] as? String, text: body,
                       date: Date(timeIntervalSince1970: (e["origin_server_ts"] as? Double ?? 0) / 1000), emotes: html.map(RichText.emotes) ?? [:])
        }
    }

    /// The next page, when the list reaches its end: the index answers whole, so there's none.
    func more() {}

    func stop() {
        asked?.cancel()
        indexHits = []
        serverHits = []
        query = ""
    }
}
