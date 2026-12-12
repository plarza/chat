import Foundation
import Observation

/// A search reads the local index first, then advances history by one page
/// at a time until the next visible result. Cancelling leaves no archive loop
/// behind in the engine. Pagination belongs to the exact term and room scope.
@MainActor @Observable
final class MessageSearch {
    struct Query: Equatable {
        let term: String
        let roomIds: [String]?
    }

    enum State { case loading, more, done, failed }

    private(set) var hits: [Wire.Hit] = []
    private(set) var state = State.done
    @ObservationIgnored private var active: Query?
    @ObservationIgnored private var pending = false
    @ObservationIgnored private var job: Task<Void, Never>?

    func search(_ query: Query, client: EngineClient?) {
        job?.cancel()
        active = query
        pending = false
        hits = []
        state = .done
        guard !query.term.isEmpty, query.roomIds?.isEmpty != true else { return }
        fetch(query, client: client, debounce: true)
    }

    func fetch(_ query: Query, client: EngineClient?, debounce: Bool = false) {
        guard active == query, state != .loading else { return }
        guard let client else { state = .failed; return }
        let before = hits.last?.cursor
        let showing = hits.count
        let incomplete = pending
        state = .loading
        job = Task { [weak self] in
            do {
                if debounce {
                    try await Task.sleep(for: .milliseconds(query.term.count < 3 ? 90 : 40))
                }
                var args: [String: Any] = ["term": query.term, "showing": showing, "advance": incomplete]
                if let ids = query.roomIds { args["roomIds"] = ids }
                if let before { args["before"] = before }
                while !Task.isCancelled {
                    let page = try await client.call("searchPage", args, as: Wire.SearchPage.self)
                    guard !Task.isCancelled, let self, self.active == query else { return }
                    self.pending = page.pending
                    if before != nil {
                        self.hits += page.hits
                    } else if showing > 0 || !page.hits.isEmpty {
                        self.hits = page.hits
                    }
                    if !page.pending || self.hits.count > showing {
                        self.state = page.more ? .more : .done
                        return
                    }
                    args["advance"] = true
                }
            } catch {
                if !Task.isCancelled { self?.state = .failed }
            }
        }
    }

    deinit { job?.cancel() }
}
