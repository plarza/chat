import SwiftUI

/// One chat's messages, searched from the phone's own index: picking one shows it in the chat.
struct RoomSearch: View {
    let roomId: String
    let onPick: (String) -> Void
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var messages: MessageSearch
    @State private var query = ""
    @FocusState private var focused: Bool

    init(roomId: String, onPick: @escaping (String) -> Void) {
        self.roomId = roomId
        self.onPick = onPick
        _messages = State(initialValue: MessageSearch(roomId: roomId))
    }

    private var match: String { query.trimmingCharacters(in: .whitespaces) }

    var body: some View {
        VStack(spacing: 0) {
            field
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(messages.hits) { h in
                        Button { onPick(h.id) } label: { MessageHitRow(hit: h, room: nil, match: match) }
                            .buttonStyle(RowStyle())
                            .onAppear { if h.id == messages.hits.last?.id { messages.more() } }
                    }
                    if !match.isEmpty, messages.hits.isEmpty {
                        if messages.loading { PatientSpinner().padding(.top, 40) }
                        else { EmptyState(icon: "search", title: "No results").padding(.top, 24) }
                    }
                }
                .padding(.horizontal, Spacing.margin - ChatsView.rowInset)
                .padding(.bottom, 24)
            }
            .scrollDismissesKeyboard(.interactively)
        }
        .background(theme.main)
        .presentationDetents([.large])
        .presentationDragIndicator(.visible)
        .onChange(of: query) { _, q in messages.search(q, client: session.client) }
        .onAppear { focused = true }
        .onDisappear { messages.stop() }
    }

    private var field: some View {
        HStack(spacing: 8) {
            Image(icon: "search").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
            TextField("Search messages", text: $query)
                .focused($focused)
                .submitLabel(.search)
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
            if !query.isEmpty {
                Button { query = "" } label: { Image(icon: "circle-x").foregroundStyle(theme.subtle).frame(width: 36, height: 40).contentShape(.rect) }
                    .buttonStyle(.plain).accessibilityLabel("Clear")
            }
        }
        .font(.ui(size: 16))
        .padding(.leading, 14).padding(.trailing, query.isEmpty ? 14 : 4).frame(minHeight: 44)
        .glassEffect(.regular.interactive(), in: .capsule)
        .padding(.horizontal, Spacing.margin).padding(.top, Spacing.sheetTop).padding(.bottom, 8)
    }
}
