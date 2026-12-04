import SwiftUI

/// The chat list: spaces across the top, search, then every chat (or a space's), latest first.
struct ChatsView: View {
    /// How far the list sits in from the screen: rows pad the rest of the margin, so their pressed
    /// pill reaches past what's on them.
    static let rowInset: CGFloat = 8
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var query = ""
    @FocusState private var searching: Bool
    @State private var leaving: RoomSummary?
    /// Messages that match what's typed, across every chat (or the space's).
    @State private var messages = MessageSearch()

    private var list: [RoomSummary] {
        let base = rooms.rooms(in: model.place).filter { !$0.isInvite }
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        return q.isEmpty ? base : base.filter { $0.name.lowercased().contains(q) }
    }

    var body: some View {
        let list = list
        ScrollView {
            LazyVStack(spacing: 2, pinnedViews: []) {
                // In a space: which one, and the way back to every chat.
                if let place = model.place, let space = rooms.spaces.first(where: { $0.id == place }) {
                    HStack(alignment: .firstTextBaseline) {
                        Text(space.name).font(.ui(size: 20, weight: .bold)).tracking(-0.3).lineLimit(1)
                            .accessibilityAddTraits(.isHeader)
                        Spacer(minLength: 8)
                        Button { model.place = nil; Haptics.selection() } label: {
                            Text("All chats").font(.ui(size: 14, weight: .semibold)).foregroundStyle(theme.muted)
                                .frame(minHeight: 44).contentShape(.rect)
                        }
                        .buttonStyle(.plain)
                    }
                    // In line with the rows: pictures on the left, times on the right.
                    .padding(.horizontal, Spacing.margin - Self.rowInset)
                    .transition(.opacity)
                }
                if query.isEmpty, model.place == nil, !rooms.invites.isEmpty {
                    label("Invites")
                    ForEach(rooms.invites) { r in InviteRow(room: r) }
                }
                // As on the web: pinned chats first, low priority last, named when there's more than one part.
                let parts = sections(list)
                ForEach(parts, id: \.id) { part in
                    if let name = part.name { label(name) }
                    ForEach(part.rooms) { r in row(r) }
                }
                // Then the messages that say it, in the chats searched.
                let hits = messageHits
                if !hits.isEmpty {
                    label("Messages")
                    ForEach(hits) { h in hitRow(h) }
                }
                if list.isEmpty, hits.isEmpty, !query.isEmpty, messages.loading {
                    ProgressView().padding(.top, 60)
                } else if list.isEmpty, hits.isEmpty {
                    if !rooms.loaded {
                        ProgressView().padding(.top, 100)
                    } else if !query.isEmpty, let place = model.place {
                        // Nothing in this space: the same search across every chat is one tap away.
                        let name = rooms.spaces.first { $0.id == place }?.name ?? "this space"
                        EmptyState(icon: "search", title: "No results") {
                            Button("Search every chat") { model.place = nil; Haptics.selection() }.buttonStyle(PillButton())
                        }
                    } else if !query.isEmpty {
                        EmptyState(icon: "search", title: "No results")
                    } else if let place = model.place {
                        EmptyState(icon: "layers-2", title: "Nothing here yet") {
                            if rooms.editable.contains(place) {
                                Button("Add existing room") { model.addingTo = place }.buttonStyle(PillButton())
                            }
                            Button("Show every chat") { model.place = nil }.buttonStyle(PillButton())
                        }
                    } else if rooms.invites.isEmpty {
                        EmptyState(icon: "messages-square", title: "No chats yet")
                    }
                }
            }
            .padding(.horizontal, Self.rowInset)
            .padding(.bottom, 90)
            // A chat with something new glides to the top rather than jumping there.
            .animation(.snappy(duration: 0.3), value: list.map(\.id))
        }
        .scrollDismissesKeyboard(.immediately)
        .onChange(of: query) { _, q in messages.search(q, client: session.client) }
        .safeAreaBar(edge: .top, spacing: 0) { header }
        .overlay(alignment: .bottom) { verifyPrompt }
        .background(theme.main)
        .toolbar(.hidden, for: .navigationBar)
        .animation(.snappy(duration: 0.25), value: model.place)
        .confirmationDialog("Leave \(leaving?.name ?? "this chat")?", isPresented: Binding(get: { leaving != nil }, set: { if !$0 { leaving = nil } }), titleVisibility: .visible) {
            Button("Leave", role: .destructive) {
                if let r = leaving { Task { do { try await rooms.leave(r.id); Haptics.success() } catch { Toasts.shared.error(error) } } }
                leaving = nil
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text(leaving?.isDM == true ? "You won’t see new messages in this conversation." : "You’ll need an invite or the address to join again.")
        }
    }

    private struct Part { let id: String; let name: String?; let rooms: [RoomSummary] }

    private func sections(_ list: [RoomSummary]) -> [Part] {
        guard query.isEmpty else { return [Part(id: "all", name: nil, rooms: list)] }
        let pinned = list.filter(\.isFavourite)
        let low = list.filter { $0.isLowPriority && !$0.isFavourite }
        let rest = list.filter { !$0.isFavourite && !$0.isLowPriority }
        let invites = model.place == nil && !rooms.invites.isEmpty
        return [
            Part(id: "pinned", name: "Pinned", rooms: pinned),
            Part(id: "recent", name: !pinned.isEmpty ? "Recent" : invites ? "Chats" : nil, rooms: rest),
            Part(id: "low", name: "Low priority", rooms: low),
        ].filter { !$0.rooms.isEmpty }
    }

    @ViewBuilder private func row(_ r: RoomSummary) -> some View {
        Button { if !SwipeActions.justSwiped { model.open(r.id) } } label: { RoomRow(room: r, draft: model.drafts[r.id], match: query.trimmingCharacters(in: .whitespaces)) }
            .onAppear { rooms.onScreen(r.id) }
            .buttonStyle(RowStyle())
            .contentShape(.contextMenuPreview, .capsule)
            .contextMenu { RoomMenu(room: r) { leaving = r }.tint(theme.fg) }
            .modifier(SwipeActions(
                leading: r.isUnread
                    ? .init(icon: "mail-open", label: "Mark as read", tint: theme.accent) { rooms.markRead(r.id) }
                    : .init(icon: "mail", label: "Mark as unread", tint: theme.accent) { rooms.markUnread(r.id) },
                trailing: r.mode == .mute
                    ? .init(icon: "bell", label: "Unmute", tint: theme.muted) { rooms.setMode(r.id, nil, client: session.client) }
                    : .init(icon: "bell-off", label: "Mute", tint: theme.muted) { rooms.setMode(r.id, .mute, client: session.client) }))
    }

    /// The message search's matches, in this space's chats when one's chosen.
    private var messageHits: [MessageSearch.Hit] {
        guard !query.trimmingCharacters(in: .whitespaces).isEmpty else { return [] }
        guard let place = model.place else { return messages.hits }
        let ids = Set(rooms.rooms(in: place).map(\.id))
        return messages.hits.filter { ids.contains($0.roomId) }
    }

    private func hitRow(_ h: MessageSearch.Hit) -> some View {
        Button { model.open(h.roomId, at: h.id) } label: {
            MessageHitRow(hit: h, room: rooms.summary(h.roomId), match: query.trimmingCharacters(in: .whitespaces))
        }
        .buttonStyle(RowStyle())
        .onAppear { if h.id == messages.hits.last?.id { messages.more() } }
    }

    private func label(_ text: String) -> some View {
        Text(text)
            .font(.ui(size: 13, weight: .semibold))
            .foregroundStyle(theme.subtle)
            .frame(maxWidth: .infinity, alignment: .leading)
            // In line with the pictures below it.
            .padding(.horizontal, Spacing.margin - Self.rowInset)
            .padding(.top, 14)
            .padding(.bottom, 4)
    }

    private var header: some View {
        VStack(spacing: 8) {
            SpaceStrip()
            GlassEffectContainer(spacing: 8) {
            HStack(spacing: 8) {
                searchField
                // While searching, a way out: clears it and puts the keyboard away.
                if searching {
                    Button("Cancel") { query = ""; searching = false }
                        .font(.ui(size: 16))
                        .foregroundStyle(theme.fg)
                        .padding(.horizontal, 16)
                        .frame(minHeight: 44)
                        .contentShape(.capsule)
                        .buttonStyle(.plain)
                        .glassEffect(.regular.interactive(), in: .capsule)
                        // Out of the search field's glass, as a drop leaves another.
                        .transition(.move(edge: .trailing).combined(with: .opacity))
                }
            }
            }
            .padding(.horizontal, Spacing.margin)
            .animation(.snappy(duration: 0.25), value: searching)
        }
        .padding(.top, 6)
        .padding(.bottom, 8)
    }

    private var searchField: some View {
        HStack(spacing: 10) {
            Image(icon: "search").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
            TextField(model.place.flatMap { id in rooms.spaces.first { $0.id == id }?.name }.map { "Search \($0)" } ?? "Search", text: $query)
                .font(.ui(size: 16))
                .focused($searching)
                .submitLabel(.search)
                // Search on the keyboard opens the best match: a name starting with it, else the first.
                .onSubmit {
                    let q = query.trimmingCharacters(in: .whitespaces).lowercased()
                    guard !q.isEmpty, let best = list.first(where: { $0.name.lowercased().hasPrefix(q) }) ?? list.first else { return }
                    model.open(best.id)
                }
            // One way out at a time: while typing, Cancel (beside it) clears it too.
            if !query.isEmpty, !searching {
                Button { query = "" } label: {
                    Image(icon: "circle-x").font(.system(size: 16)).foregroundStyle(theme.subtle)
                        .frame(width: 44, height: 40).contentShape(.rect)
                }
                .buttonStyle(.plain)
                .padding(.trailing, -12)
                .accessibilityLabel("Clear search")
            }
        }
        .padding(.horizontal, 14)
        .frame(minHeight: 44)
        .glassEffect(.regular.interactive(), in: .capsule)
        .contentShape(.capsule)
        .onTapGesture { searching = true }
    }

    @ViewBuilder private var verifyPrompt: some View {
        if session.verified == false {
            Button { model.showRecovery = true } label: {
                Label("Verify this device", icon: "shield-alert")
                    .font(.ui(size: 15, weight: .semibold))
                    .padding(.horizontal, 18)
                    .frame(minHeight: 46)
                    .foregroundStyle(theme.warning)
                    .glassEffect(.regular.interactive(), in: .capsule)
            }
            .buttonStyle(.plain)
            .padding(.bottom, 12)
        }
    }
}

/// Spaces as 40pt rounded squares, as on the web; tapping one shows its chats, tapping it again goes
/// back to all. Drag one to reorder them: the order is saved for every device.
struct SpaceStrip: View {
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme

