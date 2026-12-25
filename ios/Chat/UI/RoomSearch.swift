import SwiftUI

/// One chat's messages, searched from the phone's own index: picking one shows it in the chat.
struct RoomSearch: View {
    let roomId: String
    let onPick: (String) -> Void
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var messages = MessageSearch()
    @State private var query = ""
    @FocusState private var focused: Bool

    var body: some View {
        let search = MessageSearch.Query(term: query.trimmingCharacters(in: .whitespacesAndNewlines), roomIds: [roomId])
        VStack(spacing: 0) {
            field
            ScrollView {
                LazyVStack(spacing: 0) {
                    ForEach(messages.hits) { h in
                        Button { onPick(h.id) } label: { MessageHitRow(hit: h, room: nil, match: search.term) }
                            .buttonStyle(RowStyle())
                    }
                    MessageSearchFooter(messages: messages, query: search)
                    if !search.term.isEmpty, messages.hits.isEmpty, messages.state == .done {
                        EmptyState(icon: "search", title: "No results").padding(.top, 24)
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
        .onChange(of: search) { _, q in messages.search(q, client: session.client) }
        .onAppear { focused = true }
    }

    private var field: some View {
        HStack(spacing: 8) {
            Image(icon: "search").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
            TextField("Search messages", text: $query, prompt: Text("Search messages").foregroundStyle(theme.subtle))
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

/// Only fetch the next page when the end of the list is visible.
struct MessageSearchFooter: View {
    let messages: MessageSearch
    let query: MessageSearch.Query
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme

    var body: some View {
        switch messages.state {
        case .loading, .more:
            Group {
                if messages.arriving, messages.hits.isEmpty {
                    Text("Older messages are still arriving").font(.ui(size: 13)).foregroundStyle(theme.subtle).padding(.vertical, 20)
                } else { Color.clear.frame(height: 1) }
            }
                .task(id: messages.state == .more ? messages.hits.count : -1) {
                    if messages.state == .more { messages.fetch(query, client: session.client) }
                }
        case .failed:
            Button("Search failed. Try again") { messages.fetch(query, client: session.client) }
                .buttonStyle(PillButton())
        case .done:
            EmptyView()
        }
    }
}
