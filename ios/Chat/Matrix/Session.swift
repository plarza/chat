import AuthenticationServices
import Foundation
import MatrixRustSDK
import UIKit
import os

private let log = Logger(subsystem: "network.aza.chat", category: "session")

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
        guard let s = current, s.userId == userId else { throw ClientError.Generic(msg: "No session for \(userId)", details: nil) }
        return s.sdk
    }

    func saveSessionInKeychain(session: MatrixRustSDK.Session) {
        guard let s = current else { return }
        current = StoredSession(session, store: s.store, passphrase: s.passphrase)
    }
}

/// Calls back from the SDK's threads, in order, onto the main actor.
nonisolated final class Forward<T: Sendable>: @unchecked Sendable {
    let stream: AsyncStream<T>
    private let continuation: AsyncStream<T>.Continuation
    init() { (stream, continuation) = AsyncStream.makeStream(of: T.self) }
    func send(_ value: T) { continuation.yield(value) }
    func finish() { continuation.finish() }
}

nonisolated final class SyncStateListener: SyncServiceStateObserver, @unchecked Sendable {
    let out = Forward<SyncServiceState>()
    func onUpdate(state: SyncServiceState) { out.send(state) }
}

/// A room whose send queue stopped after a failed send.
nonisolated final class SendQueueErrors: SendQueueRoomErrorListener, @unchecked Sendable {
    let out = Forward<String>()
    func onError(roomId: String, error: ClientError) { out.send(roomId) }
}

nonisolated final class SyncIndicatorListener: RoomListServiceSyncIndicatorListener, @unchecked Sendable {
    let out = Forward<Bool>()
    func onUpdate(syncIndicator: RoomListServiceSyncIndicator) { out.send(syncIndicator == .show) }
}

nonisolated final class OwnProfileListener: ProfileListener, @unchecked Sendable {
    let out = Forward<UserProfile>()
    func onUpdate(profile: UserProfile) { out.send(profile) }
}

nonisolated final class VerificationListener: VerificationStateListener, @unchecked Sendable {
    let out = Forward<VerificationState>()
    func onUpdate(status: VerificationState) { out.send(status) }
}

nonisolated final class RecoveryListener: RecoveryStateListener, @unchecked Sendable {
    let out = Forward<RecoveryState>()
    func onUpdate(status: RecoveryState) { out.send(status) }
}

nonisolated final class AuthErrors: ClientDelegate, @unchecked Sendable {
    let out = Forward<Bool>()
    func didReceiveAuthError(isSoftLogout: Bool) { out.send(isSoftLogout) }
    func onBackgroundTaskErrorReport(taskName: String, error: BackgroundTaskFailureReason) {}
}

nonisolated final class UnreadListener: TotalUnreadNotificationsListener, @unchecked Sendable {
    let out = Forward<UInt64>()
    func onUpdate(count: UInt64) { out.send(count) }
}

/// The signed-in client: sign-in (OAuth, as the web app does), restoring, syncing and signing out.
@Observable
final class Session {
    enum Status: Equatable { case booting, signedOut, signingIn, restoring, ready, failed(String) }

    var status: Status = .booting
    var userId: String?
    var displayName: String?
    var avatarURL: String?
    var syncing = false
    var offline = false
    var verified: Bool?
    var recovery: RecoveryState = .unknown
    /// Privacy, kept in account data so the web app follows it too.
    var sendReceipts = true
    var sendTyping = true
    var sharePresence = true

    @ObservationIgnored private(set) var client: Client?
    @ObservationIgnored private(set) var sync: SyncService?
    @ObservationIgnored private(set) var roomList: RoomListService?
    @ObservationIgnored private var handles: [TaskHandle] = []
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored private var sessionStore = SessionStore(nil)
    @ObservationIgnored private var started: [@MainActor (Client, RoomListService) async -> Void] = []
    @ObservationIgnored private var stopped: [@MainActor () -> Void] = []

    static let defaultServer = "matrix.aza.network"
    private static let redirect = "network.aza.chat:/oauth/callback"

    /// Run when a client is signed in and syncing; and when it stops.
    func whenStarted(_ fn: @escaping @MainActor (Client, RoomListService) async -> Void) { started.append(fn) }
    func whenStopped(_ fn: @escaping @MainActor () -> Void) { stopped.append(fn) }