    var body: some View {
        HStack(spacing: 8) {
            ScrollView(.horizontal) {
                HStack(spacing: 8) {
                    ForEach(rooms.topSpaces) { s in
                        let on = model.place == s.id
                        let badge = rooms.badge(space: s.id)
                        Button {
                            model.place = on ? nil : s.id
                            Haptics.selection()
                        } label: {
                            Avatar(url: s.avatarURL, name: s.name, id: s.id, size: 40, square: true)
                                .padding(3)
                                .overlay(Avatar.squircle(46).stroke(theme.fg, lineWidth: 1.5).scaleEffect(on ? 1 : 0.86).opacity(on ? 1 : 0))
                                .animation(.spring(duration: 0.3, bounce: 0.3), value: on)
                                .overlay(alignment: .bottomTrailing) { SpaceBadge(mentions: badge.mentions, unread: badge.unread) }
                        }
                        .buttonStyle(.plain)
                        .draggable(s.id) { Avatar(url: s.avatarURL, name: s.name, id: s.id, size: 40, square: true) }
                        .dropDestination(for: String.self) { ids, _ in
                            guard let id = ids.first, id != s.id else { return false }
                            let list = rooms.topSpaces.map(\.id)
                            guard let from = list.firstIndex(of: id), let to = list.firstIndex(of: s.id) else { return false }
                            // Dragged right it lands after the one it's dropped on, dragged left before it.
                            withAnimation(.snappy(duration: 0.3)) {
                                rooms.moveSpace(id, before: from < to ? (to + 1 < list.count ? list[to + 1] : nil) : s.id)
                            }
                            Haptics.selection()
                            return true
                        }
                        .contextMenu {
                            Group {
                            Button(on ? "Show every chat" : "Show its chats", icon: on ? "layers" : "layers-2") { model.place = on ? nil : s.id }
                            if rooms.editable.contains(s.id) {
                                Button("Add existing room", icon: "list-plus") { model.addingTo = s.id }
                            }
                            if badge.unread || badge.mentions > 0 {
                                Button("Mark all as read", icon: "mail-open") {
                                    for r in rooms.rooms(in: s.id) where r.isUnread { rooms.markRead(r.id) }
                                    Haptics.success()
                                }
                            }
                            }
                            .tint(theme.fg)
                        }
                        .accessibilityLabel(s.name)
                        .accessibilityValue(badge.mentions > 0 ? "\(badge.mentions) mentions" : badge.unread ? "Unread" : "")
                        .accessibilityAddTraits(on ? .isSelected : [])
                        .accessibilityHint(on ? "Shows every chat" : "Shows this space’s chats")
                    }
                }
                .padding(.horizontal, Spacing.margin - 3)
                .padding(.vertical, 2)
            }
            .scrollIndicators(.hidden)
            Button { model.showSettings = true } label: {
                Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 40, online: false)
                    // Where your connection shows: green, red offline, and while it syncs the dot
                    // itself turns, nothing round your picture.
                    .overlay(alignment: .bottomTrailing) {
                        ZStack {
                            if session.syncing { SyncDot().transition(.opacity) }
                            else { Circle().fill(session.offline ? theme.danger : theme.success).transition(.opacity) }
                        }
                        .frame(width: 11, height: 11)
                        .overlay(Circle().stroke(theme.main, lineWidth: 2))
                        .offset(x: 1, y: 1)
                    }
                    .animation(.easeOut(duration: 0.2), value: session.syncing)
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Settings")
            .accessibilityValue(session.syncing ? "Syncing" : session.offline ? "Offline" : "")
            .padding(.trailing, Spacing.margin)
        }
        .frame(height: 46)
    }
}

/// The status dot while the first sync runs: a small ring turning on a faint track (still, with
/// Reduce Motion), on the page's colour.
private struct SyncDot: View {
    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var spin = false

