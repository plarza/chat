import PhotosUI
import SwiftUI

nonisolated struct Member: Identifiable, Equatable, Sendable {
    var id: String
    var name: String
    var avatarURL: String?
    var power: Int64

    var role: String? { power >= 100 ? "Admin" : power >= 50 ? "Moderator" : nil }
}

/// A chat's details and settings, as the web app's room settings: notifications, its name,
/// topic and picture, who can join and read it, people's roles, and leaving.
struct RoomInfoView: View {
    let roomId: String
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var members: [Member] = []
    @State private var can = Permissions()
    @State private var confirmLeave = false
    @State private var ignoring: Member?
    /// Making someone an admin as one yourself can't be undone: asks first.
    @State private var promoting: Member?
    /// Someone about to be taken out of the chat, or kept out of it.
    @State private var removing: (member: Member, ban: Bool)?
    @State private var adding = false
    @State private var allowed: Wire.Permissions?
    @State private var query = ""
    @State private var path: [Page] = []

    enum Page: Hashable { case edit, access }

    struct Permissions: Equatable {
        var name = false, topic = false, avatar = false, joinRules = false, history = false, encryption = false, roles = false
        var myPower: Int64 = 0
        var any: Bool { name || topic || avatar || joinRules || history || encryption }
    }

    private var shownMembers: [Member] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        return q.isEmpty ? members : members.filter { $0.name.lowercased().contains(q) || $0.id.lowercased().contains(q) }
    }

    var body: some View {
        let room = rooms.summary(roomId)
        NavigationStack(path: $path) {
            SettingsPage(title: "") {
                // The chat as a card, like you at the top of your settings: its picture, name and
                // topic, which it opens to change when you can.
                let canEdit = can.name || can.topic || can.avatar
                let card = HStack(spacing: 14) {
                    Avatar(url: room?.avatarURL, name: room?.name ?? "", id: room?.dmUserId ?? roomId, size: 60, square: room?.isSpace == true, presenceOf: room?.isDM == true ? room?.dmUserId : nil)
                    VStack(alignment: .leading, spacing: 3) {
                        Text(room?.name ?? "").font(.ui(size: 21, weight: .bold)).tracking(-0.5).lineLimit(1)
                        if let topic = room?.topic, !topic.isEmpty {
                            Text(topic).font(.ui(size: 14.5)).foregroundStyle(theme.subtle).lineLimit(2)
                        }
                    }
                    Spacer(minLength: 8)
                }
                .foregroundStyle(theme.fg)
                .contentShape(.rect)
                let address = room?.isDM == true ? room?.dmUserId : room?.alias
                // Under it, the chat's address, or in a DM who it's with: tap to copy.
                Section {
                    // A row of the form's own: its insets, and its chevron where every row's is.
                    Group {
                        if canEdit {
                            NavigationLink(value: Page.edit) { card }
                        } else {
                            card
                        }
                    }
                    .listRowInsets(EdgeInsets(top: 16, leading: Spacing.rowText, bottom: 16, trailing: Spacing.rowText))
                    .listRowBackground(theme.sunken)
                } footer: {
                    if let address {
                        Button { UIPasteboard.general.string = address; Haptics.tap(); toast("Copied") } label: {
                            HStack(spacing: 6) {
                                Text(address).lineLimit(1).truncationMode(.middle)
                                Image(icon: "copy").font(.system(size: 12))
                            }
                            .font(.ui(size: 14)).foregroundStyle(theme.subtle)
                            .frame(minHeight: 32).contentShape(.rect)
                        }
                        .buttonStyle(.plain)
                        // Said as what it does; the ID itself is its value, not its name.
                        .accessibilityLabel("Copy address")
                        .accessibilityValue(address)
                    }
                }

                SettingsGroup("Notifications") {
                    // The system's list of choices, the chosen one ticked.
                    Picker("Notifications", selection: Binding(get: { room?.mode }, set: { rooms.setMode(roomId, $0); Haptics.selection() })) {
                        Text("Default").tag(RoomSummary.Mode?.none)
                        Text("All messages").tag(RoomSummary.Mode?.some(.all))
                        Text("Mentions only").tag(RoomSummary.Mode?.some(.mentions))
                        Text("Mute").tag(RoomSummary.Mode?.some(.mute))
                    }
                    .pickerStyle(.inline)
                    .labelsHidden()
                }

                if can.joinRules || can.history || can.encryption {
                    SettingsGroup("Settings") {
                        NavRow(title: "Access", icon: "lock", value: Page.access)
                    }
                }

                if room?.isDM != true {
                    SettingsGroup(members.isEmpty ? "Members" : "Members · \(members.count)") {
                        if members.count > 8 {
                            Label { TextField("Search members", text: $query, prompt: Text("Search members").foregroundStyle(theme.subtle)).textInputAutocapitalization(.never).autocorrectionDisabled() } icon: { Image(icon: "search") }
                                .labelStyle(RowLabel())
                        }
                        if allowed?.canInvite == true, query.isEmpty { ActionRow(title: "Add people", icon: "user-plus") { adding = true } }
                        ForEach(shownMembers) { m in memberRow(m) }
                        if shownMembers.isEmpty, !query.isEmpty {
                            Text("No one here matches “\(query.trimmingCharacters(in: .whitespaces))”")
                                .font(.ui(size: 15)).foregroundStyle(theme.subtle)
                                .multilineTextAlignment(.center)
                                .frame(maxWidth: .infinity, minHeight: 44)
                        }
                    }
                }

                SettingsGroup {
                    ActionRow(title: room?.isDM == true ? "Leave conversation" : "Leave", icon: "log-out", danger: true) { confirmLeave = true }
                }
            }
            .sheetRoot(deeper: !path.isEmpty)
            .navigationDestination(for: Page.self) { page in
                switch page {
                case .edit: EditRoomPage(roomId: roomId, can: can)
                case .access: AccessPage(roomId: roomId, can: can)
                }
            }
        }
        .tint(theme.fg)
        .toasts()
        .presentationDragIndicator(.visible)
        .task { await load() }
        .sheet(isPresented: $adding, onDismiss: { Task { members = await loadMembers() } }) { NewChat(room: roomId, here: Set(members.map(\.id))).themedSheet() }
        .confirmationDialog(removing.map { "\($0.ban ? "Ban" : "Remove") \($0.member.name)?" } ?? "", isPresented: Binding(get: { removing != nil }, set: { if !$0 { removing = nil } }), titleVisibility: .visible) {
            Button(removing?.ban == true ? "Ban" : "Remove", role: .destructive) {
                if let (m, ban) = removing {
                    Task {
                        do { try await session.client?.call(ban ? "ban" : "kick", ["roomId": roomId, "userId": m.id]); Haptics.success(); withAnimation { members.removeAll { $0.id == m.id } } } catch { Toasts.shared.error(error) }
                    }
                }
                removing = nil
            }
            Button("Cancel", role: .cancel) {}
        } message: { Text(removing?.ban == true ? "They’re removed and can’t come back until unbanned." : "They can come back if the room lets them.") }
        .confirmationDialog("Make \(promoting?.name ?? "them") an admin?", isPresented: Binding(get: { promoting != nil }, set: { if !$0 { promoting = nil } }), titleVisibility: .visible) {
            Button("Make admin") { if let m = promoting { setPower(m, 100) }; promoting = nil }
            Button("Cancel", role: .cancel) {}
        } message: { Text("They’ll have the same power as you, so you won’t be able to undo it.") }
        .confirmationDialog("Ignore \(ignoring?.name ?? "them")?", isPresented: Binding(get: { ignoring != nil }, set: { if !$0 { ignoring = nil } }), titleVisibility: .visible) {
            Button("Ignore", role: .destructive) {
                if let m = ignoring {
                    Task { do { try await session.client?.call("ignoreUser", m.id); Haptics.success(); toast("Ignored \(m.name)") } catch { Toasts.shared.error(error) } }
                }
                ignoring = nil
            }
            Button("Cancel", role: .cancel) {}
        } message: { Text("You won’t see their messages or invites. Undo it in Settings → Security.") }
        .confirmationDialog("Leave \(room?.name ?? "this chat")?", isPresented: $confirmLeave, titleVisibility: .visible) {
            Button("Leave", role: .destructive) {
                Task {
                    try? await rooms.leave(roomId)
                    dismiss()
                    model.path = []
                }
            }
            Button("Cancel", role: .cancel) {}
        }
    }

    private func memberRow(_ m: Member) -> some View {
        Menu {
            Section(m.id) {
                if m.id != session.userId { Button("Message", icon: "message-circle") { message(m) } }
                Button("Copy user ID", icon: "copy") { UIPasteboard.general.string = m.id; Haptics.tap(); toast("Copied") }
                if can.roles, m.id != session.userId, m.power < can.myPower {
                    if m.power < 100, can.myPower >= 100 { Button("Make admin", icon: "crown") { promoting = m } }
                    if m.power != 50, can.myPower > 50 { Button("Make moderator", icon: "shield") { setPower(m, 50) } }
                    if m.power > 0 { Button("Make member", icon: "user") { setPower(m, 0) } }
                }
                if m.id != session.userId {
                    Button("Ignore", icon: "user-x", role: .destructive) { ignoring = m }
                    if m.power < can.myPower {
                        if allowed?.canKick == true { Button("Remove from chat", icon: "log-out", role: .destructive) { removing = (m, false) } }
                        if allowed?.canBan == true { Button("Ban", icon: "ban", role: .destructive) { removing = (m, true) } }
                    }
                }
            }
        } label: {
            HStack(spacing: 12) {
                Avatar(url: m.avatarURL, name: m.name, id: m.id, size: 38, presenceOf: m.id)
                VStack(alignment: .leading, spacing: 1) {
                    Text(m.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                        .alignmentGuide(.listRowSeparatorLeading) { $0[.leading] }
                    if m.name != m.id { Text(m.id).font(.ui(size: 12.5)).foregroundStyle(theme.subtle).lineLimit(1) }
                }
                Spacer()
                if let role = m.role {
                    Text(role).font(.ui(size: 12, weight: .semibold)).foregroundStyle(theme.muted)
                        .padding(.horizontal, 8).frame(minHeight: 22).background(theme.active, in: .capsule)
                }
            }
            .frame(minHeight: 50)
            .contentShape(.rect)
        }
        .foregroundStyle(theme.fg)
    }

    /// To the chat with them, which begins if there's none.
    private func message(_ m: Member) {
        Task {
            do {
                var room = try await session.client?.call("dmRoom", m.id) as? String
                if room == nil { room = try await session.client?.call("createRoom", ["isPublic": false, "encrypted": true, "invite": [m.id], "isDm": true] as [String: Any]) as? String }
                if let room { dismiss(); model.open(room) }
            } catch { Toasts.shared.error(error) }
        }
    }

    private var levelsPath: String { "/_matrix/client/v3/rooms/\(API.path(roomId))/state/m.room.power_levels/" }

    private func setPower(_ m: Member, _ level: Int64) {
        if let i = members.firstIndex(of: m) { members[i].power = level }
        let client = session.client
        let path = levelsPath
        Task {
            do {
                var pl = (try await API.call(client, "GET", path) as? [String: Any]) ?? [:]
                var users = pl["users"] as? [String: Any] ?? [:]
                users[m.id] = level
                pl["users"] = users
                _ = try await API.call(client, "PUT", path, pl)
                Haptics.success()
            } catch { Toasts.shared.error(error); members = await loadMembers() }
        }
    }

    private func load() async {
        members = await loadMembers()
        allowed = try? await session.client?.call("permissions", roomId, as: Wire.Permissions.self)
        guard let me = session.userId, let pl = try? await API.call(session.client, "GET", levelsPath) as? [String: Any] else { return }
        let mine = Int64((pl["users"] as? [String: Any])?[me] as? Int ?? pl["users_default"] as? Int ?? 0)
        func check(_ type: String) -> Bool { mine >= Int64((pl["events"] as? [String: Any])?[type] as? Int ?? pl["state_default"] as? Int ?? 50) }
        can = Permissions(name: check("m.room.name"), topic: check("m.room.topic"), avatar: check("m.room.avatar"), joinRules: check("m.room.join_rules"),
                          history: check("m.room.history_visibility"), encryption: check("m.room.encryption") && rooms.summary(roomId)?.isEncrypted == false,
                          roles: check("m.room.power_levels"), myPower: mine)
    }

    private func loadMembers() async -> [Member] {
        guard let list = try? await session.client?.members(roomId) else { return [] }
        return list.filter { $0.membership == "join" }
            .map { Member(id: $0.userId, name: $0.displayName ?? $0.userId, avatarURL: $0.avatarUrl, power: Int64($0.powerLevel)) }
            .sorted { (-$0.power, $0.name.lowercased()) < (-$1.power, $1.name.lowercased()) }
    }
}

