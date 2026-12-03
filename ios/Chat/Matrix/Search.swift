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
    }

    private(set) var hits: [Hit] = []
    private(set) var query = ""
    /// A page is on its way.
    private(set) var loading = false
    /// Every match for the query is in.
    private(set) var ended = false

    @ObservationIgnored private var service: SearchService?
    @ObservationIgnored private var handles: [TaskHandle] = []
    @ObservationIgnored private var asked: Task<Void, Never>?

    /// Searches for `text` a moment after the last key (an empty one clears).
    func search(_ text: String, client: Client?) {
        let q = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard q != query else { return }
        query = q
        asked?.cancel()
        guard !q.isEmpty, let client else { hits = []; ended = true; return }
        loading = true
        asked = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            guard let self, !Task.isCancelled else { return }
            let service = await self.connect(client)
            do {
                try await service.setQuery(query: q)
                try await service.paginate()
            } catch {
                if !Task.isCancelled { self.loading = false; self.ended = true }
            }
        }
    }

    /// The next page, when the list reaches its end.
    func more() {
        guard let service, !loading, !ended, !query.isEmpty else { return }
        loading = true
        Task { try? await service.paginate() }
    }

    func stop() {
        asked?.cancel()
        for h in handles { h.cancel() }
        handles = []
        service = nil
        hits = []
        query = ""
    }

    private func connect(_ client: Client) async -> SearchService {
        if let service { return service }
        let s = client.searchService()
        service = s
        let results = Results { [weak self] items in self?.hits = items.compactMap(Self.hit) }
        let state = State { [weak self] state in
            guard let self else { return }
            switch state {
            case .loading: self.loading = true
            case .idle(let endReached): self.loading = false; self.ended = endReached
            }
        }
        handles.append(s.subscribeToPaginationStateUpdates(listener: state))
        handles.append(await s.subscribeToResults(listener: results))
        return s
    }

    nonisolated private static func hit(_ r: SearchServiceResult) -> Hit? {
        guard case .message(let roomId, let m) = r else { return nil }
        let name = Convert.name(m.senderProfile) ?? m.sender
        let text = Convert.preview(Convert.content(m.content, sender: name))
        return Hit(id: m.eventId, roomId: roomId, sender: m.sender, senderName: name, avatar: Convert.avatar(m.senderProfile),
                   text: text, date: Convert.date(m.timestamp))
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
