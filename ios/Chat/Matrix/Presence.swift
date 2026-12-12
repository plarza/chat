import Foundation
import SwiftUI

/// Presence is independent of sliding sync. Each avatar observes only its
/// own record. One deadline services the visible set while the app is active.
@MainActor @Observable
final class Presences {
    enum Kind: Equatable { case online, away, offline }

    @MainActor @Observable
    fileprivate final class Entry {
        var kind: Kind?
        @ObservationIgnored var watchers = 0
        @ObservationIgnored var fetched: ContinuousClock.Instant?
        @ObservationIgnored var due = ContinuousClock.now
    }

    @ObservationIgnored private var records: [String: Entry] = [:]
    @ObservationIgnored private var visible = Set<String>()
    @ObservationIgnored private var pending: [String: Task<Void, Never>] = [:]
    @ObservationIgnored private var timer: Task<Void, Never>?
    @ObservationIgnored private var next: ContinuousClock.Instant?
    @ObservationIgnored private var generation = 0
    @ObservationIgnored private weak var client: EngineClient?
    @ObservationIgnored var active = true {
        didSet {
            guard active != oldValue else { return }
            if active {
                let now = ContinuousClock.now
                for id in visible {
                    guard let row = records[id] else { continue }
                    if let last = row.fetched, last.duration(to: now) < .seconds(15) { continue }
                    row.due = now
                }
            }
            plan()
        }
    }

    init(session: Session) {
        session.whenStarted { [weak self] client in
            self?.client = client
            self?.plan()
        }
        session.whenStopped { [weak self] in self?.stop() }
    }

    private func record(_ id: String) -> Entry {
        if let entry = records[id] { return entry }
        let entry = Entry()
        records[id] = entry
        return entry
    }

    func kind(_ id: String) -> Kind? { record(id).kind }

    func watch(_ id: String) {
        let row = record(id)
        row.watchers += 1
        guard row.watchers == 1 else { return }
        visible.insert(id)
        // Skip rows that disappear again during the first frames of a swipe.
        row.due = max(row.due, ContinuousClock.now.advanced(by: .milliseconds(80)))
        plan()
    }

    func unwatch(_ id: String) {
        guard let row = records[id], row.watchers > 0 else { return }
        row.watchers -= 1
        guard row.watchers == 0 else { return }
        visible.remove(id)
        if records.count > 192 && pending[id] == nil { records[id] = nil }
        plan()
    }

    private func stop() {
        generation += 1
        timer?.cancel()
        timer = nil
        next = nil
        client = nil
        for task in pending.values { task.cancel() }
        pending.removeAll()
        for row in records.values {
            row.kind = nil
            row.fetched = nil
            row.due = .now
        }
        records = records.filter { $0.value.watchers > 0 }
    }

    private func plan() {
        var first: ContinuousClock.Instant?
        if active, let client, pending.count < 4 {
            let now = ContinuousClock.now
            for id in visible {
                guard pending[id] == nil, let row = records[id] else { continue }
                if row.due <= now {
                    refresh(id, row: row, client: client)
                    if pending.count == 4 { first = nil; break }
                } else {
                    first = min(first ?? row.due, row.due)
                }
            }
        }
        guard first != next else { return }
        timer?.cancel()
        timer = nil
        next = first
        guard let first else { return }
        timer = Task { [weak self] in
            do { try await Task.sleep(until: first, tolerance: .milliseconds(30), clock: .continuous) }
            catch { return }
            guard let self, !Task.isCancelled else { return }
            next = nil
            timer = nil
            plan()
        }
    }

    private func refresh(_ id: String, row: Entry, client: EngineClient) {
        let token = generation
        pending[id] = Task { [weak self] in
            let path = "/_matrix/client/v3/presence/\(API.path(id))/status"
            let response = try? await API.call(client, "GET", path) as? [String: Any]
            guard let self, generation == token, !Task.isCancelled else { return }
            pending[id] = nil
            row.fetched = .now
            row.due = ContinuousClock.now.advanced(by: .seconds(60))
            let value: Kind?
            if let state = response?["presence"] as? String {
                let stale = response?["currently_active"] as? Bool != true && (response?["last_active_ago"] as? Double ?? 0) > 600_000
                value = state == "online" && !stale ? .online : state == "online" || state == "unavailable" ? .away : .offline
            } else { value = nil }
            if row.kind != value { row.kind = value }
            if row.watchers == 0 && records.count > 192 { records[id] = nil }
            plan()
        }
    }
}

struct WatchPresence: ViewModifier {
    let userId: String?
    @Environment(Presences.self) private var presences
    @State private var watching: String?

    private func follow(_ id: String?) {
        guard watching != id else { return }
        if let watching { presences.unwatch(watching) }
        watching = id
        if let id { presences.watch(id) }
    }

    func body(content: Content) -> some View {
        content
            .onAppear { follow(userId) }
            .onDisappear { follow(nil) }
            .onChange(of: userId) { _, new in follow(new) }
    }
}
