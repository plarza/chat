import SwiftUI
import UIKit

/// How the app behaves on this phone: gestures, haptics and link previews. Kept on the device,
/// as the web app keeps its own per browser.
@Observable
final class Prefs {
    /// Which way you drag a message to reply to it.
    nonisolated enum ReplyDirection: String, CaseIterable { case left, right }

    var swipeToReply: Bool { didSet { save("swipeToReply", swipeToReply) } }
    var replyDirection: ReplyDirection { didSet { save("replyDirection", replyDirection.rawValue) } }
    var doubleTapToReact: Bool { didSet { save("doubleTapToReact", doubleTapToReact) } }
    var quickReaction: String { didSet { save("quickReaction", quickReaction) } }
    /// Swipe right from anywhere in a chat to go back, not just from the screen's edge.
    var swipeBackAnywhere: Bool { didSet { save("swipeBackAnywhere", swipeBackAnywhere) } }
    var haptics: Bool { didSet { save("haptics", haptics) } }
    /// “Message deleted” where a deleted message was.
    var showDeleted: Bool { didSet { save("showDeleted", showDeleted) } }
    /// Lines about the chat itself: who joined or left, name, topic and picture changes.
    var showUpdates: Bool { didSet { save("showUpdates", showUpdates) } }
    /// Previews ask the homeserver to fetch the link.
    var linkPreviews: Bool { didSet { save("linkPreviews", linkPreviews) } }
    /// Off by default: the server would see links from encrypted conversations.
    var linkPreviewsEncrypted: Bool { didSet { save("linkPreviewsEncrypted", linkPreviewsEncrypted) } }

    /// The reactions offered first, here and in a message's menu; any other comes from the picker.
    static let reactions = ["❤️", "👍", "🔥", "💯", "😂"]

    @ObservationIgnored private let defaults = UserDefaults.standard

    init() {
        let d = UserDefaults.standard
        d.register(defaults: ["swipeToReply": true, "doubleTapToReact": true, "swipeBackAnywhere": true, "haptics": true, "linkPreviews": true, "showDeleted": true, "showUpdates": true])
        swipeToReply = d.bool(forKey: "swipeToReply")
        replyDirection = ReplyDirection(rawValue: d.string(forKey: "replyDirection") ?? "") ?? .left
        doubleTapToReact = d.bool(forKey: "doubleTapToReact")
        quickReaction = d.string(forKey: "quickReaction") ?? "❤️"
        swipeBackAnywhere = d.bool(forKey: "swipeBackAnywhere")
        haptics = d.bool(forKey: "haptics")
        showDeleted = d.bool(forKey: "showDeleted")
        showUpdates = d.bool(forKey: "showUpdates")
        linkPreviews = d.bool(forKey: "linkPreviews")
        linkPreviewsEncrypted = d.bool(forKey: "linkPreviewsEncrypted")
        Haptics.on = haptics
    }

    private func save(_ key: String, _ value: Any) {
        defaults.set(value, forKey: key)
        if key == "haptics" { Haptics.on = haptics }
    }

    /// A swipe right goes back from anywhere only when replying isn't a swipe right too.
    var backFromAnywhere: Bool { swipeBackAnywhere && !(swipeToReply && replyDirection == .right) }
}

/// Taps you can feel, unless they're turned off.
enum Haptics {
    nonisolated(unsafe) static var on = true
    private static let light = UIImpactFeedbackGenerator(style: .light)
    private static let rigid = UIImpactFeedbackGenerator(style: .rigid)
    private static let select = UISelectionFeedbackGenerator()
    private static let note = UINotificationFeedbackGenerator()

    static func tap() { if on { light.impactOccurred() } }
    static func snap() { if on { rigid.impactOccurred(intensity: 0.8) } }
    static func selection() { if on { select.selectionChanged() } }
    static func success() { if on { note.notificationOccurred(.success) } }
    static func error() { if on { note.notificationOccurred(.error) } }
}
