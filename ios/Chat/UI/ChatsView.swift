import SwiftUI

/// The chat list: spaces across the top, search, then every chat (or a space's), latest first.
struct ChatsView: View {
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var query = ""
    @FocusState private var searching: Bool
    @State private var leaving: RoomSummary?

    private var list: [RoomSummary] {
        let base = rooms.rooms(in: model.place).filter { !$0.isInvite }
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        return q.isEmpty ? base : base.filter { $0.name.lowercased().contains(q) }
    }

    var body: some View {
        let list = list
        ScrollView {
            LazyVStack(spacing: 2, pinnedViews: []) {
                if query.isEmpty, model.place == nil, !rooms.invites.isEmpty {
                    label("Invites")
                    ForEach(rooms.invites) { r in InviteRow(room: r) }
                }
                if !list.isEmpty, query.isEmpty, model.place == nil, !rooms.invites.isEmpty { label("Chats") }
                ForEach(list) { r in
                    Button { if !SwipeActions.justSwiped { model.open(r.id) } } label: { RoomRow(room: r, draft: model.drafts[r.id]) }
                        .onAppear { rooms.onScreen(r.id) }
                        .buttonStyle(RowStyle())
                        .contextMenu { RoomMenu(room: r) { leaving = r } }
                        .modifier(SwipeActions(
                            leading: r.isUnread
                                ? .init(icon: "envelope.open", label: "Mark as read", tint: theme.accent) { rooms.markRead(r.id) }
                                : .init(icon: "envelope.badge", label: "Mark as unread", tint: theme.accent) { rooms.markUnread(r.id) },
                            trailing: r.mode == .mute
                                ? .init(icon: "bell", label: "Unmute", tint: theme.muted) { rooms.setMode(r.id, nil, client: session.client) }
                                : .init(icon: "bell.slash", label: "Mute", tint: theme.muted) { rooms.setMode(r.id, .mute, client: session.client) }))
                }
                if list.isEmpty {
                    Text(rooms.loaded ? (query.isEmpty ? "No chats yet" : "No chats match “\(query)”") : "")
                        .font(.system(size: 14)).foregroundStyle(theme.subtle)
                        .frame(maxWidth: .infinity).padding(.top, 60)
                    if !rooms.loaded { ProgressView().padding(.top, 40) }
                }
            }
            .padding(.horizontal, 12)
            .padding(.bottom, 90)
        }
        .scrollDismissesKeyboard(.immediately)
        .safeAreaInset(edge: .top, spacing: 0) { header }
        .overlay(alignment: .bottom) { verifyPrompt }
        .background(theme.main)
        .toolbar(.hidden, for: .navigationBar)
        .animation(.snappy(duration: 0.25), value: model.place)
        .confirmationDialog("Leave \(leaving?.name ?? "this chat")?", isPresented: Binding(get: { leaving != nil }, set: { if !$0 { leaving = nil } }), titleVisibility: .visible) {
            Button("Leave", role: .destructive) {
                if let r = leaving { Task { do { try await rooms.leave(r.id); Haptics.success() } catch { Toasts.shared.error(error) } } }
                leaving = nil
            }
        } message: {
            Text(leaving?.isDM == true ? "You won’t see new messages in this conversation." : "You’ll need an invite or the address to join again.")
        }
    }

    private func label(_ text: String) -> some View {
        Text(text)
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(theme.subtle)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, 12)
            .padding(.top, 14)
            .padding(.bottom, 4)
    }

    private var header: some View {
        VStack(spacing: 8) {
            SpaceStrip()
            HStack(spacing: 10) {
                Image(systemName: "magnifyingglass").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
                TextField(model.place.flatMap { id in rooms.spaces.first { $0.id == id }?.name }.map { "Search \($0)" } ?? "Search", text: $query)
                    .font(.system(size: 16))
                    .focused($searching)
                    .submitLabel(.search)
                if !query.isEmpty {
                    Button { query = "" } label: {
                        Image(systemName: "xmark.circle.fill").font(.system(size: 16)).foregroundStyle(theme.subtle)
                            .frame(width: 44, height: 40).contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .padding(.trailing, -12)
                    .accessibilityLabel("Clear search")
                }
            }
            .padding(.horizontal, 14)
            .frame(height: 40)
            .background(theme.sunken, in: .capsule)
            .padding(.horizontal, 12)
        }
        .padding(.top, 6)
        .padding(.bottom, 8)
        .background(theme.main)
    }

    @ViewBuilder private var verifyPrompt: some View {
        if session.verified == false {
            Button { model.showRecovery = true } label: {
                Label("Verify this device", systemImage: "exclamationmark.shield.fill")
                    .font(.system(size: 15, weight: .semibold))
                    .padding(.horizontal, 18)
                    .frame(height: 46)
                    .foregroundStyle(theme.warning)
                    .background(theme.float, in: .capsule)
                    .shadow(color: .black.opacity(0.14), radius: 18, y: 8)
            }
            .buttonStyle(.plain)
            .padding(.bottom, 12)
        }
    }
}

