import MatrixRustSDK
import SwiftUI

nonisolated struct Member: Identifiable, Equatable, Sendable {
    var id: String
    var name: String
    var avatarURL: String?
    var admin: Bool
}

/// A room's details: who's in it, its notifications, and leaving.
struct RoomInfoView: View {
    let roomId: String
    @Environment(Rooms.self) private var rooms
    @Environment(Session.self) private var session
    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var members: [Member] = []
    @State private var confirmLeave = false

    var body: some View {
        let room = rooms.summary(roomId)
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                VStack(spacing: 10) {
                    Avatar(url: room?.avatarURL, name: room?.name ?? "", id: room?.dmUserId ?? roomId, size: 88)
                    Text(room?.name ?? "").font(.system(size: 22, weight: .bold)).tracking(-0.4).multilineTextAlignment(.center)
                    if let topic = room?.topic, !topic.isEmpty {
                        Text(topic).font(.system(size: 15)).foregroundStyle(theme.muted).multilineTextAlignment(.center)
                    }
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 24)

                SectionLabel("Notifications")
                SettingsGroup {
                    mode("Default", nil, room)
                    mode("All messages", .all, room)
                    mode("Mentions only", .mentions, room)
                    mode("Mute", .mute, room)
                }

                if room?.isDM != true {
                    SectionLabel(members.isEmpty ? "Members" : "Members · \(members.count)")
                    LazyVStack(spacing: 2) {
                        ForEach(members) { m in
                            HStack(spacing: 12) {
                                Avatar(url: m.avatarURL, name: m.name, id: m.id, size: 38)
                                VStack(alignment: .leading, spacing: 1) {
                                    Text(m.name).font(.system(size: 16, weight: .medium)).lineLimit(1)
                                    if m.name != m.id { Text(m.id).font(.system(size: 12.5)).foregroundStyle(theme.subtle).lineLimit(1) }
                                }
                                Spacer()
                                if m.admin { Text("Admin").font(.system(size: 12, weight: .medium)).foregroundStyle(theme.subtle) }
                            }
                            .padding(.horizontal, 9).frame(height: 54)
                        }
                    }
                }

                SettingsGroup {
                    Button { confirmLeave = true } label: {
                        SettingsRow("Leave") { Image(systemName: "rectangle.portrait.and.arrow.right") }.foregroundStyle(theme.danger)
                    }
                    .buttonStyle(.plain)
                }
                .padding(.top, 24)
            }
            .padding(.horizontal, 12)
            .padding(.bottom, 30)
        }
        .background(theme.main)
        .presentationDragIndicator(.visible)
        .task { members = await load() }
        .confirmationDialog("Leave \(room?.name ?? "this room")?", isPresented: $confirmLeave, titleVisibility: .visible) {
            Button("Leave", role: .destructive) {
                Task {
                    try? await rooms.leave(roomId)
                    dismiss()
                    model.path = []
                }
            }
        }
    }

    private func mode(_ title: String, _ m: RoomSummary.Mode?, _ room: RoomSummary?) -> some View {
        Button { rooms.setMode(roomId, m, client: session.client) } label: {
            SettingsRow(title) {
                if room?.mode == m { Image(systemName: "checkmark").font(.system(size: 15, weight: .semibold)).foregroundStyle(theme.accent) }
            }
        }
        .buttonStyle(.plain)
    }

    private func load() async -> [Member] {
        guard let room = rooms.room(roomId) else { return [] }
        return await Task.detached {
            guard let it = try? await room.members() else { return [] }
            var out: [Member] = []
            while let chunk = it.nextChunk(chunkSize: 200) {
                for m in chunk where m.membership == .join {
                    let admin: Bool = if case .value(let v) = m.powerLevel { v >= 100 } else { true }
                    out.append(Member(id: m.userId, name: m.displayName ?? m.userId, avatarURL: m.avatarUrl, admin: admin))
                }
            }
            return out.sorted { ($0.admin ? 0 : 1, $0.name.lowercased()) < ($1.admin ? 0 : 1, $1.name.lowercased()) }
        }.value
    }
}
