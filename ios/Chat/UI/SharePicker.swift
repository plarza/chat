import SwiftUI

/// Which chat to put what was shared in, when the share sheet didn't say.
struct SharePicker: View {
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""

    var body: some View {
        let q = query.trimmingCharacters(in: .whitespaces)
        let list = rooms.rooms(in: nil).filter { !$0.isInvite && !$0.isSpace && (q.isEmpty || $0.name.localizedCaseInsensitiveContains(q)) }
        NavigationStack {
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(list) { room in
                        Button { model.deliverShared(to: room.id) } label: {
                            HStack(spacing: 12) {
                                Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 40)
                                Text(room.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                                Spacer(minLength: 0)
                            }
                            .padding(.horizontal, Spacing.margin - ChatsView.rowInset).frame(minHeight: 56).contentShape(.rect)
                        }
                        .buttonStyle(RowStyle())
                    }
                    if list.isEmpty {
                        if rooms.loaded { EmptyState(icon: "search", title: q.isEmpty ? "No chats yet" : "No results", detail: q.isEmpty ? nil : "No chats match “\(q)”.") }
                        else { ProgressView().padding(.top, 60) }
                    }
                }
                .padding(.horizontal, ChatsView.rowInset).padding(.bottom, 24)
            }
            .background(theme.main)
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always))
            .navigationTitle("Send to")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(role: .close) { dismiss() } } }
        }
        .presentationDragIndicator(.visible)
    }
}
