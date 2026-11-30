import MatrixRustSDK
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
    @State private var query = ""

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
        NavigationStack {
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
                    if canEdit { Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle) }
                }
                .padding(16)
                .background(theme.sunken, in: .rect(cornerRadius: 26, style: .continuous))
                .foregroundStyle(theme.fg)
                .contentShape(.rect)
                if canEdit {
                    NavigationLink(value: Page.edit) { card }.buttonStyle(PressScale()).padding(.top, 8)
                } else {
                    card.padding(.top, 8)
                }
                // The chat's address, or in a DM who it's with: tap to copy.
                if let (address, icon) = room?.isDM == true ? room?.dmUserId.map({ ($0, "person") })
                    : room.flatMap({ rooms.room($0.id)?.canonicalAlias() }).map({ ($0, "number") }) {
                    Button { UIPasteboard.general.string = address; Haptics.tap(); toast("Copied") } label: {
                        HStack(spacing: 6) {
                            Text(address).lineLimit(1).truncationMode(.middle)
                            Image(systemName: "doc.on.doc").font(.system(size: 12))
                        }
                        .font(.ui(size: 14)).foregroundStyle(theme.subtle)
                        .padding(.horizontal, 16).frame(minHeight: 40).contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .accessibilityHint("Copies it")
                }

                SectionLabel("Notifications")
                SettingsGroup {
                    mode("Default", nil, room)
                    mode("All messages", .all, room)
                    mode("Mentions only", .mentions, room)
                    mode("Mute", .mute, room)
                }

                if can.joinRules || can.history || can.encryption {
                    SectionLabel("Settings")
                    SettingsGroup {
                        NavRow(title: "Access", icon: "lock", value: Page.access)
                    }
                }

                if room?.isDM != true {
                    SectionLabel(members.isEmpty ? "Members" : "Members · \(members.count)")
                    if members.count > 8 {
                        HStack(spacing: 8) {
                            Image(systemName: "magnifyingglass").foregroundStyle(theme.subtle)
                            TextField("Search members", text: $query).textInputAutocapitalization(.never).autocorrectionDisabled()
                        }
                        .font(.ui(size: 15.5))
                        .padding(.horizontal, 14).frame(minHeight: 42)
                        .background(theme.sunken, in: .capsule)
                        .padding(.bottom, 8)
                    }
                    LazyVStack(spacing: 0) {
                        ForEach(shownMembers) { m in
                            // Hairlines between people start where their names do, as in every group.
                            if m.id != shownMembers.first?.id { theme.line.frame(height: 0.5).padding(.leading, 64) }
                            memberRow(m)
                        }
                        if shownMembers.isEmpty, !query.isEmpty {
                            Text("No one here matches “\(query.trimmingCharacters(in: .whitespaces))”")
                                .font(.ui(size: 15)).foregroundStyle(theme.subtle)
                                .multilineTextAlignment(.center)
                                .frame(maxWidth: .infinity, minHeight: 58).padding(.horizontal, 16)
                        }
                    }
                    .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
                }

                SettingsGroup {
                    ActionRow(title: room?.isDM == true ? "Leave conversation" : "Leave", icon: "rectangle.portrait.and.arrow.right", danger: true) { confirmLeave = true }
                }
                .padding(.top, 24)
            }
            .toolbar(.hidden, for: .navigationBar)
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
        .confirmationDialog("Make \(promoting?.name ?? "them") an admin?", isPresented: Binding(get: { promoting != nil }, set: { if !$0 { promoting = nil } }), titleVisibility: .visible) {
            Button("Make admin") { if let m = promoting { setPower(m, 100) }; promoting = nil }
        } message: { Text("They’ll have the same power as you, so you won’t be able to undo it.") }
        .confirmationDialog("Ignore \(ignoring?.name ?? "them")?", isPresented: Binding(get: { ignoring != nil }, set: { if !$0 { ignoring = nil } }), titleVisibility: .visible) {
            Button("Ignore", role: .destructive) {
                if let m = ignoring {
                    Task { do { try await session.client?.ignoreUser(userId: m.id); Haptics.success(); toast("Ignored \(m.name)") } catch { Toasts.shared.error(error) } }
                }
                ignoring = nil
            }
        } message: { Text("You won’t see their messages or invites. Undo it in Settings → Security.") }
        .confirmationDialog("Leave \(room?.name ?? "this chat")?", isPresented: $confirmLeave, titleVisibility: .visible) {
            Button("Leave", role: .destructive) {
                Task {
                    try? await rooms.leave(roomId)
                    dismiss()
                    model.path = []
                }
            }
        }
    }

    private func memberRow(_ m: Member) -> some View {
        Menu {
            Section(m.id) {
                Button("Copy user ID", systemImage: "doc.on.doc") { UIPasteboard.general.string = m.id; Haptics.tap(); toast("Copied") }
                if can.roles, m.id != session.userId, m.power < can.myPower {
                    if m.power < 100, can.myPower >= 100 { Button("Make admin", systemImage: "crown") { promoting = m } }
                    if m.power != 50, can.myPower > 50 { Button("Make moderator", systemImage: "shield") { setPower(m, 50) } }
                    if m.power > 0 { Button("Make member", systemImage: "person") { setPower(m, 0) } }
                }
                if m.id != session.userId {
                    Button("Ignore", systemImage: "person.slash", role: .destructive) { ignoring = m }
                }
            }
        } label: {
            HStack(spacing: 12) {
                Avatar(url: m.avatarURL, name: m.name, id: m.id, size: 38, presenceOf: m.id)
                VStack(alignment: .leading, spacing: 1) {
                    Text(m.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                    if m.name != m.id { Text(m.id).font(.ui(size: 12.5)).foregroundStyle(theme.subtle).lineLimit(1) }
                }
                Spacer()
                if let role = m.role {
                    Text(role).font(.ui(size: 12, weight: .semibold)).foregroundStyle(theme.muted)
                        .padding(.horizontal, 8).frame(minHeight: 22).background(theme.active, in: .capsule)
                }
            }
            .padding(.horizontal, 14).frame(minHeight: 58)
            .contentShape(.rect)
        }
        .buttonStyle(PressRowStyle())
        .foregroundStyle(theme.fg)
    }

    private func mode(_ title: String, _ m: RoomSummary.Mode?, _ room: RoomSummary?) -> some View {
        Button { rooms.setMode(roomId, m, client: session.client); Haptics.selection() } label: {
            SettingsRow(title) {
                if room?.mode == m { Image(systemName: "checkmark").font(.system(size: 15, weight: .semibold)).foregroundStyle(theme.accent)
                    .transition(.scale(scale: 0.4).combined(with: .opacity)) }
            }
            // The tick moves to the new choice on a quick spring.
            .animation(.spring(duration: 0.28, bounce: 0.35), value: room?.mode == m)
        }
        .buttonStyle(PressRowStyle())
        .accessibilityAddTraits(room?.mode == m ? .isSelected : [])
    }

    private func setPower(_ m: Member, _ level: Int64) {
        guard let room = rooms.room(roomId) else { return }
        if let i = members.firstIndex(of: m) { members[i].power = level }
        Task {
            do { try await room.updatePowerLevelsForUsers(updates: [UserPowerLevelUpdate(userId: m.id, powerLevel: level)]); Haptics.success() }
            catch { Toasts.shared.error(error); members = await loadMembers() }
        }
    }

    private func load() async {
        members = await loadMembers()
        guard let room = rooms.room(roomId), let me = session.userId, let levels = try? await room.getPowerLevels() else { return }
        func check(_ t: StateEventType) -> Bool { (try? levels.canUserSendState(userId: me, stateEvent: t)) ?? false }
        can = Permissions(name: check(.roomName), topic: check(.roomTopic), avatar: check(.roomAvatar), joinRules: check(.roomJoinRules),
                          history: check(.roomHistoryVisibility), encryption: check(.roomEncryption) && rooms.summary(roomId)?.isEncrypted == false,
                          roles: check(.roomPowerLevels), myPower: members.first { $0.id == me }?.power ?? 0)
    }

    private func loadMembers() async -> [Member] {
        guard let room = rooms.room(roomId) else { return [] }
        return await Task.detached {
            guard let it = try? await room.members() else { return [] }
            var out: [Member] = []
            while let chunk = it.nextChunk(chunkSize: 200) {
                for m in chunk where m.membership == .join {
                    let power: Int64 = if case .value(let v) = m.powerLevel { v } else { 1000 }
                    out.append(Member(id: m.userId, name: m.displayName ?? m.userId, avatarURL: m.avatarUrl, power: power))
                }
            }
            return out.sorted { (-$0.power, $0.name.lowercased()) < (-$1.power, $1.name.lowercased()) }
        }.value
    }
}