/// Spaces as 40pt circles; tapping one shows its chats, tapping it again goes back to all.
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
                            Avatar(url: s.avatarURL, name: s.name, id: s.id, size: 40)
                                .padding(3)
                                .overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 1.5))
                                .overlay(alignment: .bottomTrailing) { SpaceBadge(mentions: badge.mentions, unread: badge.unread) }
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel(s.name)
                        .accessibilityValue(badge.mentions > 0 ? "\(badge.mentions) mentions" : badge.unread ? "Unread" : "")
                        .accessibilityAddTraits(on ? .isSelected : [])
                        .accessibilityHint(on ? "Shows every chat" : "Shows this space’s chats")
                    }
                }
                .padding(.horizontal, 9)
                .padding(.vertical, 2)
            }
            .scrollIndicators(.hidden)
            Button { model.showSettings = true } label: {
                Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 40, online: false)
                    .overlay(alignment: .bottomTrailing) {
                        Circle().fill(session.offline ? theme.danger : theme.success)
                            .frame(width: 11, height: 11)
                            .overlay(Circle().stroke(theme.main, lineWidth: 2))
                            .offset(x: 1, y: 1)
                    }
                    .overlay { if session.syncing { Circle().trim(from: 0, to: 0.25).stroke(theme.subtle, lineWidth: 2).padding(-3).rotationEffect(.degrees(spin ? 360 : 0)).onAppear { withAnimation(.linear(duration: 1).repeatForever(autoreverses: false)) { spin = true } } } }
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Settings")
            .padding(.trailing, 12)
        }
        .frame(height: 46)
    }

    @State private var spin = false
}

struct SpaceBadge: View {
    var mentions: Int
    var unread: Bool
    @Environment(\.theme) private var theme

    var body: some View {
        if mentions > 0 {
            Text(mentions > 99 ? "99+" : "\(mentions)")
                .font(.system(size: 10, weight: .bold).monospacedDigit())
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

/// Rows highlight as a full pill when pressed.
struct RowStyle: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(configuration.isPressed ? theme.active : .clear, in: .capsule)
            .contentShape(.capsule)
    }
}

struct RoomRow: View {
    let room: RoomSummary
    var draft: String?
    @Environment(\.theme) private var theme

    var body: some View {
        let badge = room.badge
        HStack(spacing: 12) {
            Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 48, presenceOf: room.isDM ? room.dmUserId : nil)
            VStack(alignment: .leading, spacing: 2) {
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Text(room.name)
                        .font(.system(size: 16, weight: room.isUnread ? .semibold : .medium))
                        .tracking(-0.15)
                        .lineLimit(1)
                    Spacer(minLength: 4)
                    if let latest = room.latest {
                        Text(Format.listTime(latest.date))
                            .font(.system(size: 12.5, weight: .medium).monospacedDigit())
                            .foregroundStyle(room.isUnread ? theme.accent : theme.subtle)
                    }
                }
                HStack(spacing: 8) {
                    Group {
                        if let draft { Text("Draft: ").foregroundStyle(theme.danger) + Text(draft.replacingOccurrences(of: "\n", with: " ")) }
                        else { Text(previewText) }
                    }
                    .font(.system(size: 14.5))
                    .foregroundStyle(room.isUnread ? theme.muted : theme.subtle)
                    .lineLimit(1)
                    Spacer(minLength: 4)
                    if room.mode == .mute {
                        Image(systemName: "bell.slash").font(.system(size: 12)).foregroundStyle(theme.subtle)
                            .accessibilityLabel("Muted")
                    } else if badge.count > 0 {
                        Text(badge.mention && !room.isDM ? "@\(badge.count)" : "\(badge.count)")
                            .font(.system(size: 12, weight: .semibold).monospacedDigit())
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
            }
        }
        .padding(.leading, 9)
        .padding(.trailing, 14)
        .frame(height: 68)
        .contentShape(.rect)
    }

