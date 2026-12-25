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

    private var client: EngineClient?
    private var token: String?
    /// Opens a chat: a tapped notification's.
    var open: (String) -> Void = { _ in }
    /// The chat on screen, whose notifications don't show while you're reading it.
    var onScreen: () -> String? = { nil }

    /// Signed in: ask to notify (once; iOS remembers the answer), then register with Apple.
    func start(_ client: EngineClient) {
        self.client = client
        #if DEBUG || CHAT_PROOF
        // Nothing over the screen while it's looked at.
        if UserDefaults.standard.string(forKey: "proof") != nil { return }
        #endif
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
        let body: [String: Any] = [
            "pushkey": token, "kind": "http", "app_id": Self.appId, "app_display_name": "Chat",
            "device_display_name": UIDevice.current.name, "lang": Locale.preferredLanguages.first ?? "en",
            "data": ["url": Self.gateway, "format": "event_id_only"], "append": false,
        ]
        do {
            try await client.api("POST", "/_matrix/client/v3/pushers/set", body)
        } catch {
            Toasts.shared.error(error)
        }
    }
}

/// Apple's callbacks: the token, and notifications tapped or arriving while the app is open.
final class AppDelegate: NSObject, UIApplicationDelegate, UNUserNotificationCenterDelegate {
    func application(_ application: UIApplication, didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        UNUserNotificationCenter.current().delegate = self
        // An alternate icon the app no longer has (the old @) goes back to the main one.
        if let name = application.alternateIconName, !AppIconPicker.choices.contains(where: { $0.id == name }) {
            application.setAlternateIconName(nil)
        }
        return true
    }

    func application(_ application: UIApplication, didRegisterForRemoteNotificationsWithDeviceToken deviceToken: Data) {
        Push.shared.registered(deviceToken)
    }

    func application(_ application: UIApplication, didFailToRegisterForRemoteNotificationsWithError error: Error) {}

    // Completion handlers, not async: an async one is answered off the main thread, where UIKit
    // asserts as it updates the app's snapshot, so a tapped notification crashed the app.

    /// Open: shown, unless it's from the chat on screen.
    func userNotificationCenter(_ center: UNUserNotificationCenter, willPresent notification: UNNotification,
                                withCompletionHandler done: @escaping (UNNotificationPresentationOptions) -> Void) {
        let room = notification.request.content.userInfo["room_id"] as? String
        done(room != nil && room == Push.shared.onScreen() ? [] : [.banner, .list, .sound])
    }

    func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse,
                                withCompletionHandler done: @escaping () -> Void) {
        if let room = response.notification.request.content.userInfo["room_id"] as? String { Push.shared.open(room) }
        done()
    }
}