    var body: some View {
        ZStack {
            Circle().fill(theme.main)
            Circle().stroke(theme.fg.opacity(0.12), lineWidth: 1.5).padding(1.5)
            Circle().trim(from: 0, to: reduceMotion ? 1 : 0.28)
                .stroke(theme.subtle, style: StrokeStyle(lineWidth: 1.5, lineCap: .round))
                .padding(1.5)
                .rotationEffect(.degrees(spin ? 360 : 0))
        }
        .onAppear {
            guard !reduceMotion else { return }
            withAnimation(.linear(duration: 0.9).repeatForever(autoreverses: false)) { spin = true }
        }
        .accessibilityHidden(true)
    }
}

struct SpaceBadge: View {
    var mentions: Int
    var unread: Bool
    @Environment(\.theme) private var theme

    var body: some View {
        if mentions > 0 {
            Text(mentions > 99 ? "99+" : "\(mentions)")
                .font(.ui(size: 10, weight: .bold).monospacedDigit())
                .padding(.horizontal, 4)
                .frame(minWidth: 16, minHeight: 16)
                .background(theme.accent, in: .capsule)
                .foregroundStyle(theme.accentFg)
                .overlay(Capsule().stroke(theme.main, lineWidth: 2))
                .offset(x: 2, y: 2)
        } else if unread {
            Circle().fill(theme.fg).frame(width: 9, height: 9).overlay(Circle().stroke(theme.main, lineWidth: 2)).offset(x: 1, y: 1)
        }
    }
}

/// What a list shows when it has nothing: an icon, a line saying so, and what to do next.
struct EmptyState<Actions: View>: View {
    let icon: String
    let title: String
    var detail: String? = nil
    @ViewBuilder var actions: Actions
    @Environment(\.theme) private var theme