    private var previewText: String {
        guard let l = room.latest else { return room.topic ?? "" }
        if l.isOwn { return "You: \(l.text)" }
        if !room.isDM, let n = l.senderName { return "\(n): \(l.text)" }
        return l.text
    }
}

struct InviteRow: View {
    let room: RoomSummary
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @State private var busy = false

    var body: some View {
        HStack(spacing: 12) {
            Avatar(url: room.avatarURL, name: room.name, id: room.id, size: 48)
            VStack(alignment: .leading, spacing: 2) {
                Text(room.name).font(.system(size: 16, weight: .semibold)).lineLimit(1)
                Text(room.inviterName.map { "\($0) invited you" } ?? "Invited you").font(.system(size: 14.5)).foregroundStyle(theme.subtle).lineLimit(1)
            }
            Spacer()
            Button {
                busy = true
                Task {
                    do { try await rooms.leave(room.id); Haptics.tap() } catch { Toasts.shared.error(error) }
                    busy = false
                }
            } label: {
                Image(systemName: "xmark").font(.system(size: 13, weight: .bold)).foregroundStyle(theme.muted)
                    .frame(width: 32, height: 32).background(theme.sunken, in: .circle)
                    .frame(width: 44, height: 44).contentShape(.rect)
            }
            .buttonStyle(PressScale())
            .disabled(busy)
            .accessibilityLabel("Decline")
            Button {
                busy = true
                Task {
                    do { try await rooms.join(room.id); Haptics.success() } catch { Toasts.shared.error(error) }
                    busy = false
                }
            } label: {
                ZStack {
                    Text("Join").opacity(busy ? 0 : 1)
                    if busy { ProgressView().controlSize(.small).tint(theme.main) }
                }
                .font(.system(size: 14, weight: .semibold))
                .padding(.horizontal, 16).frame(height: 32)
                .background(theme.fg, in: .capsule).foregroundStyle(theme.main)
                .padding(.vertical, 6).contentShape(.rect)
            }
            .buttonStyle(PressScale())
            .disabled(busy)
            .accessibilityLabel("Join \(room.name)")
        }
        .padding(.leading, 9).padding(.trailing, 14).frame(height: 68)
    }
}

/// A chat's long-press menu: notifications and mark as read.
struct RoomMenu: View {
    let room: RoomSummary
    let onLeave: () -> Void
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session

    var body: some View {
        if room.isUnread { Button("Mark as read", systemImage: "envelope.open") { rooms.markRead(room.id) } }
        else { Button("Mark as unread", systemImage: "envelope.badge") { rooms.markUnread(room.id) } }
        Menu("Notifications", systemImage: "bell") {
            Button { rooms.setMode(room.id, nil, client: session.client) } label: { Label("Default", systemImage: room.mode == nil ? "checkmark" : "") }
            Button { rooms.setMode(room.id, .all, client: session.client) } label: { Label("All messages", systemImage: room.mode == .all ? "checkmark" : "") }
            Button { rooms.setMode(room.id, .mentions, client: session.client) } label: { Label("Mentions only", systemImage: room.mode == .mentions ? "checkmark" : "") }
            Button { rooms.setMode(room.id, .mute, client: session.client) } label: { Label("Mute", systemImage: room.mode == .mute ? "checkmark" : "") }
        }
        Button("Leave", systemImage: "rectangle.portrait.and.arrow.right", role: .destructive, action: onLeave)
    }
}

enum Format {
    static func listTime(_ d: Date) -> String {
        let cal = Calendar.current
        if cal.isDateInToday(d) { return d.formatted(date: .omitted, time: .shortened) }
        if cal.isDateInYesterday(d) { return "Yesterday" }
        if let days = cal.dateComponents([.day], from: d, to: .now).day, days < 7 { return d.formatted(.dateTime.weekday(.abbreviated)) }
        return d.formatted(.dateTime.day().month(.abbreviated))
    }

    static func time(_ d: Date) -> String { d.formatted(date: .omitted, time: .shortened) }

    static func day(_ d: Date) -> String {
        let cal = Calendar.current
        if cal.isDateInToday(d) { return "Today" }
        if cal.isDateInYesterday(d) { return "Yesterday" }
        return d.formatted(.dateTime.weekday(.wide).day().month(.wide))
    }
}
