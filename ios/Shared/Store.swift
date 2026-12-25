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
