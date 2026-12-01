import Intents
import SwiftUI

/// The chats iOS suggests in the share sheet. Each message you send tells it which chat it went to
/// (never what it said); iOS picks the ones to show, and it stays on this phone.
enum Suggestions {
    static func sent(to room: RoomSummary) {
        Task {
            let intent = INSendMessageIntent(recipients: nil, outgoingMessageType: .outgoingMessageText, content: nil,
                                             speakableGroupName: INSpeakableString(spokenPhrase: room.name),
                                             conversationIdentifier: room.id, serviceName: nil, sender: nil, attachments: nil)
            intent.setImage(INImage(imageData: await picture(room)), forParameterNamed: \.speakableGroupName)
            let interaction = INInteraction(intent: intent, response: nil)
            interaction.direction = .outgoing
            interaction.groupIdentifier = room.id
            try? await interaction.donate()
        }
    }

    static func forget(_ room: String) { INInteraction.delete(with: room) { _ in } }
    static func forgetAll() { INInteraction.deleteAll { _ in } }

    /// Its picture, or its initial on its colour, as the app shows it.
    private static func picture(_ room: RoomSummary) async -> Data {
        let image: UIImage? = if let url = room.avatarURL { await Media.shared.image(mxc: url, size: 64) } else { nil }
        if let data = image?.pngData() { return data }
        let size = CGSize(width: 192, height: 192)
        return UIGraphicsImageRenderer(size: size).pngData { ctx in
            UIColor(Avatar.tint(room.dmUserId ?? room.id)).setFill()
            ctx.fill(CGRect(origin: .zero, size: size))
            let text = NSAttributedString(string: Avatar.initial(room.name), attributes: [
                .font: UIFont.systemFont(ofSize: 84, weight: .semibold), .foregroundColor: UIColor.white])
            let t = text.size()
            text.draw(at: CGPoint(x: (size.width - t.width) / 2, y: (size.height - t.height) / 2))
        }
    }
}
