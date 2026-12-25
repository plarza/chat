import SwiftUI

/// The chat list: spaces across the top, every chat (or a space's) latest first, and search under the thumb.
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
    @State private var starting = false
    /// Messages that match what's typed, across every chat (or the space's).
    @State private var messages = MessageSearch()

    private var term: String { query.trimmingCharacters(in: .whitespacesAndNewlines) }

    var body: some View {
        let feed = rooms.catalog(in: model.place)
        let query = term.lowercased()
        let matches = query.isEmpty ? feed.chats : feed.chats.filter { $0.name.contains(query) }
        let sections = query.isEmpty ? feed.sections : [
            RoomCatalog.Section(id: .recent, title: nil, entries: matches)
        ]
        let scope = model.place == nil || query.isEmpty ? nil : feed.chats.map(\.id).sorted()
        let search = MessageSearch.Query(term: term, roomIds: scope)
        // Two lists, so the field keeps the keyboard when one takes the other's place.
        ZStack {
        if !term.isEmpty {
            ScrollView { found(matches, search) }
                // What's found grows up from the field, the best of it nearest.
                .defaultScrollAnchor(.bottom)
                .scrollDismissesKeyboard(.interactively)
        } else {
        ScrollView {
            LazyVStack(spacing: 0) {
                ForEach(sections) { section in
                    if let title = section.title { label(title) }
                    if section.id == .invite {
                        ForEach(section.entries) { entry in Invitation(entry: entry) }
                    } else {
                        ForEach(section.entries) { entry in
                            ChatEntryView(entry: entry, query: term, leaving: $leaving)
                        }
                    }
                }
                if matches.isEmpty {
                    if !rooms.loaded {
                        ProgressView().padding(.top, 100)
                    } else if let place = model.place {
                        EmptyState(icon: "layers-2", title: "Nothing here yet") {
                            if rooms.editable.contains(place) {
                                Button("Add existing room") { model.addingTo = place }.buttonStyle(PillButton())
                            }
                            Button("Show every chat") { model.place = nil }.buttonStyle(PillButton())
                        }
                    } else if feed.invites.isEmpty {
                        EmptyState(icon: "messages-square", title: "No chats yet") {
                            Button("New chat") { starting = true }.buttonStyle(PillButton())
                        }
                    }
                }
            }
            .padding(.horizontal, Self.rowInset)
            .padding(.bottom, 8)
        }
        .scrollDismissesKeyboard(.interactively)
        }
        }
        .task(id: rooms.loaded) { await model.warm() }
        #if CHAT_BENCHMARK && targetEnvironment(simulator)
        .onAppear { TouchClock.shared.mark("inbox") }
        #endif
        .onChange(of: search, initial: true) { _, q in messages.search(q, client: session.client) }
        // The bars bring their own ground; the system's blur would end in a line across the chats.
        .scrollEdgeEffectHidden(true, for: .all)
        .safeAreaBar(edge: .top, spacing: 0) { 
            Group { if !searching && term.isEmpty { SpaceStrip().padding(.top, 4).padding(.bottom, 6).transition(.opacity) } else { Color.clear.frame(height: 1) } }
                .frame(maxWidth: .infinity)
                // Nothing runs behind the clock or the spaces.
                .background { theme.main.ignoresSafeArea(edges: .top) }
        }
        .safeAreaBar(edge: .bottom, spacing: 0) { bar(matches) }
        .sheet(isPresented: $starting) { NewChat().themedSheet() }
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

    private struct Invitation: View {
        let entry: RoomEntry
        var body: some View { InviteRow(room: entry.summary) }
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

    /// What the search found, read from the bottom up: the chats by name, the messages above them.
    private func found(_ chats: [RoomEntry], _ search: MessageSearch.Query) -> some View {
        LazyVStack(spacing: 0) {
            MessageSearchFooter(messages: messages, query: search)
            if chats.isEmpty, messages.hits.isEmpty, messages.state == .done {
                EmptyState(icon: "search", title: "No results") {
                    // Nothing in this space: the same search across every chat is one tap away.
                    if model.place != nil { Button("Search every chat") { model.place = nil; Haptics.selection() }.buttonStyle(PillButton()) }
                }
                .padding(.bottom, 80)
            }
            if !messages.hits.isEmpty { label("Messages") }
            ForEach(messages.hits.reversed()) { h in
                Button { model.open(h.roomId, at: h.id) } label: { MessageHitRow(hit: h, room: rooms.summary(h.roomId), match: term) }
                    .buttonStyle(RowStyle())
            }
            if !chats.isEmpty { label("Chats") }
            ForEach(chats.reversed()) { ChatEntryView(entry: $0, query: term, leaving: $leaving) }
        }
        .padding(.horizontal, Self.rowInset)
        .padding(.top, 8)
    }

    /// Search and a new chat, where the thumb is.
    private func bar(_ list: [RoomEntry]) -> some View {
        VStack(spacing: 8) {
            if !searching { verifyPrompt }
            GlassEffectContainer(spacing: 8) {
                HStack(spacing: 8) {
                    searchField(list)
                    // While searching, a way out: clears it and puts the keyboard away.
                    Button { if searching || !query.isEmpty { query = ""; searching = false } else { starting = true } } label: {
                        Image(icon: searching || !query.isEmpty ? "x" : "square.and.pencil").font(.system(size: 17, weight: .medium))
                            .contentTransition(.symbolEffect(.replace)).frame(width: 44, height: 44).contentShape(.circle)
                    }
                    .buttonStyle(.plain)
                    .glassEffect(.regular.interactive(), in: .circle)
                    .accessibilityLabel(searching || !query.isEmpty ? "Stop searching" : "New chat")
                }
            }
            .padding(.horizontal, Spacing.margin)
        }
        .padding(.vertical, 8)
        // Calm ground under the field: no chat's words read through it.
        .background { Fade(color: theme.main, toward: .bottom).ignoresSafeArea(edges: .bottom).padding(.top, -Fade.tail) }
        .animation(.snappy(duration: 0.25), value: searching)
    }

    private func searchField(_ list: [RoomEntry]) -> some View {
        HStack(spacing: 10) {
            Image(icon: "search").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
            TextField("Search", text: $query, prompt: Text(model.place.flatMap { id in rooms.spaces.first { $0.id == id }?.name }.map { "Search \($0)" } ?? "Search").foregroundStyle(theme.subtle))
                .font(.ui(size: 16))
                .focused($searching)
                .submitLabel(.search)
                // Search on the keyboard opens the best match: a name starting with it, else the first.
                .onSubmit {
                    let q = term.lowercased()
                    guard !q.isEmpty, let best = list.first(where: { $0.name.hasPrefix(q) }) ?? list.first else { return }
                    model.open(best.id)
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
        }
    }
}

/// Every chat, then the spaces, each with its name; tapping one shows its chats, tapping it again goes
/// back to all. Drag one to reorder them: the order is saved for every device.
struct SpaceStrip: View {
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme

    var body: some View {
        HStack(alignment: .top, spacing: 8) {
            ScrollView(.horizontal) {
                HStack(alignment: .top, spacing: 2) {
                    Button { model.place = nil; Haptics.selection() } label: {
                        named("All", on: model.place == nil) {
                            Image(systemName: "bubble.left.and.bubble.right.fill").font(.system(size: 16)).foregroundStyle(model.place == nil ? theme.main : theme.muted)
                                .frame(width: 40, height: 40).background(model.place == nil ? theme.fg : theme.raised, in: Avatar.squircle(40)).padding(3)
                        }
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("All chats")
                    .accessibilityAddTraits(model.place == nil ? .isSelected : [])
                    ForEach(rooms.topSpaces) { s in
                        let on = model.place == s.id
                        let badge = rooms.badge(space: s)
                        Button {
                            model.place = on ? nil : s.id
                            Haptics.selection()
                        } label: {
                            named(s.name, on: on) {
                                Avatar(url: s.avatarURL, name: s.name, id: s.id, size: 40, square: true)
                                    .padding(3)
                                    .overlay(Avatar.squircle(46).stroke(theme.fg, lineWidth: 1.5).scaleEffect(on ? 1 : 0.86).opacity(on ? 1 : 0))
                                    .animation(.spring(duration: 0.3, bounce: 0.3), value: on)
                                    .overlay(alignment: .topTrailing) { SpaceBadge(mentions: badge.mentions, unread: badge.chats) }
                            }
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
                            if badge.chats > 0 || badge.mentions > 0 {
                                Button("Mark all as read", icon: "mail-open") {
                                    for r in rooms.rooms(in: s.id) where r.isUnread { rooms.markRead(r.id) }
                                    Haptics.success()
                                }
                            }
                            }
                            .tint(theme.fg)
                        }
                        .accessibilityLabel(s.name)
                        .accessibilityValue(badge.mentions > 0 ? "\(badge.mentions) mentions" : badge.chats > 0 ? "\(badge.chats) unread" : "")
                        .accessibilityAddTraits(on ? .isSelected : [])
                        .accessibilityHint(on ? "Shows every chat" : "Shows this space’s chats")
                    }
                }
                .padding(.horizontal, 6)
                .padding(.top, 4)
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
                    // Offline is said too, in line with the spaces' names.
                    .overlay(alignment: .top) {
                        if session.offline {
                            Text("Offline").font(.system(size: min(TextScale.scaled(11), 12.5), weight: .medium)).foregroundStyle(theme.danger)
                                .fixedSize().offset(y: 45).transition(.opacity)
                        }
                    }
                    .animation(.easeOut(duration: 0.2), value: session.syncing)
                    .animation(.easeOut(duration: 0.2), value: session.offline)
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Settings")
            .accessibilityValue(session.syncing ? "Syncing" : session.offline ? "Offline" : "")
            .padding(.trailing, Spacing.margin).padding(.top, 7)
        }
        .fixedSize(horizontal: false, vertical: true)
    }

    private func named(_ name: String, on: Bool, @ViewBuilder _ picture: () -> some View) -> some View {
        VStack(spacing: 2) {
            picture()
            // A strip of six: its names grow a little, not out of it.
            Text(name).font(.system(size: min(TextScale.scaled(11), 12.5), weight: on ? .bold : .medium)).foregroundStyle(on ? theme.fg : theme.muted).lineLimit(1)
        }
        .frame(width: 62)
        .contentShape(.rect)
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
    /// How many of its chats have something new.
    var unread: Int
    @Environment(\.theme) private var theme

    var body: some View {
        let n = mentions > 0 ? mentions : unread
        if n > 0 {
            Text(n > 99 ? "99+" : "\(n)")
                .font(.ui(size: 10.5, weight: .bold).monospacedDigit())
                .padding(.horizontal, 4)
                .frame(minWidth: 17, minHeight: 17)
                .background(mentions > 0 ? theme.accent : theme.lineStrong.mix(with: theme.main, by: 0.4), in: .capsule)
                .foregroundStyle(mentions > 0 ? theme.accentFg : theme.fg)
                .overlay(Capsule().stroke(theme.main, lineWidth: 2))
                .offset(x: 5, y: -3)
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

    private var latest: RoomSummary.Preview? {
        !prefs.showUpdates && room.latest?.isUpdate == true ? room.lastMessage : room.latest
    }

    private var title: Text {
        guard !match.isEmpty,
              let range = room.name.range(of: match, options: [.caseInsensitive, .diacriticInsensitive]) else {
            return Text(room.name)
        }
        var name = AttributedString(room.name)
        if let hit = Range(range, in: name) {
            name.foregroundColor = theme.muted
            name[hit].foregroundColor = theme.fg
        }
        return Text(name)
    }

    var body: some View {
        HStack(spacing: 12) {
            Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 48,
                   presenceOf: room.isDM ? room.dmUserId : nil)
            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    title.font(.ui(size: 16, weight: room.isUnread ? .bold : .medium)).tracking(-0.15)
                    Spacer(minLength: 4)
                    if let date = latest?.date {
                        Text(Format.listTime(date))
                            .font(.ui(size: 12.5, weight: .medium).monospacedDigit())
                            .foregroundStyle(room.isUnread ? theme.accent : theme.subtle)
                            .fixedSize()
                    }
                }
                HStack(spacing: 6) {
                    if !room.typing.isEmpty {
                        Text(room.typing.count > 2 ? "Several people are typing…" : "\(room.typing.joined(separator: ", ")) \(room.typing.count == 1 && room.isDM ? "typing…" : room.typing.count == 1 ? "is typing…" : "are typing…")").foregroundStyle(theme.accent)
                    } else if let draft, !draft.isEmpty {
                        Text("\(Text("Draft: ").foregroundStyle(theme.danger))\(draft.replacingOccurrences(of: "\n", with: " "))")
                    } else {
                        // Yours says where it stands: on its way, or there.
                        if let l = latest, l.isOwn, !l.isUpdate {
                            Image(icon: l.failed ? "circle-alert" : l.sending ? "clock" : "check").font(.system(size: l.failed ? 12 : 10, weight: .bold))
                                .foregroundStyle(l.failed ? theme.danger : l.sending ? theme.subtle : theme.accent)
                                .accessibilityLabel(l.failed ? "Not sent" : l.sending ? "Sending" : "Sent")
                            if l.failed { Text("Not sent").fontWeight(.medium).foregroundStyle(theme.danger) }
                        }
                        if let still = latest?.still { StillThumb(still: still, size: 18, corner: 4) }
                        Text(previewText)
                    }
                    Spacer(minLength: 4)
                    status.fixedSize()
                }
                .font(.ui(size: 14.5))
                .foregroundStyle(room.isUnread ? theme.muted : theme.subtle)
            }
            .lineLimit(1)
        }
        .padding(.horizontal, Spacing.margin - ChatsView.rowInset)
        .frame(minHeight: 64)
        .contentShape(.rect)
    }

    @ViewBuilder private var status: some View {
        let badge = room.badge
        if room.mode == .mute {
            Image(icon: "bell-off").font(.system(size: 12)).foregroundStyle(theme.subtle).accessibilityLabel("Muted")
        } else if badge.count > 0 {
            let named = badge.mention && !room.isDM
            Text(named ? "@ \(badge.count)" : "\(badge.count)")
                .font(.ui(size: 12, weight: .semibold).monospacedDigit())
                .contentTransition(.numericText(value: Double(badge.count)))
                .padding(.horizontal, named ? 8 : 6)
                .frame(minWidth: 20, minHeight: 20)
                .background(badge.mention ? theme.accent : theme.raised, in: .capsule)
                .foregroundStyle(badge.mention ? theme.accentFg : theme.muted)
                .accessibilityLabel(badge.mention ? "\(badge.count) mentions" : "\(badge.count) unread")
        } else if badge.dot {
            Circle().fill(theme.accent).frame(width: 9, height: 9).accessibilityLabel("Unread")
        }
    }

    private var previewText: String {
        guard let l = latest else { return room.topic ?? "" }
        if l.isUpdate || l.isOwn { return l.text }
        if !room.isDM, let n = l.senderName { return "\(n): \(l.text)" }
        return l.text
    }
}

/// A message the search found: who said it, in which chat and when, and the words, with what was
/// searched for at full strength.
struct MessageHitRow: View {
    let hit: Hit
    let room: RoomSummary?
    let match: String
    @Environment(\.theme) private var theme

    private var text: AttributedString {
        let words = match.split(whereSeparator: \.isWhitespace)
        let shown = Self.around(hit.text.replacingOccurrences(of: "\n", with: " "), String(words.first ?? ""))
        var out = AttributedString(shown)
        out.foregroundColor = theme.subtle
        for word in words {
            var from = out.startIndex
            while from < out.endIndex, let r = out[from...].range(of: String(word), options: [.caseInsensitive, .diacriticInsensitive]) {
                out[r].foregroundColor = theme.fg
                from = r.upperBound
            }
        }
        // Its custom emoji drawn as themselves (MessageText), not their :shortcode:.
        for (code, url) in hit.emotes ?? [:] where !code.isEmpty {
            var from = out.startIndex
            while from < out.endIndex, let r = out[from...].range(of: code) {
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

    var body: some View {
        let sender = hit.senderName ?? shortName(hit.senderId)
        HStack(spacing: 12) {
            Avatar(url: hit.senderAvatar, name: sender, id: hit.senderId, size: 48)
            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(room.flatMap { $0.isDM ? nil : "\(sender) in \($0.name)" } ?? sender)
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
        .frame(minHeight: 64)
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
            Avatar(url: room.avatarURL, name: room.name, id: room.id, size: 40, square: room.isSpace).accessibilityHidden(true)
            VStack(alignment: .leading, spacing: 2) {
                Text(room.name).font(.ui(size: 16, weight: .semibold)).lineLimit(2)
                Text(room.isSpace
                     // What it is first: the end of a long line is what's cut.
                     ? room.inviterName.map { "Space · \($0)" } ?? "Space"
                     : room.inviterName.map { "\($0) invited you" } ?? "Invited you").font(.ui(size: 14.5)).foregroundStyle(theme.subtle).lineLimit(2)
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
                .padding(.horizontal, 14).frame(minHeight: 34)
                .foregroundStyle(theme.accentFg)
                .glassEffect(.regular.tint(theme.accent).interactive(), in: .capsule)
                .padding(.vertical, 5).contentShape(.rect)
            }
            .buttonStyle(.plain)
            .disabled(busy)
            .accessibilityLabel("Join \(room.name)")
            }
        }
        .padding(.horizontal, 10).padding(.vertical, 10)
        // A card of its own, so it isn't taken for a chat.
        .background(theme.accent.opacity(0.1), in: .rect(cornerRadius: 22, style: .continuous))
        .padding(.horizontal, Spacing.margin - ChatsView.rowInset).padding(.vertical, 3)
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
            Button { rooms.setMode(room.id, nil) } label: { Label("Default", icon: room.mode == nil ? "check" : "") }
            Button { rooms.setMode(room.id, .all) } label: { Label("All messages", icon: room.mode == .all ? "check" : "") }
            Button { rooms.setMode(room.id, .mentions) } label: { Label("Mentions only", icon: room.mode == .mentions ? "check" : "") }
            Button { rooms.setMode(room.id, .mute) } label: { Label("Mute", icon: room.mode == .mute ? "check" : "") }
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

nonisolated enum Format {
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
        if cal.isDate(d, equalTo: .now, toGranularity: .year) { return d.formatted(.dateTime.weekday(.wide).day().month(.wide)) }
        return d.formatted(.dateTime.day().month(.wide).year())
    }
    /// Where the scroller is, as it's dragged.
    static func month(_ d: Date) -> String { d.formatted(.dateTime.month(.wide).year()) }
}

/// Read a room's preview inside the row, so offscreen changes never ask
/// the whole list to rebuild its menus, swipes and search results.
private struct ChatEntryView: View {
    let entry: RoomEntry
    let query: String
    @Binding var leaving: RoomSummary?
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme

    var body: some View {
        let r = entry.summary
        Button { if !SwipeActions.justSwiped { model.open(r.id) } } label: { RoomRow(room: r, draft: model.drafts[r.id], match: query) }
            .buttonStyle(RowStyle())
            .contentShape(.contextMenuPreview, .capsule)
            .contextMenu { RoomMenu(room: r) { leaving = r }.tint(theme.fg) } preview: {
                if let client = model.session.client, !r.isInvite { Peek(room: r, client: client).modifier(Dressed(model: model)) }
            }
            .modifier(SwipeActions(
                leading: r.isUnread
                    ? .init(icon: "mail-open", label: "Mark as read", tint: theme.accent) { rooms.markRead(r.id) }
                    : .init(icon: "mail", label: "Mark as unread", tint: theme.accent) { rooms.markUnread(r.id) },
                trailing: r.mode == .mute
                    ? .init(icon: "bell", label: "Unmute", tint: theme.muted) { rooms.setMode(r.id, nil) }
                    : .init(icon: "bell-off", label: "Mute", tint: theme.muted) { rooms.setMode(r.id, .mute) }))
    }
}