/// A chat's name, topic and picture.
private struct EditRoomPage: View {
    let roomId: String
    let can: RoomInfoView.Permissions
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var name = ""
    @State private var topic = ""
    @State private var busy = false
    @State private var pick = false
    @State private var item: PhotosPickerItem?

    var body: some View {
        let room = rooms.summary(roomId)
        SettingsPage(title: "Edit") {
            SettingsCard(surface: false) {
            Button { if can.avatar { pick = true } } label: {
                Avatar(url: room?.avatarURL, name: room?.name ?? "", id: room?.dmUserId ?? roomId, size: 96, square: room?.isSpace == true)
                    .overlay { if busy { Circle().fill(.black.opacity(0.35)); ProgressView().tint(.white) } }
                    .overlay(alignment: .bottomTrailing) {
                        if can.avatar {
                            Image(icon: "camera").font(.system(size: 13, weight: .semibold))
                                .frame(width: 32, height: 32).foregroundStyle(theme.fg)
                                .glassEffect(.regular.interactive(), in: .circle)
                        }
                    }
            }
            .buttonStyle(PressScale())
            .frame(maxWidth: .infinity)
            .padding(.vertical, 12)
            .accessibilityLabel("Change picture")
            }

            if can.name {
                SettingsGroup("Name") { FieldBox(placeholder: "Name", text: $name) }
            }
            if can.topic {
                SettingsGroup("Topic") {
                    TextField("What it’s about", text: $topic, prompt: Text("What it’s about").foregroundStyle(theme.subtle), axis: .vertical).lineLimit(2...6)
                }
            }
        }
        // Save where the system puts it: the toolbar's confirm button.
        .toolbar {
            ToolbarItem(placement: .confirmationAction) {
                let unchanged = name == (room?.name ?? "") && topic == (room?.topic ?? "")
                Button(action: save) {
                    if busy { ProgressView() } else { Text("Save").foregroundStyle(unchanged ? theme.subtle : theme.fg) }
                }
                .disabled(busy || unchanged)
            }
        }
        .onAppear { name = room?.name ?? ""; topic = room?.topic ?? "" }
        .photosPicker(isPresented: $pick, selection: $item, matching: .images)
        .onChange(of: item) { _, i in if let i { item = nil; Task { await setAvatar(i) } } }
    }

