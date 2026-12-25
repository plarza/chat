import SwiftUI

/// Which chat to send a message on to, latest first. The engine sends it as any other: encrypted
/// where the chat is, kept and retried until it's there.
struct ForwardPicker: View {
    let from: String
    let event: TEvent
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""
    @State private var sent: Set<String> = []

    var body: some View {
        let q = query.trimmingCharacters(in: .whitespaces)
        let list = rooms.rooms(in: nil).filter { !$0.isInvite && (q.isEmpty || $0.name.localizedCaseInsensitiveContains(q)) }
        NavigationStack {
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(list) { room in
                        Button { forward(to: room) } label: {
                            HStack(spacing: 12) {
                                Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 40)
                                Text(room.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                                Spacer(minLength: 8)
                                Text(sent.contains(room.id) ? "Sent" : "Send").font(.ui(size: 14, weight: .semibold))
                                    .foregroundStyle(sent.contains(room.id) ? theme.muted : theme.accentFg)
                                    .padding(.horizontal, 14).frame(height: 32)
                                    .background(sent.contains(room.id) ? theme.sunken : theme.accent, in: .capsule)
                            }
                            .padding(.horizontal, Spacing.margin - ChatsView.rowInset).frame(minHeight: 56).contentShape(.rect)
                        }
                        .buttonStyle(RowStyle())
                        .disabled(sent.contains(room.id))
                    }
                    if list.isEmpty { EmptyState(icon: "search", title: q.isEmpty ? "No chats yet" : "No results", detail: q.isEmpty ? nil : "No chats match “\(q)”.") }
                }
                .padding(.horizontal, ChatsView.rowInset).padding(.bottom, 24)
            }
            .background(theme.main)
            .searchable(text: $query)
            .navigationTitle("Forward to")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .confirmationAction) { Button(sent.isEmpty ? "Cancel" : "Done") { dismiss() } } }
        }
        .toasts()
        .tint(theme.fg)
        .presentationDragIndicator(.visible)
    }

    private func forward(to room: RoomSummary) {
        guard let id = event.eventId, let client = model.session.client, sent.insert(room.id).inserted else { return }
        Haptics.tap()
        Task {
            do { try await client.call("forward", ["roomId": from, "eventId": id, "to": room.id]) } catch {
                sent.remove(room.id)
                Toasts.shared.error(error)
            }
        }
    }
}
