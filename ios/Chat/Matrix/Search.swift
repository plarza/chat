import Foundation
import MatrixRustSDK
import Observation

/// Message search across every chat, from the SDK's index on this phone: what's been read here and
/// three months back, which it fills in the background (`Session.start`). Encrypted chats are in
/// it too, decrypted: the server can't search those. The best matches first, a page at a time.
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
    /// The server's: every chat it can read (not encrypted ones), their whole history, at once. The
    /// phone's own index reads history a little at a time, so just after signing in it has little.
    private var serverHits: [Hit] = []
    private(set) var query = ""
    /// A page is on its way, from the index or the server.
    var loading: Bool { paging || asking }
    private var paging = false
    private var asking = false
    /// Every match for the query is in.
    private(set) var ended = false

    /// One chat's messages only, when searching in it.
    let roomId: String?
    init(roomId: String? = nil) { self.roomId = roomId }

    @ObservationIgnored private var service: SearchService?
    @ObservationIgnored private var handles: [TaskHandle] = []
    @ObservationIgnored private var asked: Task<Void, Never>?

    /// Searches for `text` a moment after the last key (an empty one clears).
    func search(_ text: String, client: Client?) {
        let q = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard q != query else { return }
        query = q
        asked?.cancel()
        serverHits = []
        guard !q.isEmpty, let client else { indexHits = []; ended = true; asking = false; return }
        paging = true
        asking = true
        asked = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            guard let self, !Task.isCancelled else { return }
            let service = await self.connect(client)
            async let server = Self.server(q, roomId: self.roomId, client: client)
            do {
                try await service.setQuery(query: q)
                try await service.paginate()
            } catch {
                if !Task.isCancelled { self.paging = false; self.ended = true }
            }
            let found = await server
            if !Task.isCancelled, self.query == q { self.serverHits = found; self.asking = false }
        }
    }

    /// The server's search, newest first (nothing when it can't).
    private static func server(_ q: String, roomId: String?, client: Client) async -> [Hit] {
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


    /// The next page, when the list reaches its end.
    func more() {
        guard let service, !paging, !ended, !query.isEmpty else { return }
        paging = true
        Task { try? await service.paginate() }
    }

    func stop() {
        asked?.cancel()
        disconnect()
        indexHits = []
        serverHits = []
        query = ""
    }

    private func disconnect() {
        for h in handles { h.cancel() }
        handles = []
        service = nil
    }

    private func connect(_ client: Client) async -> SearchService {
        if let service { return service }
        let s = client.searchService()
        service = s
        let only = roomId
        let results = Results { [weak self] items in self?.indexHits = items.compactMap(Self.hit).filter { only == nil || $0.roomId == only } }
        let state = State { [weak self] state in
            guard let self else { return }
            switch state {
            case .loading: self.paging = true
            case .idle(let endReached):
                self.paging = false; self.ended = endReached
                // In one chat, the index's pages are mostly other chats': read on until a screenful.
                if self.roomId != nil, !endReached, self.indexHits.count < 20, !self.query.isEmpty { self.more() }
            }
        }
        handles.append(s.subscribeToPaginationStateUpdates(listener: state))
        handles.append(await s.subscribeToResults(listener: results))
        return s
    }

    nonisolated private static func hit(_ r: SearchServiceResult) -> Hit? {
        guard case .message(let roomId, let m) = r else { return nil }
        let name = Convert.name(m.senderProfile) ?? m.sender
        let content = Convert.content(m.content, sender: name)
        let text = Convert.preview(content)
        return Hit(id: m.eventId, roomId: roomId, sender: m.sender, senderName: name, avatar: Convert.avatar(m.senderProfile),
                   text: text, date: Convert.date(m.timestamp), emotes: content.html.map(RichText.emotes) ?? [:])
    }

    /// The results as the SDK changes them, kept in order here and handed over whole.
    private final class Results: SearchServiceResultsListener, @unchecked Sendable {
        private var items: [SearchServiceResult] = []
        private let lock = NSLock()
        private let changed: @MainActor ([SearchServiceResult]) -> Void
        init(_ changed: @escaping @MainActor ([SearchServiceResult]) -> Void) { self.changed = changed }

        func onUpdate(updates: [SearchServiceResultsUpdate]) {
            let now: [SearchServiceResult] = lock.withLock {
                for u in updates {
                    switch u {
                    case .append(let values): items.append(contentsOf: values)
                    case .clear: items.removeAll()
                    case .pushFront(let value): items.insert(value, at: 0)
                    case .pushBack(let value): items.append(value)
                    case .popFront: if !items.isEmpty { items.removeFirst() }
                    case .popBack: if !items.isEmpty { items.removeLast() }
                    case .insert(let index, let value): items.insert(value, at: min(Int(index), items.count))
                    case .set(let index, let value): if Int(index) < items.count { items[Int(index)] = value }
                    case .remove(let index): if Int(index) < items.count { items.remove(at: Int(index)) }
                    case .truncate(let length): if Int(length) < items.count { items.removeLast(items.count - Int(length)) }
                    case .reset(let values): items = values
                    }
                }
                return items
            }
            let changed = changed
            Task { @MainActor in changed(now) }
        }
    }

    private final class State: SearchServicePaginationStateListener, @unchecked Sendable {
        private let changed: @MainActor (SearchServicePaginationState) -> Void
        init(_ changed: @escaping @MainActor (SearchServicePaginationState) -> Void) { self.changed = changed }
        func onUpdate(paginationState: SearchServicePaginationState) {
            let changed = changed
            Task { @MainActor in changed(paginationState) }
        }
    }
}