    private func save() {
        guard let client = session.client else { return }
        let summary = rooms.summary(roomId)
        busy = true
        Task {
            do {
                let n = name.trimmingCharacters(in: .whitespaces)
                if can.name, !n.isEmpty, n != summary?.name { try await client.call("setRoomName", ["roomId": roomId, "name": n]) }
                let t = topic.trimmingCharacters(in: .whitespacesAndNewlines)
                if can.topic, t != (summary?.topic ?? "") { try await client.call("setRoomTopic", ["roomId": roomId, "topic": t]) }
                Haptics.success()
                dismiss()
            } catch { Toasts.shared.error(error) }
            busy = false
        }
    }

    private func setAvatar(_ item: PhotosPickerItem) async {
        guard let client = session.client, let data = try? await item.loadTransferable(type: Data.self),
              let small = ImageEncoding.encode(data, maxSide: ImageEncoding.avatarSide) else { return }
        busy = true
        defer { busy = false }
        do {
            let mime = small.format.mimetype
            let url = try await client.upload(small.data, mimetype: mime)
            let info: [String: Any] = ["w": Int(small.size.width), "h": Int(small.size.height), "mimetype": mime, "size": small.data.count]
            try await client.api("PUT", "/_matrix/client/v3/rooms/\(API.path(roomId))/state/m.room.avatar/", ["url": url, "info": info])
            Haptics.success()
        } catch { Toasts.shared.error(error) }
    }
}