    var body: some View {
        VStack(spacing: 10) {
            // On nothing, as a fitted sheet's is.
            Image(icon: icon)
                .font(.system(size: 34, weight: .regular))
                .foregroundStyle(theme.subtle)
                .frame(height: 40)
                .padding(.bottom, 6)
            Text(title).font(.ui(size: 17, weight: .semibold))
            if let detail {
                Text(detail).font(.ui(size: 14.5)).foregroundStyle(theme.subtle).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            actions.padding(.top, 8)
        }
        .padding(.horizontal, 40)
        .padding(.top, 80)
        .frame(maxWidth: .infinity)
        .accessibilityElement(children: .contain)
    }
}

extension EmptyState where Actions == EmptyView {
    init(icon: String, title: String, detail: String? = nil) { self.init(icon: icon, title: title, detail: detail) { EmptyView() } }
}

/// Rows highlight as a full pill when pressed.
struct RowStyle: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(configuration.isPressed ? theme.active : .clear, in: .capsule)
            .contentShape(.capsule)
            // Lights at once, lets go softly.
            .animation(configuration.isPressed ? nil : .easeOut(duration: 0.22), value: configuration.isPressed)
    }
}

struct RoomRow: View {
    let room: RoomSummary
    var draft: String?
    /// What's typed in the search: it stays full strength in the name, the rest softens.
    var match = ""
    @Environment(\.theme) private var theme
    @Environment(Prefs.self) private var prefs

