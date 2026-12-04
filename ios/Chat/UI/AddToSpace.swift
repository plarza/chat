import SwiftUI

/// A chat you're in, to put in a space: out of the space it was in, if any.
struct AddToSpace: View {
    let spaceId: String
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""

    var body: some View {
        let q = query.trimmingCharacters(in: .whitespaces)
        let space = rooms.spaces.first { $0.id == spaceId }
        let here = Set(space?.descendants ?? [])
        let list = rooms.rooms(in: nil).filter { !$0.isInvite && !$0.isSpace && !here.contains($0.id) && (q.isEmpty || $0.name.localizedCaseInsensitiveContains(q)) }
        NavigationStack {
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(list) { room in
                        let from = rooms.topSpaces.first { $0.descendants.contains(room.id) }?.name
                        Button {
                            rooms.moveToSpace(room.id, spaceId)
                            Haptics.success()
                            dismiss()
                        } label: {
                            HStack(spacing: 12) {
                                Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 40)
                                Text(room.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                                Spacer(minLength: 8)
                                if let from { Text(from).font(.ui(size: 13)).foregroundStyle(theme.subtle).lineLimit(1) }
                            }
                            .padding(.horizontal, Spacing.margin - ChatsView.rowInset).frame(minHeight: 56).contentShape(.rect)
                        }
                        .buttonStyle(RowStyle())
                    }
                    if list.isEmpty {
                        EmptyState(icon: "search", title: q.isEmpty ? "No chats yet" : "No results")
                    }
                }
                .padding(.horizontal, ChatsView.rowInset).padding(.bottom, 24)
            }
            .background(theme.main)
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always))
            .navigationTitle("Add to \(space?.name ?? "space")")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(role: .close) { dismiss() } } }
        }
        .presentationDragIndicator(.visible)
    }
}
