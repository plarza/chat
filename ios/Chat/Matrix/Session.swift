import AuthenticationServices
import ChatEngine
import Foundation
import UIKit
import UserNotifications
import os

private let log = Logger(subsystem: "network.aza.chat", category: "session")

/// The app only waits for outgoing work while iOS gives it background time.
/// Any change to the queue or the foreground state wakes this single waiter.
@MainActor
final class OutgoingWork {
    private var preparing = 0
    private var sending = 0
    private var wake: AsyncStream<Void>.Continuation?

    func begin() { preparing += 1 }
    func end() { preparing -= 1; signal() }
    func set(_ count: Int) {
        if count != sending { sending = count; signal() }
    }
    func signal() { wake?.yield() }

    func drain(until deadline: ContinuousClock.Instant, whileAway: () -> Bool) async {
        guard preparing > 0 || sending > 0 else { return }
        let (stream, sender) = AsyncStream<Void>.makeStream(bufferingPolicy: .bufferingNewest(1))
        wake = sender
        let timeout = Task {
            try? await Task.sleep(until: deadline, clock: .continuous)
            sender.finish()
        }
        defer { timeout.cancel(); sender.finish(); wake = nil }
        for await _ in stream {
            if !whileAway() || (preparing == 0 && sending == 0) { break }
        }
    }
}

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
    private(set) var settings: Wire.Settings?
    @ObservationIgnored private var preferences: [@MainActor (Wire.Settings) -> Void] = []
    @ObservationIgnored private var savingPrivacy: Task<Void, Never>?
    @ObservationIgnored private var privacyRevision = UUID()
    @ObservationIgnored private var presenceWrite: Task<Void, Never>?
    private var pendingPrivacy: Wire.Settings.Privacy?
    var sendReceipts: Bool { (pendingPrivacy ?? settings?.privacy)?.readReceipts ?? false }
    var sendTyping: Bool { (pendingPrivacy ?? settings?.privacy)?.typing ?? false }
    var sharePresence: Bool { (pendingPrivacy ?? settings?.privacy)?.presence ?? false }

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
    @ObservationIgnored private var waiting: [UUID: CheckedContinuation<Void, Never>] = [:]
    @ObservationIgnored private var retry: Task<Void, Never>?
    @ObservationIgnored private var ending: Task<Void, Never>?
    @ObservationIgnored private(set) var outgoing = OutgoingWork()
    func outgoingChanged(_ count: Int) { outgoing.set(count) }

    /// The time iOS gives to finish up in the background.
    @ObservationIgnored private var grace = UIBackgroundTaskIdentifier.invalid

    private static let redirect = "network.aza.chat:/oauth/callback"

    /// Run when an account is open and syncing; and when it's signed out.
    func whenStarted(_ fn: @escaping @MainActor (EngineClient) async -> Void) { started.append(fn) }
    func whenSettingsChange(_ fn: @escaping @MainActor (Wire.Settings) -> Void) { preferences.append(fn) }
    func whenStopped(_ fn: @escaping @MainActor () -> Void) { stopped.append(fn) }

    // MARK: Boot

    @ObservationIgnored private var booting = false
    func boot() async {
        guard !booting, ending == nil, client == nil else { return }
        booting = true
        defer { booting = false }
        // Started before the phone's first unlock (iOS can): the account can't be read until
        // then, which isn't the same as there being none.
        var stored: Account?
        while true {
            let unlocked = NotificationCenter.default.notifications(named: UIApplication.protectedDataDidBecomeAvailableNotification)
            do { stored = try Account.read(); break } catch {
                if UIApplication.shared.isProtectedDataAvailable { fail(error); return }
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
        guard let url = URL(string: link), ["http", "https"].contains(url.scheme?.lowercased()), url.host != nil else {
            abortOauth()
            throw SignInError.cannotOpen
        }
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
        // The previous account may still be revoking its server session.
        await ending?.value
        await open(Account.new(), fresh: true)
    }

    enum SignInError: LocalizedError {
        case noServer(String), noSlidingSync(String), cannotOpen
        var errorDescription: String? {
            switch self {
            case .cannotOpen: "Couldn’t open the sign-in window"
            case .noServer(let s): "No Matrix server at \(s)"
            case .noSlidingSync(let s): "\(s) doesn't support sliding sync"
            }
        }
    }

    private static func authenticate(url: URL, anchor: ASPresentationAnchor) async throws -> URL {
        // A failed start need not invoke the callback. A late callback after
        // cancellation is harmless once the stream has finished.
        let (result, completion) = AsyncThrowingStream<URL, Error>.makeStream()
        let session = ASWebAuthenticationSession(url: url, callback: .customScheme("network.aza.chat")) { url, error in
            if let url { completion.yield(url) }
            completion.finish(throwing: error)
        }
        let provider = AnchorProvider(anchor)
        session.presentationContextProvider = provider
        defer {
            completion.finish()
            if Task.isCancelled { session.cancel() }
            withExtendedLifetime(provider) {}
        }
        try Task.checkCancellation()
        guard session.start() else { throw SignInError.cannotOpen }
        var iterator = result.makeAsyncIterator()
        guard let callback = try await iterator.next() else { throw CancellationError() }
        try Task.checkCancellation()
        return callback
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
            if none, !fresh {
                do { try Account.delete(); status = .signedOut } catch { fail(error) }
                return
            }
            if fresh { status = .signedOut; Toasts.shared.error(error) } else { fail(error) }
            return
        }
        if fresh {
            do { try account.save() }
            catch {
                if (try? await client.logout()) == nil {
                    await client.finish()
                    try? await translating { try await deleteStores(dir: client.dir) }
                }
                status = .signedOut
                Toasts.shared.error(error)
                return
            }
        }
        self.client = client
        userId = client.userId
        Media.shared.client = client
        listen(client)
        status = .ready
        for fn in started {
            guard self.client === client, ending == nil else { return }
            await fn(client)
        }
        guard self.client === client, ending == nil else { return }
        mark()
        settle()
    }

    /// The account's state, as the engine sends it.
    private func listen(_ client: EngineClient) {
        tasks.append(Task { [weak self] in
            for await next in client.decoded(client.updates("settings"), as: Wire.Settings.self) {
                guard !Task.isCancelled, let self, self.client === client else { return }
                let previous = settings?.privacy.presence
                settings = next
                for fn in preferences { fn(next) }
                if previous != next.privacy.presence && foreground {
                    _ = schedulePresence(active: true)
                }
            }
        })
        tasks.append(Task { [weak self] in
            for await u in client.updates("session") {
                guard !Task.isCancelled, self?.client === client else { return }
                guard let s = Wire.decode(Wire.Session.self, u.data) else { continue }
                self?.apply(s)
            }
        })
        tasks.append(Task { [weak self] in
            for await u in client.updates("crypto") {
                guard !Task.isCancelled, self?.client === client else { return }
                guard let c = Wire.decode(Wire.Crypto.self, u.data) else { continue }
                self?.verified = c.verification == "unknown" ? nil : c.verification == "verified"
                self?.recovery = switch c.recovery { case "enabled": .enabled; case "disabled": .disabled; case "incomplete": .incomplete; default: .unknown }
                self?.hasOtherDevices = c.hasOtherDevices
            }
        })
        tasks.append(Task { [weak self] in
            for await _ in client.updates("signedOut") {
                guard !Task.isCancelled, self?.client === client else { return }
                await self?.signOut(callServer: false)
                return
            }
        })
    }

    private func apply(_ s: Wire.Session) {
        if displayName != s.displayName { displayName = s.displayName }
        if avatarURL != s.avatarUrl { avatarURL = s.avatarUrl }
        syncing = s.syncing
        offline = s.sync == "offline"
    }

    func signOut(callServer: Bool = true) async {
        if let ending { await ending.value; return }
        let task = Task { await teardown(callServer: callServer) }
        ending = task
        await task.value
        ending = nil
    }

    private func teardown(callServer: Bool) async {
        retry?.cancel()
        retry = nil
        outgoing.signal()
        await settling?.value
        let client = self.client
        self.client = nil
        Media.shared.client = nil
        mark()
        for fn in stopped { fn() }
        for t in tasks { t.cancel() }
        tasks = []
        topics.reset()
        outgoing = OutgoingWork()
        endGrace()
        Emotes.shared.clear()
        MessageText.clear()
        RichText.clear()
        paused = false
        wakeWaiting()
        mark()
        userId = nil
        displayName = nil
        avatarURL = nil
        verified = nil
        syncing = false
        offline = false
        hasOtherDevices = nil
        recovery = .unknown
        savingPrivacy?.cancel()
        savingPrivacy = nil
        presenceWrite?.cancel()
        presenceWrite = nil
        pendingPrivacy = nil
        settings = nil
        // Remove the shared key before returning to sign-in. Network
        // revocation may take several seconds. Keep it inside the existing
        // teardown task so a new engine waits for the old store to close.
        do {
            try Account.delete()
            status = .signedOut
        } catch {
            status = .failed("Chat couldn’t remove the saved account")
            Toasts.shared.error(error)
        }
        if let client {
            if callServer, (try? await client.logout()) != nil {
                // Signed out at the server, and the store deleted.
            } else {
                await client.finish()
                try? await translating { try await deleteStores(dir: client.dir) }
            }
        }
    }

    // MARK: Foreground and background

    // The store is in the app group, and iOS kills an app suspended while it holds a lock on a file
    // there (0xdead10cc). So in the background the engine closes, and opens again with the app.

    func setForeground(_ on: Bool) {
        foreground = on
        outgoing.signal()
        if !on && client != nil { beginGrace() }
        if on { retry?.cancel(); retry = nil }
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
        let id = UUID()
        await withTaskCancellationHandler {
            await withCheckedContinuation { continuation in
                if Task.isCancelled || !paused || retry != nil { continuation.resume() }
                else { waiting[id] = continuation }
            }
        } onCancel: {
            Task { @MainActor [weak self] in self?.waiting.removeValue(forKey: id)?.resume() }
        }
    }

    private func wakeWaiting() {
        let w = waiting.values
        waiting = [:]
        for c in w { c.resume() }
    }

    /// Reconcile a single desired state after every suspension point. Sign-out
    /// joins the running transition before it touches the underlying files.
    private func settle() {
        guard settling == nil, ending == nil, status == .ready, let client else { return }
        settling = Task { [self] in
            defer {
                settling = nil
                if foreground || paused { endGrace() }
            }
            while self.client === client && ending == nil && foreground == paused {
                if !foreground {
                    await park(client)
                    continue
                }
                do { try await client.resume() }
                catch {
                    log.error("resume failed: \(error.localizedDescription, privacy: .public)")
                    offline = true
                    wakeWaiting()
                    guard foreground, ending == nil else { return }
                    retry = Task { [weak self] in
                        do { try await Task.sleep(for: .seconds(3)) } catch { return }
                        guard let self, self.client === client else { return }
                        retry = nil
                        if foreground { settle() }
                    }
                    return
                }
                paused = false
                wakeWaiting()
                if foreground {
                    client.wake()
                    _ = schedulePresence(active: true)
                }
            }
        }
    }

    private func park(_ client: EngineClient) async {
        let away = schedulePresence(active: false)
        let allowed = min(max(UIApplication.shared.backgroundTimeRemaining - 6, 0), 25)
        let deadline = ContinuousClock.now + .seconds(allowed)
        await outgoing.drain(until: deadline) { !foreground && ending == nil }
        if !foreground && ending == nil {
            await first(of: away, within: max(.zero, min(.seconds(3), ContinuousClock.now.duration(to: deadline))))
        }
        guard !foreground && ending == nil else {
            away.cancel()
            if foreground && ending == nil { _ = schedulePresence(active: true) }
            return
        }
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

    // MARK: Presence

    /// You're using the app (online) or it's gone to the background (away); offline when you've
    /// chosen not to share it.
    private func schedulePresence(active: Bool) -> Task<Void, Never> {
        let previous = presenceWrite
        previous?.cancel()
        let next = Task { [weak self, weak client] in
            await previous?.value
            guard let self, let client, self.client === client, !Task.isCancelled,
                  let privacy = settings?.privacy, foreground == active else { return }
            let state = !privacy.presence ? "offline" : active ? "online" : "unavailable"
            _ = try? await client.call("setPresence", state)
        }
        presenceWrite = next
        return next
    }

    func setPrivacy(receipts: Bool? = nil, typing: Bool? = nil, presence: Bool? = nil) {
        guard let client, settings != nil else { return }
        let next = Wire.Settings.Privacy(readReceipts: receipts ?? sendReceipts, typing: typing ?? sendTyping,
                                         presence: presence ?? sharePresence)
        pendingPrivacy = next
        let previous = savingPrivacy
        let revision = UUID()
        privacyRevision = revision
        savingPrivacy = Task { [weak self] in
            await previous?.value
            guard let self, self.client === client, !Task.isCancelled else { return }
            let body = ["readReceipts": next.readReceipts, "typing": next.typing, "presence": next.presence]
            do { try await client.call("setAccountData", ["type": Self.privacyType, "content": body]) }
            catch {
                guard self.client === client, !Task.isCancelled else { return }
                Toasts.shared.error(error)
            }
            if self.client === client, privacyRevision == revision {
                pendingPrivacy = nil
                savingPrivacy = nil
            }
        }
    }

    /// Unlock encrypted history with the recovery key.
    func recover(key: String) async throws {
        try await client?.call("recover", key.trimmingCharacters(in: .whitespacesAndNewlines))
    }
}

private final class AnchorProvider: NSObject, ASWebAuthenticationPresentationContextProviding {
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