    /// The row's message: with chat updates hidden, the latest that isn't one.
    private var latest: RoomSummary.Preview? {
        prefs.showUpdates || room.latest?.isUpdate != true ? room.latest : room.lastMessage
    }

    private var name: AttributedString {
        var out = AttributedString(room.name)
        guard !match.isEmpty, let r = room.name.range(of: match, options: [.caseInsensitive, .diacriticInsensitive]),
              let ar = Range(r, in: out) else { return out }
        out.foregroundColor = theme.muted
        out[ar].foregroundColor = theme.fg
        return out
    }

    var body: some View {
        let badge = room.badge
        HStack(spacing: 12) {
            Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 48, presenceOf: room.isDM ? room.dmUserId : nil)
            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(name)
                        .font(.ui(size: 16, weight: room.isUnread ? .semibold : .medium))
                        .tracking(-0.15)
                        .lineLimit(1)
                    Spacer(minLength: 4)
                    if let latest {
                        Text(Format.listTime(latest.date))
                            .font(.ui(size: 12.5, weight: .medium).monospacedDigit())
                            .foregroundStyle(room.isUnread ? theme.accent : theme.subtle)
                    }
                }
                HStack(spacing: 8) {
                    HStack(spacing: 6) {
                        if let draft { Text("Draft: ").foregroundStyle(theme.danger) + Text(draft.replacingOccurrences(of: "\n", with: " ")) }
                        else {
                            // A photo, video or sticker shows itself, small, before the words.
                            if let still = latest?.still { StillThumb(still: still, size: 18, corner: 4) }
                            Text(previewText)
                        }
                    }
                    .font(.ui(size: 14.5))
                    .foregroundStyle(room.isUnread ? theme.muted : theme.subtle)
                    .lineLimit(1)
                    Spacer(minLength: 4)
                    if room.mode == .mute {
                        Image(icon: "bell-off").font(.system(size: 12)).foregroundStyle(theme.subtle)
                            .accessibilityLabel("Muted")
                    } else if badge.count > 0 {
                        Text(badge.mention && !room.isDM ? "@\(badge.count)" : "\(badge.count)")
                            .font(.ui(size: 12, weight: .semibold).monospacedDigit())
                            .contentTransition(.numericText(value: Double(badge.count)))
                            .padding(.horizontal, 6)
                            .frame(minWidth: 20, minHeight: 20)
                            .background(badge.mention ? theme.accent : theme.raised, in: .capsule)
                            .foregroundStyle(badge.mention ? theme.accentFg : theme.muted)
                            .accessibilityLabel(badge.mention ? "\(badge.count) mentions" : "\(badge.count) unread")
                    } else if badge.dot {
                        Circle().fill(theme.accent).frame(width: 9, height: 9)
                            .accessibilityLabel("Unread")
                    }
                }
                .animation(.snappy(duration: 0.25), value: badge.count)
            }
        }
        .padding(.horizontal, Spacing.margin - ChatsView.rowInset)
        .frame(minHeight: 68)
        .contentShape(.rect)
    }

    private var previewText: String {
        guard let l = latest else { return room.topic ?? "" }
        if l.isUpdate { return l.text }
        if l.isOwn { return "You: \(l.text)" }
        if !room.isDM, let n = l.senderName { return "\(n): \(l.text)" }
        return l.text
    }
}

/// A message the search found: who said it, in which chat and when, and the words, with what was
/// searched for at full strength.
struct MessageHitRow: View {
    let hit: MessageSearch.Hit
    let room: RoomSummary?
    let match: String
    @Environment(\.theme) private var theme