/// Who can join a chat, who can read its history, and encryption.
private struct AccessPage: View {
    enum Join: Hashable { case invite, knock, open }
    enum History: String, Hashable { case joined, invited, shared, world_readable }

    let roomId: String
    let can: RoomInfoView.Permissions
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var join: Join?
    @State private var history: History?
    @State private var confirmEncrypt = false
    /// Opening a chat to anyone, which asks first.
    @State private var opening: Opening?
    enum Opening: Identifiable { case join, history; var id: Self { self } }

    var body: some View {
        SettingsPage(title: "Access") {
            if can.joinRules {
                SettingsGroup("Who can join") {
                    // Anyone asks first, so the choice only moves once you've said yes.
                    Picker("Who can join", selection: Binding(get: { join }, set: { j in
                        guard let j else { return }
                        Haptics.selection()
                        if j == .open { opening = .join } else { setJoin(j) }
                    })) {
                        Label("Only people invited", icon: "mail").tag(Join?.some(.invite))
                        Label("Anyone can ask to join", icon: "hand").tag(Join?.some(.knock))
                        Label("Anyone", icon: "globe").tag(Join?.some(.open))
                    }
                    .pickerStyle(.inline)
                    .labelsHidden()
                    .labelStyle(RowLabel())
                }
            }
            if can.history {
                SettingsGroup("Who can read the history") {
                    Picker("Who can read the history", selection: Binding(get: { history }, set: { h in
                        guard let h else { return }
                        Haptics.selection()
                        if h == .world_readable { opening = .history } else { setHistory(h) }
                    })) {
                        Label("Members, since they joined", icon: "user-round-check").tag(History?.some(.joined))
                        Label("Members, since they were invited", icon: "mail-plus").tag(History?.some(.invited))
                        Label("All members", icon: "users").tag(History?.some(.shared))
                        Label("Anyone", icon: "eye").tag(History?.some(.world_readable))
                    }
                    .pickerStyle(.inline)
                    .labelsHidden()
                    .labelStyle(RowLabel())
                }
            }
            SettingsGroup("Encryption") {
                if rooms.summary(roomId)?.isEncrypted == true {
                    SettingsRow("End-to-end encrypted", icon: "lock") { Image(icon: "check").foregroundStyle(theme.success) }
                } else if can.encryption {
                    ActionRow(title: "Turn on encryption", icon: "lock") { confirmEncrypt = true }
                } else {
                    SettingsRow("Not encrypted", icon: "lock-open")
                }
            }
        }
        .task { await load() }
        .confirmationDialog(opening == .join ? "Let anyone join?" : "Let anyone read it?", isPresented: Binding(get: { opening != nil }, set: { if !$0 { opening = nil } }), titleVisibility: .visible, presenting: opening) { o in
            Button(o == .join ? "Let anyone join" : "Let anyone read") { o == .join ? setJoin(.open) : setHistory(.world_readable) }
            Button("Cancel", role: .cancel) {}
        } message: { o in
            Text(o == .join ? "Anyone with the address can join without an invite." : "Anyone can read what’s said from now on, without joining.")
        }
        .confirmationDialog("Turn on encryption?", isPresented: $confirmEncrypt, titleVisibility: .visible) {
            Button("Turn on") {
                Task {
                    do { try await state("m.room.encryption", ["algorithm": "m.megolm.v1.aes-sha2"]); Haptics.success() } catch { Toasts.shared.error(error) }
                }
            }
            Button("Cancel", role: .cancel) {}
        } message: { Text("It can’t be turned off again, and bridges and bots may stop working.") }
    }