/// A chat's name, topic and picture.
private struct EditRoomPage: View {
    let roomId: String
    let can: RoomInfoView.Permissions
    @Environment(Rooms.self) private var rooms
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
            Button { if can.avatar { pick = true } } label: {
                Avatar(url: room?.avatarURL, name: room?.name ?? "", id: room?.dmUserId ?? roomId, size: 96, square: room?.isSpace == true)
                    .overlay { if busy { Circle().fill(.black.opacity(0.35)); ProgressView().tint(.white) } }
                    .overlay(alignment: .bottomTrailing) {
                        if can.avatar {
                            Image(systemName: "camera.fill").font(.system(size: 13, weight: .semibold))
                                .frame(width: 32, height: 32).background(theme.fg, in: .circle).foregroundStyle(theme.main)
                                .overlay(Circle().stroke(theme.main, lineWidth: 3))
                        }
                    }
            }
            .buttonStyle(PressScale())
            .frame(maxWidth: .infinity)
            .padding(.vertical, 12)
            .accessibilityLabel("Change picture")

            if can.name {
                SectionLabel("Name")
                FieldBox(placeholder: "Name", text: $name)
            }
            if can.topic {
                SectionLabel("Topic")
                TextField("What it’s about", text: $topic, axis: .vertical)
                    .font(.ui(size: 16)).lineLimit(2...6)
                    .padding(16)
                    .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
            }
            Button(action: save) {
                ZStack { Text("Save").opacity(busy ? 0 : 1); if busy { ProgressView().tint(theme.accentFg) } }.frame(maxWidth: .infinity)
            }
            .buttonStyle(PillButton(prominent: true))
            .disabled(busy || (name == (room?.name ?? "") && topic == (room?.topic ?? "")))
            .padding(.top, 24)
        }
        .onAppear { name = room?.name ?? ""; topic = room?.topic ?? "" }
        .photosPicker(isPresented: $pick, selection: $item, matching: .images)
        .onChange(of: item) { _, i in if let i { item = nil; Task { await setAvatar(i) } } }
    }

    private func save() {
        guard let room = rooms.room(roomId) else { return }
        let summary = rooms.summary(roomId)
        busy = true
        Task {
            do {
                let n = name.trimmingCharacters(in: .whitespaces)
                if can.name, !n.isEmpty, n != summary?.name { try await room.setName(name: n) }
                let t = topic.trimmingCharacters(in: .whitespacesAndNewlines)
                if can.topic, t != (summary?.topic ?? "") { try await room.setTopic(topic: t) }
                rooms.refresh(roomId)
                Haptics.success()
                dismiss()
            } catch { Toasts.shared.error(error) }
            busy = false
        }
    }

    private func setAvatar(_ item: PhotosPickerItem) async {
        guard let room = rooms.room(roomId), let data = try? await item.loadTransferable(type: Data.self),
              let jpeg = ImageData.jpeg(data, maxSide: 800) else { return }
        busy = true
        defer { busy = false }
        do {
            let info = ImageInfo(height: UInt64(jpeg.size.height), width: UInt64(jpeg.size.width), mimetype: "image/jpeg", size: UInt64(jpeg.data.count),
                                 thumbnailInfo: nil, thumbnailSource: nil, blurhash: nil, isAnimated: nil)
            try await room.uploadAvatar(mimeType: "image/jpeg", data: jpeg.data, mediaInfo: info)
            rooms.refresh(roomId)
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
                SectionLabel("Who can join")
                SettingsGroup {
                    choice("Only people invited", "envelope", join == .invite) { setJoin(.invite) }
                    choice("Anyone can ask to join", "hand.raised", join == .knock) { setJoin(.knock) }
                    choice("Anyone", "globe", join == .open) { if join != .open { opening = .join } }
                }
            }
            if can.history {
                SectionLabel("Who can read the history")
                SettingsGroup {
                    choice("Members, since they joined", "person.badge.clock", history == .joined) { setHistory(.joined) }
                    choice("Members, since they were invited", "envelope.badge", history == .invited) { setHistory(.invited) }
                    choice("All members", "person.2", history == .shared) { setHistory(.shared) }
                    choice("Anyone", "eye", history == .world_readable) { if history != .world_readable { opening = .history } }
                }
                SectionFooter("A change applies to messages from now on.")
            }
            SectionLabel("Encryption")
            SettingsGroup {
                if rooms.summary(roomId)?.isEncrypted == true {
                    SettingsRow("End-to-end encrypted", icon: "lock.fill") { Image(systemName: "checkmark").foregroundStyle(theme.success) }
                } else if can.encryption {
                    ActionRow(title: "Turn on encryption", icon: "lock") { confirmEncrypt = true }
                } else {
                    SettingsRow("Not encrypted", icon: "lock.open")
                }
            }
            SectionFooter("Once on, encryption can’t be turned off.")
        }
        .task { await load() }
        .confirmationDialog(opening == .join ? "Let anyone join?" : "Let anyone read it?", isPresented: Binding(get: { opening != nil }, set: { if !$0 { opening = nil } }), titleVisibility: .visible, presenting: opening) { o in
            Button(o == .join ? "Let anyone join" : "Let anyone read") { o == .join ? setJoin(.open) : setHistory(.world_readable) }
        } message: { o in
            Text(o == .join ? "Anyone with the address can join without an invite." : "Anyone can read what’s said from now on, without joining.")
        }
        .confirmationDialog("Turn on encryption?", isPresented: $confirmEncrypt, titleVisibility: .visible) {
            Button("Turn on") {
                Task {
                    do { try await rooms.room(roomId)?.enableEncryption(); rooms.refresh(roomId); Haptics.success() } catch { Toasts.shared.error(error) }
                }
            }
        } message: { Text("It can’t be turned off again, and bridges and bots may stop working.") }
    }

    private func choice(_ title: String, _ icon: String, _ on: Bool, _ action: @escaping () -> Void) -> some View {
        Button { action(); Haptics.selection() } label: {
            SettingsRow(title, icon: icon) {
                if on { Image(systemName: "checkmark").font(.system(size: 15, weight: .semibold)).foregroundStyle(theme.accent)
                    .transition(.scale(scale: 0.4).combined(with: .opacity)) }
            }
            // The tick moves to the new choice on a quick spring.
            .animation(.spring(duration: 0.28, bounce: 0.35), value: on)
        }
        .buttonStyle(PressRowStyle())
        .accessibilityAddTraits(on ? .isSelected : [])
        .rowTextInset(icon: true)
    }

    private func load() async {
        if let info = try? await rooms.room(roomId)?.roomInfo() {
            join = switch info.joinRule {
            case .public?: .open
            case .knock?, .knockRestricted?: .knock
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
            do { try await rooms.room(roomId)?.updateJoinRules(newRule: j == .open ? .public : j == .knock ? .knock : .invite) }
            catch { join = old; Toasts.shared.error(error) }
        }
    }

    private func setHistory(_ h: History) {
        let old = history
        history = h
        let v: RoomHistoryVisibility = switch h { case .joined: .joined; case .invited: .invited; case .shared: .shared; case .world_readable: .worldReadable }
        Task {
            do { try await rooms.room(roomId)?.updateHistoryVisibility(visibility: v) } catch { history = old; Toasts.shared.error(error) }
        }
    }
}