    private var text: AttributedString {
        let shown = Self.around(hit.text.replacingOccurrences(of: "\n", with: " "), match)
        var out = AttributedString(shown)
        out.foregroundColor = theme.subtle
        for word in match.split(separator: " ") {
            var from = out.startIndex
            while from < out.endIndex, let r = out[from...].range(of: String(word), options: [.caseInsensitive, .diacriticInsensitive]) {
                out[r].foregroundColor = theme.fg
                from = r.upperBound
            }
        }
        // Its custom emoji drawn as themselves (MessageText), not their :shortcode:.
        for (code, url) in hit.emotes {
            var from = out.startIndex
            while from < out.endIndex, let r = out[from...].range(of: ":\(code):") {
                // One run, so it's drawn once: a match inside the shortcode would split it.
                out[r].foregroundColor = theme.subtle
                out[r][EmoteKey.self] = url
                from = r.upperBound
            }
        }
        return out
    }

    /// From a little before the first match, if it's far in, so it's on the line rather than cut off.
    private static func around(_ text: String, _ match: String) -> String {
        guard let r = text.range(of: match, options: [.caseInsensitive, .diacriticInsensitive]) else { return text }
        guard text.distance(from: text.startIndex, to: r.lowerBound) > 40 else { return text }
        let back = text.index(r.lowerBound, offsetBy: -24)
        let start = text[..<back].lastIndex(of: " ").map { text.index(after: $0) } ?? back
        return "…" + text[start...]
    }

    private var title: String {
        guard let room else { return hit.senderName }
        return room.isDM ? hit.senderName : "\(hit.senderName) in \(room.name)"
    }

    var body: some View {
        HStack(spacing: 12) {
            Avatar(url: hit.avatar, name: hit.senderName, id: hit.sender, size: 48)
            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(title)
                        .font(.ui(size: 16, weight: .medium)).tracking(-0.15).lineLimit(1)
                    Spacer(minLength: 4)
                    Text(Format.listTime(hit.date))
                        .font(.ui(size: 12.5, weight: .medium).monospacedDigit())
                        .foregroundStyle(theme.subtle)
                }
                MessageText(text: text).font(.ui(size: 14.5)).lineLimit(2)
            }
        }
        .padding(.horizontal, Spacing.margin - ChatsView.rowInset)
        .frame(minHeight: 68)
        .contentShape(.rect)
        .accessibilityElement(children: .combine)
    }
}

struct InviteRow: View {
    let room: RoomSummary
    @Environment(Rooms.self) private var rooms
    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @State private var busy = false

    var body: some View {
        HStack(spacing: 12) {
            // Its name says what it is: the picture is the name's, not something to read.
            Avatar(url: room.avatarURL, name: room.name, id: room.id, size: 48, square: room.isSpace).accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(room.name).font(.ui(size: 16, weight: .semibold)).lineLimit(1)
                Text(room.isSpace
                     // What it is first: the end of a long line is what's cut.
                     ? room.inviterName.map { "Space · \($0)" } ?? "Space"
                     : room.inviterName.map { "\($0) invited you" } ?? "Invited you").font(.ui(size: 14.5)).foregroundStyle(theme.subtle).lineLimit(1)
            }
            Spacer(minLength: 0)
            // Decline's disc sits close to Join; its 44pt target is the gap between them.
            HStack(spacing: 2) {
            Button {
                busy = true
                Task {
                    do { try await rooms.leave(room.id); Haptics.tap() } catch { Toasts.shared.error(error) }
                    busy = false
                }
            } label: {
                Image(icon: "x").font(.system(size: 13, weight: .bold)).foregroundStyle(theme.muted)
                    .frame(width: 34, height: 34).glassEffect(.regular.interactive(), in: .circle)
                    .frame(width: 44, height: 44).contentShape(.rect)
            }
            .buttonStyle(.plain)
            .disabled(busy)
            .accessibilityLabel("Decline")
            Button {
                busy = true
                Task {
                    do {
                        try await rooms.join(room.id)
                        Haptics.success()
                        // A space has no chat of its own: show its chats.
                        if room.isSpace { model.place = room.id }
                    } catch { Toasts.shared.error(error) }
                    busy = false
                }
            } label: {
                ZStack {
                    Text("Join").opacity(busy ? 0 : 1)
                    if busy { ProgressView().controlSize(.small).tint(theme.accentFg) }
                }
                .font(.ui(size: 14, weight: .semibold))
                .padding(.horizontal, 16).frame(minHeight: 34)
                .foregroundStyle(theme.accentFg)
                .glassEffect(.regular.tint(theme.accent).interactive(), in: .capsule)
                .padding(.vertical, 5).contentShape(.rect)
            }
            .buttonStyle(.plain)
            .disabled(busy)
            .accessibilityLabel("Join \(room.name)")
            }
        }
        .padding(.horizontal, Spacing.margin - ChatsView.rowInset).frame(minHeight: 68)
    }
}

