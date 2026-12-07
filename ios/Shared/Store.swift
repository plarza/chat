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
