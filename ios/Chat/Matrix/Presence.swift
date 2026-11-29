import Foundation
import MatrixRustSDK
import SwiftUI

/// Other people's presence. Sliding sync doesn't carry it, so it's asked for: avatars that show it
/// watch the person while they're on screen, and the watched are asked again every minute while
/// the app is open. The same rules as the web app (client/people.svelte.ts).
@Observable
final class Presences {
    enum Kind: Equatable { case online, away, offline }

    private(set) var of: [String: Kind] = [:]

    @ObservationIgnored private var watchers: [String: Int] = [:]
    @ObservationIgnored private var fetchedAt: [String: Date] = [:]
    @ObservationIgnored private var inflight = Set<String>()
    @ObservationIgnored private weak var session: Session?
    @ObservationIgnored private var timer: Task<Void, Never>?
    /// The app is in front: polling stops in the background.
    @ObservationIgnored var active = true { didSet { if active { refreshWatched(olderThan: 15) } } }

    init(session: Session) {
        self.session = session
        session.whenStarted { [weak self] _, _ in self?.start() }
        session.whenStopped { [weak self] in self?.stop() }
    }

    func watch(_ userId: String) {
        let n = watchers[userId, default: 0]
        watchers[userId] = n + 1
        if n == 0, Date.now.timeIntervalSince(fetchedAt[userId] ?? .distantPast) > 60 { refresh(userId) }
    }

    func unwatch(_ userId: String) {
        let left = watchers[userId, default: 1] - 1
        watchers[userId] = left > 0 ? left : nil
    }

    private func start() {
        timer?.cancel()
        timer = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(15))
                self?.refreshWatched(olderThan: 60)
            }
        }
    }

    private func stop() {
        timer?.cancel()
        timer = nil
        of = [:]
        fetchedAt = [:]
    }

    private func refreshWatched(olderThan seconds: TimeInterval) {
        guard active else { return }
        for id in watchers.keys where Date.now.timeIntervalSince(fetchedAt[id] ?? .distantPast) > seconds { refresh(id) }
    }

    private func refresh(_ userId: String) {
        guard let client = session?.client, inflight.insert(userId).inserted else { return }
        fetchedAt[userId] = .now
        Task {
            defer { inflight.remove(userId) }
            guard let r = try? await API.call(client, "GET", "/_matrix/client/v3/presence/\(API.path(userId))/status") as? [String: Any],
                  let p = r["presence"] as? String else {
                // A server that doesn't share it: no dot rather than a wrong one.
                of[userId] = nil
                return
            }
            // "online" that hasn't been active for a while reads as away.
            let stale = p == "online" && (r["currently_active"] as? Bool) != true && ((r["last_active_ago"] as? Double) ?? 0) > 600_000
            of[userId] = p == "online" && !stale ? .online : p == "online" || p == "unavailable" ? .away : .offline
        }
    }
}

/// Keeps someone's presence fresh while the view is on screen.
struct WatchPresence: ViewModifier {
    let userId: String?
    @Environment(Presences.self) private var presences
    func body(content: Content) -> some View {
        content
            .onAppear { if let userId { presences.watch(userId) } }
            .onDisappear { if let userId { presences.unwatch(userId) } }
            .onChange(of: userId) { old, new in
                if let old { presences.unwatch(old) }
                if let new { presences.watch(new) }
            }
    }
}
