import AuthenticationServices
import ChatEngine
import Foundation
import UIKit
import UserNotifications
import os

private let log = Logger(subsystem: "network.aza.chat", category: "session")

/// The signed-in account, on Chat's engine: sign-in (OAuth, as the web app does), restoring,
/// syncing, the background, and signing out.
@Observable
final class Session {
    enum Status: Equatable { case booting, signedOut, signingIn, restoring, ready, failed(String) }
    enum Recovery: Equatable { case unknown, enabled, disabled, incomplete }

    var status: Status = .booting
    var userId: String?
    var displayName: String?
    var avatarURL: String?
    var syncing = false
    var offline = false
    var verified: Bool?
    var recovery: Recovery = .unknown
    /// Whether another of your devices could verify this one.
    var hasOtherDevices: Bool?
    /// Privacy, kept in account data so the web app follows it too.
    var sendReceipts = true
    var sendTyping = true
    var sharePresence = true

    @ObservationIgnored private(set) var client: EngineClient?
    @ObservationIgnored private var topics = Topics()
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored private var started: [@MainActor (EngineClient) async -> Void] = []
    @ObservationIgnored private var stopped: [@MainActor () -> Void] = []

    static let defaultServer = "matrix.aza.network"
    /// In front, or on the way there; and whether the engine is closed, as it is in the background.
    @ObservationIgnored private var foreground = true
    @ObservationIgnored private var paused = false
    @ObservationIgnored private var settling: Task<Void, Never>?
    @ObservationIgnored private var waiting: [CheckedContinuation<Void, Never>] = []
    /// Whether messages are still on their way out (the room list knows).
    @ObservationIgnored var sending: () -> Bool = { false }
    /// Messages being made ready to send (photos and videos encoding): the engine stays open for
    /// them, as long as iOS allows.
    @ObservationIgnored static var preparing = 0
    /// The time iOS gives to finish up in the background.
    @ObservationIgnored private var grace = UIBackgroundTaskIdentifier.invalid

    private static let redirect = "network.aza.chat:/oauth/callback"

    /// Run when an account is open and syncing; and when it's signed out.
    func whenStarted(_ fn: @escaping @MainActor (EngineClient) async -> Void) { started.append(fn) }
    func whenStopped(_ fn: @escaping @MainActor () -> Void) { stopped.append(fn) }

    // MARK: Boot

    func boot() async {
        // Started before the phone's first unlock (iOS can): the account can't be read until
        // then, which isn't the same as there being none.
        var stored: Account?
        while true {
            let unlocked = NotificationCenter.default.notifications(named: UIApplication.protectedDataDidBecomeAvailableNotification)
            do { stored = try Account.read(); break } catch {
                if UIApplication.shared.isProtectedDataAvailable { continue }
                log.info("the Keychain is locked: waiting for the first unlock")
                for await _ in unlocked { break }
            }
        }
        if let account = stored {
            status = .restoring
            await open(account)
            return
        }
        status = .signedOut
    }

    private func fail(_ error: Error) {
        let message = error.localizedDescription
        log.error("open failed: \(message, privacy: .public)")
        // Never signs you out by itself: a store that fails to open for a moment keeps your keys.
        // Signing out is offered.
        let offline = (error as? ChatError)?.network == true || message.localizedCaseInsensitiveContains("reach")
        status = .failed(offline ? "Can't reach the server" : "Chat couldn't open your chats")
    }

    // MARK: Sign-in