    // MARK: Boot

    func boot() async {
        guard let stored = Keychain.load("session", as: StoredSession.self) else { status = .signedOut; return }
        status = .restoring
        userId = stored.userId
        do {
            sessionStore = SessionStore(stored)
            let client = try await builder(store: stored.store, passphrase: stored.passphrase)
                .homeserverUrl(url: stored.homeserverUrl)
                .build()
            try await client.restoreSession(session: stored.sdk)
            await start(client)
        } catch {
            let message = "\(error)"
            log.error("restore failed: \(message, privacy: .public)")
            // Offline shouldn't sign you out; a broken store should.
            if message.localizedCaseInsensitiveContains("network") || message.localizedCaseInsensitiveContains("connect") || message.localizedCaseInsensitiveContains("timed out") {
                status = .failed("Can't reach the server")
            } else {
                await wipe(stored.store)
                Keychain.delete("session")
                status = .signedOut
            }
        }
    }

    private func builder(store: String, passphrase: String) -> ClientBuilder {
        let (data, cache) = Self.paths(store)
        return ClientBuilder()
            .sqliteStore(config: SqliteStoreBuilder(dataPath: data, cachePath: cache).passphrase(passphrase: passphrase))
            .setSessionDelegate(sessionDelegate: sessionStore)
            .autoEnableCrossSigning(autoEnableCrossSigning: true)
            .backupDownloadStrategy(backupDownloadStrategy: .afterDecryptionFailure)
            .autoEnableBackups(autoEnableBackups: true)
            .threadsEnabled(enabled: true, threadSubscriptions: false)
    }

    nonisolated private static func paths(_ store: String) -> (String, String) {
        let fm = FileManager.default
        let data = fm.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appending(path: "matrix/\(store)")
        let cache = fm.urls(for: .cachesDirectory, in: .userDomainMask)[0].appending(path: "matrix/\(store)")
        try? fm.createDirectory(at: data, withIntermediateDirectories: true)
        try? fm.createDirectory(at: cache, withIntermediateDirectories: true)
        return (data.path(percentEncoded: false), cache.path(percentEncoded: false))
    }

    nonisolated private func wipe(_ store: String) async {
        let (data, cache) = Self.paths(store)
        try? FileManager.default.removeItem(atPath: data)
        try? FileManager.default.removeItem(atPath: cache)
    }

    // MARK: Sign-in

    @ObservationIgnored private var pending: (client: Client, store: String, passphrase: String)?

    /// Finds the server and how it signs in: OAuth, or a password if that's all it has.
    func discover(server: String) async throws -> (oauth: Bool, password: Bool) {
        if let p = pending { pending = nil; await wipe(p.store) }
        let store = UUID().uuidString
        let passphrase = Self.secret()
        sessionStore = SessionStore(nil)
        let client: Client
        do {
            client = try await builder(store: store, passphrase: passphrase)
                .serverNameOrHomeserverUrl(serverNameOrUrl: server.trimmingCharacters(in: .whitespaces))
                .slidingSyncVersionBuilder(versionBuilder: .discover)
                .build()
        } catch {
            await wipe(store)
            throw SignInError.noServer(server)
        }
        pending = (client, store, passphrase)
        let details = await client.homeserverLoginDetails()
        return (details.supportsOauthLogin(), details.supportsPasswordLogin())
    }

    /// Signs in with OAuth in the system's sign-in sheet.
    func signInOAuth(anchor: ASPresentationAnchor) async throws {
        guard let (client, store, passphrase) = pending else { return }
        let config = OAuthConfiguration(clientName: "Chat", redirectUri: Self.redirect, clientUri: "https://chat.aza.network",
                                        logoUri: nil, tosUri: nil, policyUri: nil, staticRegistrations: [:])
        let data = try await client.urlForOauth(oauthConfiguration: config, prompt: nil, loginHint: nil, deviceId: nil, additionalScopes: nil)
        guard let url = URL(string: data.loginUrl()) else { return }
        let callback: URL
        do {
            callback = try await Self.authenticate(url: url, anchor: anchor)
        } catch {
            await client.abortOauthAuth(authorizationData: data)
            throw error
        }
        status = .signingIn
        try await client.loginWithOauthCallback(callbackUrl: callback.absoluteString)
        try await finishSignIn(client, store: store, passphrase: passphrase)
    }

