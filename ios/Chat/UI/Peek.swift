import SwiftUI

/// A chat's last messages, shown while its row is held: the conversation itself, without telling
/// anyone it was looked at. Tap it to go in.
struct Peek: View {
    let room: RoomSummary
    let client: EngineClient
    @Environment(\.theme) private var theme
    @State private var timeline: TimelineModel?
    @State private var buffer = ChatDraft(key: "peek", saved: nil) { _ in }
    @Namespace private var media

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 10) {
                Avatar(url: room.avatarURL, name: room.name, id: room.id, size: 32)
                Text(room.name).font(.ui(size: 16.5, weight: .semibold)).foregroundStyle(theme.fg).lineLimit(1)
                Spacer(minLength: 0)
            }
            .padding(.horizontal, Spacing.margin).padding(.vertical, 12)
            if let timeline {
                MessageList(timeline: timeline, room: room, inThread: false, root: nil, readable: false, media: media, jump: .constant(nil), buffer: buffer,
                            onFar: { _ in }, onPresent: nil, onView: { _ in })
            } else {
                Color.clear
            }
        }
        // Short enough for the whole menu under it.
        .frame(width: 370, height: 300)
        .background(theme.main)
        .task {
            let t = TimelineModel(roomId: room.id, client: client)
            timeline = t
            await t.open()
        }
        .onDisappear { timeline?.close() }
    }
}
