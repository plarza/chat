import Foundation
import MatrixRustSDK

// What the app and its notification extension share: the signed-in session (in the Keychain) and
// the SDK's store (in the app group's container).

/// What's stored to come back signed in: the SDK's session, and the store it belongs to.
nonisolated struct StoredSession: Codable, Sendable {
    var accessToken: String
    var refreshToken: String?
    var userId: String
    var deviceId: String
    var homeserverUrl: String
    var oauthData: String?
    var slidingSync: Bool
    /// The store's folder (under Application Support and Caches) and its passphrase.
    var store: String
    var passphrase: String

    init(_ s: MatrixRustSDK.Session, store: String, passphrase: String) {
        accessToken = s.accessToken
        refreshToken = s.refreshToken
        userId = s.userId
        deviceId = s.deviceId
        homeserverUrl = s.homeserverUrl
        oauthData = s.oauthData
        slidingSync = s.slidingSyncVersion != .none
        self.store = store
        self.passphrase = passphrase
    }

    var sdk: MatrixRustSDK.Session {
        .init(accessToken: accessToken, refreshToken: refreshToken, userId: userId, deviceId: deviceId,
              homeserverUrl: homeserverUrl, oauthData: oauthData, slidingSyncVersion: slidingSync ? .stable : .none)
    }
}

/// The SDK refreshes OAuth tokens on its own thread and hands the new session here.
nonisolated final class SessionStore: ClientSessionDelegate, @unchecked Sendable {
    private let lock = NSLock()
    private var stored: StoredSession?

    init(_ stored: StoredSession?) { self.stored = stored }

    var current: StoredSession? {
        get { lock.withLock { stored } }
        set { lock.withLock { stored = newValue }; if let newValue { Keychain.save("session", newValue) } }
    }

    func retrieveSessionFromKeychain(userId: String) throws -> MatrixRustSDK.Session {
        // The other process (the app, or its notification extension) may have refreshed it.
        if let fresh = Keychain.load("session", as: StoredSession.self), fresh.userId == userId { lock.withLock { stored = fresh } }
        guard let s = current, s.userId == userId else { throw ClientError.Generic(msg: "No session for \(userId)", details: nil) }
        return s.sdk
    }

    func saveSessionInKeychain(session: MatrixRustSDK.Session) {
        guard let s = current else { return }
        current = StoredSession(session, store: s.store, passphrase: s.passphrase)
    }
}

/// Where the SDK's stores live: the app group's container, so the notification extension can read
/// them too.
nonisolated enum Store {
    static let group = "group.network.aza.chat"

    /// A store's data and cache folders, made if they're missing. A store from before it moved to the
    /// app group (in the app's own container) moves there first.
    static func paths(_ store: String) -> (String, String) {
        let fm = FileManager.default
        let own = (fm.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0], fm.urls(for: .cachesDirectory, in: .userDomainMask)[0])
        let base = fm.containerURL(forSecurityApplicationGroupIdentifier: group).map { ($0.appending(path: "Library/Application Support"), $0.appending(path: "Library/Caches")) } ?? own
        let data = base.0.appending(path: "matrix/\(store)")
        let cache = base.1.appending(path: "matrix/\(store)")
        for (old, new) in [(own.0.appending(path: "matrix/\(store)"), data), (own.1.appending(path: "matrix/\(store)"), cache)] where old != new {
            guard fm.fileExists(atPath: old.path(percentEncoded: false)), !fm.fileExists(atPath: new.path(percentEncoded: false)) else { continue }
            try? fm.createDirectory(at: new.deletingLastPathComponent(), withIntermediateDirectories: true)
            try? fm.moveItem(at: old, to: new)
        }
        try? fm.createDirectory(at: data, withIntermediateDirectories: true)
        try? fm.createDirectory(at: cache, withIntermediateDirectories: true)
        return (data.path(percentEncoded: false), cache.path(percentEncoded: false))
    }
}