    func signInPassword(user: String, password: String) async throws {
        guard let (client, store, passphrase) = pending else { return }
        status = .signingIn
        do {
            try await client.login(username: user.trimmingCharacters(in: .whitespaces), password: password, initialDeviceName: "Chat on iPhone", deviceId: nil)
        } catch {
            status = .signedOut
            throw error
        }
        try await finishSignIn(client, store: store, passphrase: passphrase)
    }

    private func finishSignIn(_ client: Client, store: String, passphrase: String) async throws {
        pending = nil
        let stored = StoredSession(try client.session(), store: store, passphrase: passphrase)
        sessionStore.current = stored
        await start(client)
    }

    enum SignInError: LocalizedError {
        case noServer(String)
        var errorDescription: String? { switch self { case .noServer(let s): "No Matrix server at \(s)" } }
    }

    private static func authenticate(url: URL, anchor: ASPresentationAnchor) async throws -> URL {
        try await withCheckedThrowingContinuation { cont in
            let session = ASWebAuthenticationSession(url: url, callback: .customScheme("network.aza.chat")) { url, error in
                if let url { cont.resume(returning: url) } else { cont.resume(throwing: error ?? CancellationError()) }
            }
            let provider = AnchorProvider(anchor)
            session.presentationContextProvider = provider
            session.prefersEphemeralWebBrowserSession = false
            objc_setAssociatedObject(session, &AnchorProvider.key, provider, .OBJC_ASSOCIATION_RETAIN)
            session.start()
        }
    }

