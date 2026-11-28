import UIKit
import UserNotifications
import WebKit

/// What the page asks of the app, through `window.native.post({ kind, ... })`. Each message can
/// answer: `post` returns a promise.
final class Bridge: NSObject, WKScriptMessageHandlerWithReply {
    weak var controller: WebController?

    private let light = UIImpactFeedbackGenerator(style: .light)
    private let medium = UIImpactFeedbackGenerator(style: .medium)
    private let rigid = UIImpactFeedbackGenerator(style: .rigid)
    private let selection = UISelectionFeedbackGenerator()
    private let notice = UINotificationFeedbackGenerator()

    func userContentController(_ content: WKUserContentController, didReceive message: WKScriptMessage) async -> (Any?, String?) {
        guard let body = message.body as? [String: Any], let kind = body["kind"] as? String else { return (nil, "bad message") }
        switch kind {
        case "ready":
            controller?.reveal()
        case "haptic":
            haptic(body["style"] as? String ?? "light")
        case "theme":
            theme(scheme: body["scheme"] as? String, background: body["background"] as? String)
        case "open":
            if let s = body["url"] as? String, let url = URL(string: s) { controller?.openExternally(url) }
        case "share":
            var items: [Any] = []
            if let s = body["url"] as? String, let url = URL(string: s) { items.append(url) }
            if let text = body["text"] as? String { items.append(text) }
            if !items.isEmpty { controller?.share(items) }
        case "authenticate":
            guard let s = body["url"] as? String, let url = URL(string: s), let controller else { return (nil, "bad url") }
            let callback: String? = await withCheckedContinuation { done in controller.authenticate(url) { done.resume(returning: $0) } }
            return (callback, nil)
        case "notify":
            await notify(body)
        case "notifications":
            // Ask once; answers whether notifications may be shown.
            let granted = (try? await UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound, .badge])) ?? false
            return (granted, nil)
        case "badge":
            try? await UNUserNotificationCenter.current().setBadgeCount(body["count"] as? Int ?? 0)
        default:
            return (nil, "unknown message \(kind)")
        }
        return (nil, nil)
    }

    private func haptic(_ style: String) {
        switch style {
        case "selection": selection.selectionChanged()
        case "medium": medium.impactOccurred()
        case "rigid": rigid.impactOccurred()
        case "success": notice.notificationOccurred(.success)
        case "warning": notice.notificationOccurred(.warning)
        case "error": notice.notificationOccurred(.error)
        default: light.impactOccurred()
        }
    }

    /// The page's theme: the window follows it (status bar, keyboard, sheets) and its
    /// background shows under the page while it loads or when it's pulled.
    private func theme(scheme: String?, background: String?) {
        guard let window = controller?.view.window else { return }
        window.overrideUserInterfaceStyle = switch scheme {
        case "dark": .dark
        case "light": .light
        default: .unspecified
        }
        if let background, let color = UIColor(css: background) {
            controller?.view.backgroundColor = color
            controller?.view.subviews.first?.backgroundColor = color
            (controller?.view.subviews.first as? WKWebView)?.underPageBackgroundColor = color
        }
    }

    // MARK: Notifications

    private func notify(_ body: [String: Any]) async {
        let content = UNMutableNotificationContent()
        content.title = body["title"] as? String ?? ""
        content.body = body["body"] as? String ?? ""
        content.sound = .default
        let room = body["roomId"] as? String ?? ""
        content.threadIdentifier = room
        content.userInfo = ["roomId": room]
        let request = UNNotificationRequest(identifier: UUID().uuidString, content: content, trigger: nil)
        try? await UNUserNotificationCenter.current().add(request)
    }
}

extension Bridge: UNUserNotificationCenterDelegate {
    /// In the app the page has already played its sound and the room list shows the message,
    /// so a banner only shows while the app is in the background.
    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, willPresent notification: UNNotification) async -> UNNotificationPresentationOptions {
        []
    }

    nonisolated func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse) async {
        let room = response.notification.request.content.userInfo["roomId"] as? String ?? ""
        await MainActor.run { controller?.send("open-room", ["roomId": room]) }
    }
}

// MARK: - Downloads go to the share sheet (Save Image, Save to Files, AirDrop…)

extension Bridge: WKDownloadDelegate {
    func download(_ download: WKDownload, decideDestinationUsing response: URLResponse, suggestedFilename: String) async -> URL? {
        let dir = FileManager.default.temporaryDirectory.appending(path: UUID().uuidString, directoryHint: .isDirectory)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir.appending(path: suggestedFilename.isEmpty ? "file" : suggestedFilename)
    }

    func downloadDidFinish(_ download: WKDownload) {
        guard let url = download.progress.fileURL else { return }
        controller?.share([url])
    }

    func download(_ download: WKDownload, didFailWithError error: any Error, resumeData: Data?) {
        controller?.send("toast", ["text": "Download failed", "tone": "danger"])
    }
}

extension UIColor {
    /// `#rgb`, `#rrggbb` or `rgb(r g b)` / `rgb(r, g, b)`, as the page reports its background.
    convenience init?(css: String) {
        let s = css.trimmingCharacters(in: .whitespaces)
        if s.hasPrefix("#") {
            var hex = String(s.dropFirst())
            if hex.count == 3 { hex = hex.map { "\($0)\($0)" }.joined() }
            guard hex.count == 6, let v = UInt32(hex, radix: 16) else { return nil }
            self.init(red: CGFloat(v >> 16 & 0xff) / 255, green: CGFloat(v >> 8 & 0xff) / 255, blue: CGFloat(v & 0xff) / 255, alpha: 1)
            return
        }
        let parts = s.drop(while: { $0 != "(" }).dropFirst().prefix(while: { $0 != ")" })
            .split(whereSeparator: { $0 == "," || $0 == " " || $0 == "/" }).compactMap { Double($0) }
        guard parts.count >= 3 else { return nil }
        self.init(red: parts[0] / 255, green: parts[1] / 255, blue: parts[2] / 255, alpha: 1)
    }
}
