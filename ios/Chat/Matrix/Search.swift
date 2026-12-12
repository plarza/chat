import Foundation
import Observation

/// The room selection belongs to the query. Filtering an all-chats page on the phone can
/// hide its last row, so scrolling never asks for the next page.
@MainActor @Observable
final class MessageSearch {
    struct Query: Equatable {
        let term: String
        let roomIds: [String]?
    }

    enum State { case loading, more, done, failed }

    private(set) var hits: [Wire.Hit] = []
    private(set) var state = State.done
    @ObservationIgnored private var asked: Task<Void, Never>?

    func search(_ query: Query, client: EngineClient?) {
        asked?.cancel()
        hits = []
        state = .done
        guard !query.term.isEmpty, query.roomIds?.isEmpty != true else { return }
        fetch(query, client: client, debounce: true)
    }

    /// Retry starts at the same cursor, keeping any results already on screen.
    func fetch(_ query: Query, client: EngineClient?, debounce: Bool = false) {
        guard state != .loading else { return }
        guard let client else { state = .failed; return }
        state = .loading
        let before = hits.last?.cursor
        let showing = hits.count
        asked = Task { [weak self] in
            do {
                if debounce { try await Task.sleep(for: .milliseconds(200)) }
                var arg: [String: Any] = ["term": query.term, "showing": showing]
                if let ids = query.roomIds { arg["roomIds"] = ids }
                if let before { arg["before"] = before }
                let page = try await client.call("searchMessages", arg, as: [Wire.Hit].self)
                guard !Task.isCancelled else { return }
                if before == nil { self?.hits = page }
                else { self?.hits += page }
                // More history can arrive while searching, so a short page isn't the end.
                self?.state = page.isEmpty ? .done : .more
            } catch {
                if !Task.isCancelled { self?.state = .failed }
            }
        }
    }

    deinit { asked?.cancel() }
}
