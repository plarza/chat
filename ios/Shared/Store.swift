import Foundation

// Where the app and its notification extension keep what they share: the account (in the
// Keychain) and its store (in the app group's container).

nonisolated enum Store {
    static let group = "group.network.aza.chat"

    /// The app group's Application Support: every store is under it.
    static var base: URL {
        let fm = FileManager.default
        return fm.containerURL(forSecurityApplicationGroupIdentifier: group)?.appending(path: "Library/Application Support")
            ?? fm.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
    }
}

/// The session matrix-rust-sdk kept (the engine before this one), in the Keychain: read once, to
/// take it over without signing in again.
nonisolated struct LegacySession: Codable, Sendable {
    var accessToken: String
    var refreshToken: String?
    var userId: String
    var deviceId: String
    var homeserverUrl: String
    var oauthData: String?
    /// Its store's folder (under the app group's Application Support/matrix and Caches/matrix),
    /// and its passphrase.
    var store: String
    var passphrase: String

    static let keychain = "session"

    static func load() -> LegacySession? { Keychain.load(keychain, as: LegacySession.self) }
    static func delete() { Keychain.delete(keychain) }

    /// The record the engine takes over (`adoptSession`), as JSON.
    var adoptable: String {
        var v: [String: Any] = ["homeserverUrl": homeserverUrl, "userId": userId, "deviceId": deviceId, "accessToken": accessToken]
        if let refreshToken { v["refreshToken"] = refreshToken }
        if let oauthData { v["oauthData"] = oauthData }
        return String(decoding: (try? JSONSerialization.data(withJSONObject: v)) ?? Data(), as: UTF8.self)
    }

    /// Its data folder, relative to the group's Application Support: the crypto store stays there.
    var folder: String { "matrix/\(store)" }

    /// What it kept that the engine doesn't use: its state and event cache, and its search index.
    func removeLeftovers(in dir: String) {
        let fm = FileManager.default
        for name in (try? fm.contentsOfDirectory(atPath: dir)) ?? [] where !name.hasPrefix("matrix-sdk-crypto") && !name.hasPrefix("chat.") && name != "session.lock" {
            try? fm.removeItem(atPath: (dir as NSString).appendingPathComponent(name))
        }
        let caches = fm.containerURL(forSecurityApplicationGroupIdentifier: Store.group)?.appending(path: "Library/Caches/matrix/\(store)")
        if let caches { try? fm.removeItem(at: caches) }
        let search = fm.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "search/\(store)")
        try? fm.removeItem(at: search)
    }
}

/// Whether the app is open and syncing, for the notification extension: it then leaves the keys
/// to the app rather than fetching them at the same time. The app marks it every few seconds
/// while it's in front, so an app that's gone without saying so stops counting soon.
nonisolated enum Foreground {
    private static let key = "appInFront"
    private static var defaults: UserDefaults? { UserDefaults(suiteName: Store.group) }

    /// How often the app marks it, and how long a mark holds.
    static let every: Duration = .seconds(10)
    private static let holds: TimeInterval = 25

    static func mark(_ on: Bool) {
        defaults?.set(on ? Date.now.timeIntervalSince1970 : 0, forKey: key)
    }

    static var isApp: Bool {
        let at = defaults?.double(forKey: key) ?? 0
        return at > 0 && Date.now.timeIntervalSince1970 - at < holds
    }
}