    /// Finds the server and how it signs in: OAuth, or a password if that's all it has.
    func discover(server: String) async throws -> (oauth: Bool, password: Bool) {
        let s = server.trimmingCharacters(in: .whitespaces)
        let json: String
        do { json = try await translating { try await ChatEngine.discover(server: s) } } catch { throw SignInError.noServer(s) }
        let d = (try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any]) ?? [:]
        if d["slidingSync"] as? Bool == false { throw SignInError.noSlidingSync(s) }
        return (d["supportsOAuth"] as? Bool ?? false, d["supportsPassword"] as? Bool ?? false)
    }

    /// Signs in with OAuth in the system's sign-in sheet.
    func signInOAuth(anchor: ASPresentationAnchor) async throws {
        let link = try await translating { try await startOauth(redirectUri: Self.redirect, clientUri: "https://chat.aza.network", clientName: "Chat", logoUri: nil) }
        guard let url = URL(string: link) else { return }
        let callback: URL
        do { callback = try await Self.authenticate(url: url, anchor: anchor) } catch {
            abortOauth()
            throw error
        }
        status = .signingIn
        do { try await translating { try await finishOauth(callbackUrl: callback.absoluteString) } } catch {
            status = .signedOut
            throw error
        }
        await finishSignIn()
    }

    func signInPassword(user: String, password: String) async throws {
        status = .signingIn
        do {
            try await translating { try await loginPassword(username: user.trimmingCharacters(in: .whitespaces), password: password, deviceName: "Chat on iPhone") }
        } catch {
            status = .signedOut
            throw error
        }
        await finishSignIn()
    }

    private func finishSignIn() async {
        await open(Account.new(), fresh: true)
    }

    enum SignInError: LocalizedError {
        case noServer(String), noSlidingSync(String)
        var errorDescription: String? {
            switch self {
            case .noServer(let s): "No Matrix server at \(s)"
            case .noSlidingSync(let s): "\(s) doesn't support sliding sync"
            }
        }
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

    // MARK: Running

    /// Opens the account's store and starts syncing. `fresh`: a sign-in just finished, kept only
    /// once its store is open.
    private func open(_ account: Account, fresh: Bool = false) async {
        topics = Topics()
        let client: EngineClient
        do {
            client = try await EngineClient.open(account, sync: true, topics: topics)
        } catch {
            // A store with no session in it never will have one: signed out, and it goes.
            let none = (error as? ChatError)?.message == "Not signed in"
            if fresh || none { try? await translating { try await deleteStores(dir: account.dir) } }
            if none, !fresh { Account.delete(); status = .signedOut; return }
            if fresh { status = .signedOut; Toasts.shared.error(error) } else { fail(error) }
            return
        }
        if fresh { account.save() }
        self.client = client
        userId = client.userId
        Media.shared.client = client
        listen(client)
        status = .ready
        for fn in started { await fn(client) }
        Task { await loadPrivacy(); await updatePresence(active: true) }
        mark()
        settle()
    }

    /// The account's state, as the engine sends it.
    private func listen(_ client: EngineClient) {
        tasks.append(Task { [weak self] in
            for await u in client.updates("session") {
                guard let s = Wire.decode(Wire.Session.self, u.data) else { continue }
                self?.apply(s)
            }
        })
        tasks.append(Task { [weak self] in
            for await u in client.updates("crypto") {
                guard let c = Wire.decode(Wire.Crypto.self, u.data) else { continue }
                self?.verified = c.verification == "unknown" ? nil : c.verification == "verified"
                self?.recovery = switch c.recovery { case "enabled": .enabled; case "disabled": .disabled; case "incomplete": .incomplete; default: .unknown }
                self?.hasOtherDevices = c.hasOtherDevices
            }
        })
        tasks.append(Task { [weak self] in
            for await _ in client.updates("signedOut") { await self?.signOut(callServer: false) }
        })
    }

    private func apply(_ s: Wire.Session) {
        if displayName != s.displayName { displayName = s.displayName }
        if avatarURL != s.avatarUrl { avatarURL = s.avatarUrl }
        syncing = s.syncing
        offline = s.sync == "offline"
    }

    func signOut(callServer: Bool = true) async {
        // The engine must be open to sign out, and not closing under it.
        await settling?.value
        let client = self.client
        for fn in stopped { fn() }
        for t in tasks { t.cancel() }
        tasks = []
        if let client {
            if callServer, (try? await client.logout()) != nil {
                // Signed out at the server, and the store deleted.
            } else {
                await client.pause()
                try? await translating { try await deleteStores(dir: client.dir) }
            }
        }
        topics.reset()
        self.client = nil
        Media.shared.client = nil
        Emotes.shared.clear()
        paused = false
        wakeWaiting()
        Account.delete()
        mark()
        userId = nil
        displayName = nil
        avatarURL = nil
        verified = nil
        recovery = .unknown
        sendReceipts = true
        sendTyping = true
        sharePresence = true
        status = .signedOut
    }

    // MARK: Foreground and background

    // The store is in the app group, and iOS kills an app suspended while it holds a lock on a file
    // there (0xdead10cc). So in the background the engine closes, and opens again with the app.

    func setForeground(_ on: Bool) {
        foreground = on
        if !on { beginGrace() }
        mark()
        settle()
    }

    /// Tells the notification extension the app is open and syncing, every few seconds while it is.
    @ObservationIgnored private var marking: Task<Void, Never>?
    private func mark() {
        marking?.cancel()
        marking = nil
        let on = foreground && client != nil
        Foreground.mark(on)
        guard on else { return }
        marking = Task {
            while !Task.isCancelled {
                try? await Task.sleep(for: Foreground.every)
                if !Task.isCancelled { Foreground.mark(true) }
            }
        }
    }

    /// Returns once the engine is open: in front of anything that can run as the app comes back,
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

    /// Opens or closes the engine to match where the app is, one change at a time.
    private func settle() {
        guard settling == nil, status == .ready else { return }
        guard let client else { paused = false; wakeWaiting(); endGrace(); return }
        settling = Task {
            while foreground == paused {
                if foreground {
                    do { try await client.resume() } catch {
                        log.error("resume failed: \(error.localizedDescription, privacy: .public)")
                        Toasts.shared.error(error)
                        break
                    }
                    paused = false
                    wakeWaiting()
                    client.wake()
                    Task { await updatePresence(active: true) }
                } else {
                    await pause(client)
                }
            }
            settling = nil
            if foreground || paused { endGrace() }
        }
    }

    private func pause(_ client: EngineClient) async {
        let away = Task { await updatePresence(active: false) }
        // A message just sent goes out first, if it can in the time iOS allows (what doesn't
        // waits in the store, and goes when the app's back).
        let allowed = min(max(UIApplication.shared.backgroundTimeRemaining - 6, 5), 25)
        let deadline = ContinuousClock.now + .seconds(allowed)
        while sending() || Self.preparing > 0, !foreground, ContinuousClock.now < deadline { try? await Task.sleep(for: .milliseconds(100)) }
        // So does being away, unless the network is slow.
        _ = await first(of: away, within: .seconds(3))
        guard !foreground else { Task { await updatePresence(active: true) }; return }
        // Set first: calls from here wait for the engine to open again.
        paused = true
        await client.pause()
    }

    /// Waits for a task, but no longer than `limit`.
    private func first(of task: Task<Void, Never>, within limit: Duration) async {
        let done = AsyncStream<Void>.makeStream()
        Task { await task.value; done.continuation.yield() }
        let timer = Task { try? await Task.sleep(for: limit); done.continuation.yield() }
        for await _ in done.stream { break }
        timer.cancel()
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
        guard let obj = try? await client?.call("getAccountData", Self.privacyType) as? [String: Any] else { return }
        sendReceipts = obj["readReceipts"] as? Bool ?? true
        sendTyping = obj["typing"] as? Bool ?? true
        sharePresence = obj["presence"] as? Bool ?? true
    }

    // MARK: Presence

    /// You're using the app (online) or it's gone to the background (away); offline when you've
    /// chosen not to share it.
    func updatePresence(active: Bool) async {
        guard let client else { return }
        let state = !sharePresence ? "offline" : active ? "online" : "unavailable"
        _ = try? await client.call("setPresence", state)
    }

    func setPrivacy(receipts: Bool? = nil, typing: Bool? = nil, presence: Bool? = nil) {
        if let receipts { sendReceipts = receipts }
        if let typing { sendTyping = typing }
        if let presence { sharePresence = presence; Task { await updatePresence(active: true) } }
        let body: [String: Bool] = ["readReceipts": sendReceipts, "typing": sendTyping, "presence": sharePresence]
        guard let client else { return }
        Task {
            do { try await client.call("setAccountData", ["type": Self.privacyType, "content": body]) }
            catch { Toasts.shared.error(error) }
        }
    }

    /// Unlock encrypted history with the recovery key.
    func recover(key: String) async throws {
        try await client?.call("recover", key.trimmingCharacters(in: .whitespacesAndNewlines))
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
