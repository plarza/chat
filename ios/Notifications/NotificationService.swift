import Foundation
import UserNotifications

/// Fills in a notification before it shows: the push carries only the room and event (Chat's push
/// gateway never sees a message), so this opens the app's store with the engine, fetches the
/// event and decrypts it. Until then, or if it can't, the push's own "New message" shows.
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
        }
        handler(content)
    }

    /// What the notification says.
    struct Text: Sendable {
        var title: String
        var body: String
    }

    private static func text(roomId: String, eventId: String) async -> Text? {
        guard let account = Account.load() else { return nil }
        let client: EngineClient
        do { client = try await EngineClient.open(account, sync: false, topics: Topics()) } catch { return nil }
        // The keys sent since sync last ran, unless the app is open and syncing them itself.
        let found = try? await client.call("notification", ["roomId": roomId, "eventId": eventId, "catchUp": !Foreground.isApp]) as? [String: Any]
        // iOS suspends the extension once it answers, and kills it if it still holds the store.
        await client.pause()
        return found.map(describe)
    }

    /// A conversation with one person: their name, then the message. A group: its name, then who said it.
    private static func describe(_ n: [String: Any]) -> Text {
        let sender = n["senderName"] as? String ?? (n["senderId"] as? String).map { String($0.dropFirst().prefix { $0 != ":" }) }
        let room = n["roomName"] as? String ?? "Chat"
        let direct = n["isDm"] as? Bool ?? false
        let decrypted = n["decrypted"] as? Bool ?? true
        let text = !decrypted ? "Encrypted message" : (n["text"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "New message"
        if direct || sender == nil { return Text(title: direct ? (sender ?? room) : room, body: text) }
        return Text(title: room, body: "\(sender!): \(text)")
    }
}
