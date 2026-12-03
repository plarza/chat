import AuthenticationServices
import Foundation
import MatrixRustSDK
import UIKit
import os

private let log = Logger(subsystem: "network.aza.chat", category: "session")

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

/// Messages on their way out, in every room.
nonisolated final class SendQueueUpdates: SendQueueRoomUpdateListener, @unchecked Sendable {
    let out = Forward<RoomSendQueueUpdate>()
    func onUpdate(roomId: String, update: RoomSendQueueUpdate) { out.send(update) }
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
    /// In front, or on the way there; and whether the store is closed, as it is in the background.
    @ObservationIgnored private var foreground = true
    @ObservationIgnored private var paused = false
    @ObservationIgnored private var launching = false
    @ObservationIgnored private var settling: Task<Void, Never>?
    @ObservationIgnored private var waiting: [CheckedContinuation<Void, Never>] = []
    /// Messages being sent, by transaction.
    @ObservationIgnored private var outgoing = Set<String>()
    /// The time iOS gives to finish up in the background.
    @ObservationIgnored private var grace = UIBackgroundTaskIdentifier.invalid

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
            // Never signs you out by itself: the store can fail to open for a moment (busy with the
            // notification extension), and wiping it loses your keys. Signing out is offered.
            let offline = message.localizedCaseInsensitiveContains("network") || message.localizedCaseInsensitiveContains("connect") || message.localizedCaseInsensitiveContains("timed out")
            status = .failed(offline ? "Can't reach the server" : "Chat couldn't open your chats")
            settle()
        }
    }

    private func builder(store: String, passphrase: String) -> ClientBuilder {
        let (data, cache) = Store.paths(store)
        return ClientBuilder()
            .sqliteStore(config: SqliteStoreBuilder(dataPath: data, cachePath: cache).passphrase(passphrase: passphrase))
            .setSessionDelegate(sessionDelegate: sessionStore)
            // The notification extension opens the same store: they take turns.
            .crossProcessLockConfig(crossProcessLockConfig: .multiProcess(holderName: "app"))
            .autoEnableCrossSigning(autoEnableCrossSigning: true)
            .backupDownloadStrategy(backupDownloadStrategy: .afterDecryptionFailure)
            .autoEnableBackups(autoEnableBackups: true)
            .threadsEnabled(enabled: true, threadSubscriptions: false)
            // Message search (MessageSearch): an index of what's read here, encrypted with the
            // store's key. In the app's own container, not the group's: only the app searches.
            .withSearchIndexStore(path: Self.searchPath(store), key: passphrase)
    }

    nonisolated private static func searchPath(_ store: String) -> String {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        let url = base.appending(path: "search/\(store)")
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url.path(percentEncoded: false)
    }

    nonisolated private func wipe(_ store: String) async {
        let (data, cache) = Store.paths(store)
        try? FileManager.default.removeItem(atPath: data)
        try? FileManager.default.removeItem(atPath: cache)
        try? FileManager.default.removeItem(atPath: Self.searchPath(store))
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
        launching = true
        self.client = client
        Media.shared.client = client
        Media.shared.awake = { [weak self] in await self?.awake() }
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
        let sends = SendQueueUpdates()
        if let h = try? await client.subscribeToSendQueueUpdates(listener: sends) { handles.append(h) }
        listen(sends.out) { [weak self] in self?.track($0) }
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
            backfill(true)
            displayName = try? await client.displayName()
            avatarURL = try? await client.avatarUrl()
        } catch {
            status = .failed("\(error)")
        }
        launching = false
        // The app may have gone to the background meanwhile.
        settle()
    }

    /// Feeds an SDK listener's values, in order, to `apply` on the main actor.
    private func listen<T: Sendable>(_ forward: Forward<T>, _ apply: @escaping @MainActor (T) -> Void) {
        tasks.append(Task { for await value in forward.stream { apply(value) } })
    }

    func signOut(callServer: Bool = true) async {
        // The store must be open to sign out, and not closing under it.
        await settling?.value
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
        Emotes.shared.clear()
        sync = nil
        backfill(false)
        roomList = nil
        paused = false
        outgoing = []
        wakeWaiting()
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

    // MARK: Foreground and background

    // The store is in the app group, and iOS kills an app suspended while it holds a lock on a file
    // there (0xdead10cc). So in the background the sync stops and the store closes, and both come
    // back with the app.

    func setForeground(_ on: Bool) {
        foreground = on
        if on { settle() } else {
            beginGrace()
            settle()
        }
    }

    /// Returns once the store is open: in front of anything that can run as the app comes back,
    /// such as a tapped notification's chat.
    func awake() async {
        guard paused else { return }
        await withCheckedContinuation { waiting.append($0) }
    }

    private func wakeWaiting() {
        let w = waiting
        waiting = []
        for c in w { c.resume() }
    }

    /// Still starting or signing in: `start` settles once it's done.
    private var starting: Bool { launching || status == .restoring || status == .booting || status == .signingIn }

    /// Opens or closes the store to match where the app is, one change at a time.
    private func settle() {
        guard settling == nil, !starting else { return }
        guard let client = client ?? pending?.client else { paused = false; wakeWaiting(); endGrace(); return }
        settling = Task {
            while foreground == paused {
                if foreground {
                    do { try await client.resume() } catch {
                        let message = "\(error)"
                        log.error("resume failed: \(message, privacy: .public)")
                        Toasts.shared.error(error)
                        break
                    }
                    paused = false
                    wakeWaiting()
                    await sync?.start()
                    backfill(true)
                    Task { await updatePresence(active: true) }
                } else {
                    await pause(client)
                }
            }
            settling = nil
            if foreground || paused { endGrace() }
        }
    }

    private func pause(_ client: Client) async {
        let away = Task { await updatePresence(active: false) }
        // A message just sent goes out first, if it can in the time iOS allows.
        let deadline = ContinuousClock.now + .seconds(12)
        while !outgoing.isEmpty, !foreground, ContinuousClock.now < deadline { try? await Task.sleep(for: .milliseconds(100)) }
        // So does being away, unless the network is slow.
        _ = await first(of: away, within: .seconds(3))
        guard !foreground else { Task { await updatePresence(active: true) }; return }
        backfill(false)
        await sync?.stop()
        // Set first: even a pause that fails partway has closed some of the store.
        paused = true
        do { try await client.pause() } catch {
            let message = "\(error)"
            log.error("pause failed: \(message, privacy: .public)")
        }
    }

    /// Waits for a task, but no longer than `limit`: the SDK's calls don't stop when cancelled.
    private func first(of task: Task<Void, Never>, within limit: Duration) async {
        let done = AsyncStream<Void>.makeStream()
        Task { await task.value; done.continuation.yield() }
        let timer = Task { try? await Task.sleep(for: limit); done.continuation.yield() }
        for await _ in done.stream { break }
        timer.cancel()
    }

    private func track(_ update: RoomSendQueueUpdate) {
        switch update {
        case .newLocalEvent(let txn), .retryEvent(let txn): outgoing.insert(txn)
        case .sentEvent(let txn, _), .cancelledLocalEvent(let txn): outgoing.remove(txn)
        case .sendError(let txn, _, _): outgoing.remove(txn)
        default: break
        }
    }

    private func beginGrace() {
        guard grace == .invalid else { return }
        grace = UIApplication.shared.beginBackgroundTask(withName: "Closing the store") { [weak self] in
            MainActor.assumeIsolated { self?.endGrace() }
        }
    }

    private func endGrace() {
        guard grace != .invalid else { return }
        UIApplication.shared.endBackgroundTask(grace)
        grace = .invalid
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
    /// History for the search index (three months of every chat), fetched while the app is in
    /// front, a little at a time behind everything else it asks the server for.
    @ObservationIgnored private var searchBackfill: TaskHandle?
    private func backfill(_ on: Bool) {
        searchBackfill?.cancel()
        searchBackfill = on ? client?.runSearchBackfill(strategy: .foreground) : nil
    }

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