    private static func secret() -> String {
        var bytes = [UInt8](repeating: 0, count: 32)
        _ = SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes)
        return Data(bytes).base64EncodedString()
    }

    // MARK: Running

    private func start(_ client: Client) async {
        self.client = client
        Media.shared.client = client
        userId = try? client.userId()
        let auth = AuthErrors()
        if let h = try? client.setDelegate(delegate: auth) { handles.append(h) }
        listen(auth.out) { [weak self] _ in Task { await self?.signOut(callServer: false) } }

        client.enableSendQueueUploadProgress(enable: true)
        await client.enableAllSendQueues(enable: true)
        // A send that fails on a blip (a dropped connection, a slow or restarting server) turns off
        // that room's send queue, and the SDK leaves it off: everything sent there afterwards stays
        // pending. Turn it back on after a short wait, longer each time it fails again soon after.
        let sendErrors = SendQueueErrors()
        handles.append(client.subscribeToSendQueueStatus(listener: sendErrors))
        var failures: [String: (count: Int, at: Date)] = [:]
        listen(sendErrors.out) { [weak client] roomId in
            let recent = failures[roomId].map { Date.now.timeIntervalSince($0.at) < 300 } ?? false
            let count = recent ? (failures[roomId]?.count ?? 0) + 1 : 1
            failures[roomId] = (count, .now)
            let wait = min(60, pow(2, Double(count - 1)))
            Task {
                try? await Task.sleep(for: .seconds(wait))
                (try? client?.getRoom(roomId: roomId))?.enableSendQueue(enable: true)
            }
        }
        do {
            let sync = try await client.syncService().withOfflineMode().finish()
            self.sync = sync
            let roomList = sync.roomListService()
            self.roomList = roomList

            let state = SyncStateListener()
            handles.append(sync.state(listener: state))
            listen(state.out) { [weak self, weak client] s in
                self?.offline = s == .offline
                // Back online: anything that was waiting goes out now.
                if s == .running, let client { Task { await client.enableAllSendQueues(enable: true) } }
            }
            let indicator = SyncIndicatorListener()
            handles.append(roomList.syncIndicator(delayBeforeShowingInMs: 800, delayBeforeHidingInMs: 300, listener: indicator))
            listen(indicator.out) { [weak self] on in self?.syncing = on }
            let profile = OwnProfileListener()
            if let h = try? client.subscribeToOwnProfile(listener: profile) { handles.append(h) }
            listen(profile.out) { [weak self] p in
                self?.displayName = p.displayName
                self?.avatarURL = p.avatarUrl
            }
            let encryption = client.encryption()
            let verification = VerificationListener()
            handles.append(encryption.verificationStateListener(listener: verification))
            listen(verification.out) { [weak self] s in self?.verified = s == .unknown ? nil : s == .verified }
            let recovery = RecoveryListener()
            handles.append(encryption.recoveryStateListener(listener: recovery))
            listen(recovery.out) { [weak self] s in self?.recovery = s }
            verified = encryption.verificationState() == .unknown ? nil : encryption.verificationState() == .verified
            self.recovery = encryption.recoveryState()
            let unread = UnreadListener()
            handles.append(client.observeTotalUnreadNotifications(listener: unread, minInterval: 1))
            listen(unread.out) { count in UNUserNotificationBadge.set(Int(count)) }

            status = .ready
            Task {
                await loadPrivacy()
                await updatePresence(active: true)
            }
            for fn in started { await fn(client, roomList) }
            await sync.start()
            displayName = try? await client.displayName()
            avatarURL = try? await client.avatarUrl()
        } catch {
            status = .failed("\(error)")
        }
    }

    /// Feeds an SDK listener's values, in order, to `apply` on the main actor.
    private func listen<T: Sendable>(_ forward: Forward<T>, _ apply: @escaping @MainActor (T) -> Void) {
        tasks.append(Task { for await value in forward.stream { apply(value) } })
    }

    func signOut(callServer: Bool = true) async {
        let client = self.client
        let store = sessionStore.current?.store
        for fn in stopped { fn() }
        for h in handles { h.cancel() }
        handles = []
        for t in tasks { t.cancel() }
        tasks = []
        await sync?.stop()
        if callServer { try? await client?.logout() }
        self.client = nil
        Media.shared.client = nil
        sync = nil
        roomList = nil
        Keychain.delete("session")
        if let store { await wipe(store) }
        userId = nil
        displayName = nil
        avatarURL = nil
        verified = nil
        sendReceipts = true
        sendTyping = true
        sharePresence = true
        status = .signedOut
    }

    /// Back to the foreground: sync again at once.
    func resume() async {
        guard status == .ready, let sync else { return }
        await sync.start()
        await updatePresence(active: true)
    }

    // MARK: Privacy

    static let privacyType = "network.aza.chat.privacy"

    private func loadPrivacy() async {
        guard let json = try? await client?.accountData(eventType: Self.privacyType),
              let obj = try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any] else { return }
        sendReceipts = obj["readReceipts"] as? Bool ?? true
        sendTyping = obj["typing"] as? Bool ?? true
        sharePresence = obj["presence"] as? Bool ?? true
    }

    // MARK: Presence

    /// You're using the app (online) or it's gone to the background (away); offline when you've
    /// chosen not to share it. The SDK sends this with each sync too, so it holds between updates.
    func updatePresence(active: Bool) async {
        guard let client else { return }
        let state: PresenceState = !sharePresence ? .offline : active ? .online : .unavailable
        try? await client.setPresence(presence: state, immediate: true)
    }

    func setPrivacy(receipts: Bool? = nil, typing: Bool? = nil, presence: Bool? = nil) {
        if let receipts { sendReceipts = receipts }
        if let typing { sendTyping = typing }
        if let presence { sharePresence = presence; Task { await updatePresence(active: true) } }
        let body: [String: Bool] = ["readReceipts": sendReceipts, "typing": sendTyping, "presence": sharePresence]
        guard let data = try? JSONSerialization.data(withJSONObject: body), let client else { return }
        Task {
            do { try await client.setAccountData(eventType: Self.privacyType, content: String(decoding: data, as: UTF8.self)) }
            catch { Toasts.shared.error(error) }
        }
    }

    /// Unlock encrypted history with the recovery key.
    func recover(key: String) async throws {
        guard let client else { return }
        try await client.encryption().recover(recoveryKey: key.trimmingCharacters(in: .whitespacesAndNewlines))
    }
}

private final class AnchorProvider: NSObject, ASWebAuthenticationPresentationContextProviding {
    nonisolated(unsafe) static var key = 0
    let anchor: ASPresentationAnchor
    init(_ anchor: ASPresentationAnchor) { self.anchor = anchor }
    nonisolated func presentationAnchor(for session: ASWebAuthenticationSession) -> ASPresentationAnchor {
        MainActor.assumeIsolated { anchor }
    }
}

/// The app icon's badge: unread notifications.
enum UNUserNotificationBadge {
    static func set(_ count: Int) {
        UNUserNotificationCenter.current().setBadgeCount(count)
    }
}

import UserNotifications
