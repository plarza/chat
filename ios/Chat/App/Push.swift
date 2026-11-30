import MatrixRustSDK
import UIKit
import UserNotifications

/// Notifications while the app isn't open: Apple hands this phone's token over, and the homeserver
/// gets a pusher for it that goes through Chat's push gateway. The pusher asks for event ids only;
/// the notification extension fetches and decrypts the message itself (ios/Notifications).
final class Push {
    static let shared = Push()

    /// Chat's push gateway (aza/chat's push/gateway.ts), whichever homeserver you're on.
    private static let gateway = "https://matrix.aza.network/_matrix/push/v1/notify"
    /// Xcode's builds get their tokens from Apple's sandbox; TestFlight and App Store builds from production.
    #if DEBUG
    private static let appId = "network.aza.chat.ios.dev"
    #else
    private static let appId = "network.aza.chat.ios"
    #endif

    private var client: Client?
    private var token: String?
    /// Opens a chat: a tapped notification's.
    var open: (String) -> Void = { _ in }
    /// The chat on screen, whose notifications don't show while you're reading it.
    var onScreen: () -> String? = { nil }

    /// Signed in: ask to notify (once; iOS remembers the answer), then register with Apple.
    func start(_ client: Client) {
        self.client = client
        Task {
            let center = UNUserNotificationCenter.current()
            let granted = (try? await center.requestAuthorization(options: [.alert, .badge, .sound])) ?? false
            if granted { UIApplication.shared.registerForRemoteNotifications() }
        }
    }

    func stop() { client = nil }

    func registered(_ deviceToken: Data) {
        token = deviceToken.map { String(format: "%02x", $0) }.joined()
        Task { await setPusher() }
    }

    /// Set again on every launch: the homeserver keeps one per token, and a token can change.
    private func setPusher() async {
        guard let client, let token else { return }
        do {
            try await client.setPusher(
                identifiers: PusherIdentifiers(pushkey: token, appId: Self.appId),
                kind: .http(data: HttpPusherData(url: Self.gateway, format: .eventIdOnly, defaultPayload: nil)),
                appDisplayName: "Chat",
                deviceDisplayName: UIDevice.current.name,
                profileTag: nil,
                lang: Locale.preferredLanguages.first ?? "en",
                append: false)
        } catch {
            Toasts.shared.error(error)
        }
    }
}

/// Apple's callbacks: the token, and notifications tapped or arriving while the app is open.
final class AppDelegate: NSObject, UIApplicationDelegate, UNUserNotificationCenterDelegate {
    func application(_ application: UIApplication, didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        UNUserNotificationCenter.current().delegate = self
        return true
    }

    func application(_ application: UIApplication, didRegisterForRemoteNotificationsWithDeviceToken deviceToken: Data) {
        Push.shared.registered(deviceToken)
    }

    func application(_ application: UIApplication, didFailToRegisterForRemoteNotificationsWithError error: Error) {}

    /// Open: shown, unless it's from the chat on screen.
    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, willPresent notification: UNNotification) async -> UNNotificationPresentationOptions {
        let room = notification.request.content.userInfo["room_id"] as? String
        let reading = await MainActor.run { Push.shared.onScreen() }
        return room != nil && room == reading ? [] : [.banner, .list, .sound]
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse) async {
        guard let room = response.notification.request.content.userInfo["room_id"] as? String else { return }
        await MainActor.run { Push.shared.open(room) }
    }
}
