import Foundation
import SwiftUI

/// The colour each person chose for their name (MSC4522, `{ on_dark, on_light }` in their
/// profile), asked for once every ten minutes at most, as the web app's people.svelte.ts. Someone
/// who chose none shows in the plain text colour.
@Observable
final class NameColors {
    nonisolated struct Pair: Equatable, Sendable { let dark: String; let light: String }

    private(set) var of: [String: Pair] = [:]

    @ObservationIgnored private var askedAt: [String: (date: Date, id: UUID)] = [:]
    @ObservationIgnored private weak var session: Session?

    init(session: Session) {
        self.session = session
        session.whenStopped { [weak self] in
            self?.of = [:]
            self?.askedAt = [:]
        }
    }

    /// Their colour in this mode, or nil for the plain text colour.
    func color(_ userId: String, dark: Bool) -> Color? {
        ask(userId)
        return of[userId].flatMap { Color(hex: dark ? $0.dark : $0.light) }
    }

    /// Your own, set from Account: shown at once, before the server's answer.
    func set(_ userId: String, _ pair: Pair?) {
        of[userId] = pair
        askedAt[userId] = (.now, UUID())
    }

    private func ask(_ userId: String) {
        guard Date.now.timeIntervalSince(askedAt[userId]?.date ?? .distantPast) > 600, let client = session?.client else { return }
        let id = UUID()
        askedAt[userId] = (.now, id)
        Task { [weak self] in
            guard let profile = try? await API.call(client, "GET", "/_matrix/client/v3/profile/\(API.path(userId))") as? [String: Any] else { return }
            guard let self, session?.client === client, askedAt[userId]?.id == id else { return }
            let pair = Self.pair(profile)
            if of[userId] != pair { of[userId] = pair }
        }
    }

    /// The stable field first, then the unstable one this app writes until the proposal lands.
    static func pair(_ profile: [String: Any]) -> Pair? {
        for key in ["m.color_preference", ProfileField.color] {
            guard let v = profile[key] as? [String: Any] else { continue }
            let hex = { (s: Any?) in (s as? String).flatMap { $0.hasPrefix("#") && ($0.count == 7 || $0.count == 4) ? $0 : nil } }
            if let d = hex(v["on_dark"]) ?? hex(v["on_light"]), let l = hex(v["on_light"]) ?? hex(v["on_dark"]) { return Pair(dark: d, light: l) }
        }
        return nil
    }
}