    /// Sets the room's state event of `type`.
    private func state(_ type: String, _ content: [String: Any]) async throws {
        _ = try await API.call(session.client, "PUT", "/_matrix/client/v3/rooms/\(API.path(roomId))/state/\(type)/", content)
    }

    private func load() async {
        if let j = try? await API.call(session.client, "GET", "/_matrix/client/v3/rooms/\(API.path(roomId))/state/m.room.join_rules/") as? [String: Any] {
            join = switch j["join_rule"] as? String {
            case "public": .open
            case "knock", "knock_restricted": .knock
            default: .invite
            }
        }
        if let h = try? await API.call(session.client, "GET", "/_matrix/client/v3/rooms/\(API.path(roomId))/state/m.room.history_visibility/") as? [String: Any],
           let v = h["history_visibility"] as? String {
            history = History(rawValue: v)
        }
    }

    private func setJoin(_ j: Join) {
        let old = join
        join = j
        Task {
            do { try await state("m.room.join_rules", ["join_rule": j == .open ? "public" : j == .knock ? "knock" : "invite"]) }
            catch { join = old; Toasts.shared.error(error) }
        }
    }

    private func setHistory(_ h: History) {
        let old = history
        history = h
        Task {
            do { try await state("m.room.history_visibility", ["history_visibility": h.rawValue]) } catch { history = old; Toasts.shared.error(error) }
        }
    }
}