/// A chat's long-press menu, as the web's: read or unread, pinned or low priority, notifications.
struct RoomMenu: View {
    let room: RoomSummary
    let onLeave: () -> Void
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session

    var body: some View {
        if room.isUnread { Button("Mark as read", icon: "mail-open") { rooms.markRead(room.id) } }
        else { Button("Mark as unread", icon: "mail") { rooms.markUnread(room.id) } }
        Button(room.isFavourite ? "Unpin" : "Pin", icon: room.isFavourite ? "pin-off" : "pin") { rooms.setFavourite(room.id, !room.isFavourite); Haptics.selection() }
        Button { rooms.setLowPriority(room.id, !room.isLowPriority); Haptics.selection() } label: {
            Label("Low priority", icon: room.isLowPriority ? "check" : "arrow-down-to-line")
        }
        Menu("Notifications", icon: "bell") {
            Button { rooms.setMode(room.id, nil, client: session.client) } label: { Label("Default", icon: room.mode == nil ? "check" : "") }
            Button { rooms.setMode(room.id, .all, client: session.client) } label: { Label("All messages", icon: room.mode == .all ? "check" : "") }
            Button { rooms.setMode(room.id, .mentions, client: session.client) } label: { Label("Mentions only", icon: room.mode == .mentions ? "check" : "") }
            Button { rooms.setMode(room.id, .mute, client: session.client) } label: { Label("Mute", icon: room.mode == .mute ? "check" : "") }
        }
        if !room.isInvite, !rooms.editable.isEmpty {
            let parent = rooms.parent(of: room.id)
            Menu("Move to space", icon: "folder-input") {
                ForEach(rooms.spaces.filter { rooms.editable.contains($0.id) }) { s in
                    Button { if parent != s.id { rooms.moveToSpace(room.id, s.id) } } label: { Label(s.name, icon: parent == s.id ? "check" : "") }
                }
            }
            if let parent, rooms.editable.contains(parent) {
                Button("Remove from \(rooms.spaces.first { $0.id == parent }?.name ?? "space")", icon: "folder-minus") { rooms.removeFromSpace(room.id, parent) }
            }
        }
        Button("Leave", icon: "log-out", role: .destructive, action: onLeave)
    }
}

/// Someone without a name yet, as the web shows them: their ID's local part (`@mira:example.org` is mira).
func shortName(_ userId: String) -> String {
    String(userId.drop { $0 == "@" }.prefix { $0 != ":" })
}

enum Format {
    static func listTime(_ d: Date) -> String {
        let cal = Calendar.current
        if cal.isDateInToday(d) { return d.formatted(date: .omitted, time: .shortened) }
        if cal.isDateInYesterday(d) { return "Yesterday" }
        if let days = cal.dateComponents([.day], from: d, to: .now).day, days < 7 { return d.formatted(.dateTime.weekday(.abbreviated)) }
        // Another year's says which.
        if !cal.isDate(d, equalTo: .now, toGranularity: .year) { return d.formatted(.dateTime.day().month(.abbreviated).year(.twoDigits)) }
        return d.formatted(.dateTime.day().month(.abbreviated))
    }

    static func time(_ d: Date) -> String { d.formatted(date: .omitted, time: .shortened) }

    /// A moment: its time today, and the day before it otherwise ("Yesterday 21:55").
    static func when(_ d: Date) -> String {
        Calendar.current.isDateInToday(d) ? time(d) : "\(listTime(d)) \(time(d))"
    }

    static func day(_ d: Date) -> String {
        let cal = Calendar.current
        if cal.isDateInToday(d) { return "Today" }
        if cal.isDateInYesterday(d) { return "Yesterday" }
        return d.formatted(.dateTime.weekday(.wide).day().month(.wide))
    }
}
