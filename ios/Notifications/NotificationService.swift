import Foundation
import MatrixRustSDK
import UserNotifications

/// Fills in a notification before it shows: the push carries only the room and event (Chat's push
/// gateway never sees a message), so this opens the app's store, fetches the event and decrypts it.
/// Until then, or if it can't, the push's own "New message" shows.
final class NotificationService: UNNotificationServiceExtension, @unchecked Sendable {
    private let lock = NSLock()
    private var pending: (handler: (UNNotificationContent) -> Void, content: UNMutableNotificationContent)?
    private var task: Task<Void, Never>?

    override func didReceive(_ request: UNNotificationRequest, withContentHandler contentHandler: @escaping (UNNotificationContent) -> Void) {
        let content = (request.content.mutableCopy() as? UNMutableNotificationContent) ?? UNMutableNotificationContent()
        lock.withLock { pending = (contentHandler, content) }
        guard let roomId = content.userInfo["room_id"] as? String, let eventId = content.userInfo["event_id"] as? String else { return finish() }
        let task = Task { [weak self] in
            let text = await Self.text(roomId: roomId, eventId: eventId)
            self?.finish(with: text)
        }
        lock.withLock { self.task = task }
    }

    /// Out of time: what's there now shows.
    override func serviceExtensionTimeWillExpire() {
        lock.withLock { task }?.cancel()
        finish()
    }

    private func finish(with text: Text? = nil) {
        guard let (handler, content) = lock.withLock({ () -> ((UNNotificationContent) -> Void, UNMutableNotificationContent)? in
            defer { pending = nil }
            return pending
        }) else { return }
        if let text {
            content.title = text.title
            content.body = text.body
            if text.quiet { content.sound = nil }
        }
        handler(content)
    }

    /// What the notification says.
    struct Text: Sendable {
        var title: String
        var body: String
        var quiet = false
    }

    private static func text(roomId: String, eventId: String) async -> Text? {
        guard let stored = Keychain.load("session", as: StoredSession.self) else { return nil }
        let (data, cache) = Store.paths(stored.store)
        do {
            // An extension has little memory: a small store cache, and only this room loaded.
            let client = try await ClientBuilder()
                .sqliteStore(config: SqliteStoreBuilder(dataPath: data, cachePath: cache)
                    .passphrase(passphrase: stored.passphrase)
                    .systemIsMemoryConstrained())
                .systemIsMemoryConstrained()
                .setSessionDelegate(sessionDelegate: SessionStore(stored))
                // The app may be open on the same store: they take turns.
                .crossProcessLockConfig(crossProcessLockConfig: .multiProcess(holderName: "notifications"))
                .homeserverUrl(url: stored.homeserverUrl)
                .build()
            let text: Text?
            do { text = try await Self.text(client, stored, roomId: roomId, eventId: eventId) } catch { text = nil }
            // iOS suspends the extension once it answers, and kills it if it still holds the store's locks.
            try? await client.pause()
            return text
        } catch {
            // The placeholder stays.
            return nil
        }
    }

    private static func text(_ client: Client, _ stored: StoredSession, roomId: String, eventId: String) async throws -> Text? {
        try await client.restoreSessionWith(session: stored.sdk, roomLoadSettings: .one(roomId: roomId))
        let notifications = try await client.notificationClient(processSetup: .multipleProcesses)
        guard case .event(let item) = try await notifications.getNotification(roomId: roomId, eventId: eventId) else { return nil }
        return describe(item)
    }

    /// A conversation with one person: their name, then the message. A group: its name, then who said it.
    private static func describe(_ item: NotificationItem) -> Text {
        let sender = item.senderInfo.displayName
        let room = item.roomInfo.displayName
        let direct = item.roomInfo.isDm || item.roomInfo.isDirect
        let quiet = item.isNoisy == false
        switch item.event {
        case .invite(let senderId):
            let who = sender ?? senderId
            return Text(title: room, body: item.roomInfo.isSpace ? "\(who) invited you to this space" : "\(who) invited you", quiet: quiet)
        case .timeline(let event):
            let text = text(of: event)
            if direct || sender == nil { return Text(title: direct ? (sender ?? room) : room, body: text, quiet: quiet) }
            return Text(title: room, body: "\(sender!): \(text)", quiet: quiet)
        }
    }

    private static func text(of event: TimelineEvent) -> String {
        guard case .messageLike(let content)? = try? event.content() else { return "New message" }
        switch content {
        case .roomMessage(let type, _):
            switch type {
            case .text(let c): return c.body
            case .emote(let c): return "* \(c.body)"
            case .notice(let c): return c.body
            case .image(let c): return c.caption ?? "Photo"
            case .video(let c): return c.caption ?? "Video"
            case .audio(let c): return c.caption ?? (c.voice != nil ? "Voice message" : "Audio")
            case .file(let c): return c.caption ?? c.filename
            case .location: return "Location"
            case .gallery: return "Photos"
            case .other(_, let body): return body
            }
        case .poll(let question): return question
        case .sticker: return "Sticker"
        case .callInvite, .rtcNotification: return "Calling you"
        case .roomEncrypted: return "Encrypted message"
        default: return "New message"
        }
    }
}
