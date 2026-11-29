import MatrixRustSDK
import SwiftUI

/// Your account's notification rules, as the web app's Notifications section: the default for
/// group chats and DMs, what always notifies you, and keywords.
struct NotificationSettingsPage: View {
    enum Mode: Hashable { case all, mentions, off }

    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme

    @State private var loaded = false
    @State private var groups: Mode = .all
    @State private var dms: Mode = .all
    @State private var userMention = true
    @State private var roomMention = true
    @State private var invites = true
    @State private var calls = true
    @State private var keywords: [String] = []
    @State private var keyword = ""

    var body: some View {
        SettingsPage(title: "Notifications") {
            SectionLabel("By default")
            SettingsGroup {
                SettingsRow("Groups") { Segmented(options: Self.modes, selection: bind($groups) { set(.groups($0)) }) }
                SettingsRow("DMs") { Segmented(options: Self.modes, selection: bind($dms) { set(.dms($0)) }) }
            }
            SectionFooter("A chat’s own setting, from its details or a long press in the list, comes first.")

            SectionLabel("Notify me about")
            SettingsGroup {
                ToggleRow(title: "Mentions of me", icon: "at", isOn: bind($userMention) { set(.userMention($0)) })
                ToggleRow(title: "@room", icon: "megaphone", isOn: bind($roomMention) { set(.roomMention($0)) })
                ToggleRow(title: "Invites", icon: "envelope", isOn: bind($invites) { set(.invites($0)) })
                ToggleRow(title: "Calls", icon: "phone", isOn: bind($calls) { set(.calls($0)) })
            }

            SectionLabel("Keywords")
            SettingsGroup {
                ForEach(keywords, id: \.self) { k in
                    SettingsRow(k, icon: "text.magnifyingglass") {
                        Button { Task { await removeKeyword(k) } } label: {
                            Image(systemName: "minus.circle.fill").font(.system(size: 20)).foregroundStyle(theme.danger)
                                .frame(width: 44, height: 44).contentShape(.rect)
                        }
                        .buttonStyle(.plain)
                        .accessibilityLabel("Remove \(k)")
                    }
                }
                HStack(spacing: 12) {
                    // Lines up with the keywords above it, icon over icon and text over text.
                    Image(systemName: "plus").font(.system(size: 16, weight: .medium)).frame(width: 26).foregroundStyle(theme.subtle)
                        .accessibilityHidden(true)
                    TextField("Add a word that notifies you", text: $keyword)
                        .font(.ui(size: 16))
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .submitLabel(.done)
                        .onSubmit { Task { await addKeyword() } }
                    if !keyword.trimmingCharacters(in: .whitespaces).isEmpty {
                        Button("Add") { Task { await addKeyword() } }
                            .font(.ui(size: 15, weight: .semibold))
                            .foregroundStyle(theme.accent)
                            .frame(minWidth: 44, minHeight: 44)
                    }
                }
                .padding(.horizontal, 16)
                .frame(minHeight: 52)
                .rowTextInset(icon: true)
            }
            SectionFooter("These rules follow your account to every device you sign in on.")
        }
        .opacity(loaded ? 1 : 0.5)
        .animation(.easeOut(duration: 0.25), value: loaded)
        .disabled(!loaded)
        .task { await load() }
    }

    private static let modes: [(Mode, String)] = [(.all, "All"), (.mentions, "Mentions"), (.off, "Off")]

    /// A binding that saves when it's changed from here.
    private func bind<T>(_ b: Binding<T>, _ save: @escaping (T) -> Void) -> Binding<T> {
        Binding(get: { b.wrappedValue }, set: { b.wrappedValue = $0; save($0) })
    }

    private enum Change { case groups(Mode), dms(Mode), userMention(Bool), roomMention(Bool), invites(Bool), calls(Bool) }

    private static func sdk(_ m: Mode) -> RoomNotificationMode { switch m { case .all: .allMessages; case .mentions: .mentionsAndKeywordsOnly; case .off: .mute } }
    private static func mode(_ m: RoomNotificationMode) -> Mode { switch m { case .allMessages: .all; case .mute: .off; default: .mentions } }

    private func load() async {
        guard let client = session.client else { return }
        let n = await client.getNotificationSettings()
        groups = Self.mode(await n.getDefaultRoomNotificationMode(isEncrypted: false, isOneToOne: false))
        dms = Self.mode(await n.getDefaultRoomNotificationMode(isEncrypted: false, isOneToOne: true))
        userMention = (try? await n.isUserMentionEnabled()) ?? true
        roomMention = (try? await n.isRoomMentionEnabled()) ?? true
        invites = (try? await n.isInviteForMeEnabled()) ?? true
        calls = (try? await n.isCallEnabled()) ?? true
        await loadKeywords()
        loaded = true
    }

    private func loadKeywords() async {
        let rules = try? await API.call(session.client, "GET", "/_matrix/client/v3/pushrules/") as? [String: Any]
        let content = (rules?["global"] as? [String: Any])?["content"] as? [[String: Any]] ?? []
        keywords = content.filter { ($0["default"] as? Bool) != true }.compactMap { $0["pattern"] as? String }
    }

    private func set(_ change: Change) {
        guard let client = session.client else { return }
        Task {
            let n = await client.getNotificationSettings()
            do {
                switch change {
                case .groups(let m), .dms(let m):
                    let dm = if case .dms = change { true } else { false }
                    // The same default for encrypted and unencrypted rooms.
                    try await n.setDefaultRoomNotificationMode(isEncrypted: false, isOneToOne: dm, mode: Self.sdk(m))
                    try await n.setDefaultRoomNotificationMode(isEncrypted: true, isOneToOne: dm, mode: Self.sdk(m))
                case .userMention(let on): try await n.setUserMentionEnabled(enabled: on)
                case .roomMention(let on): try await n.setRoomMentionEnabled(enabled: on)
                case .invites(let on): try await n.setInviteForMeEnabled(enabled: on)
                case .calls(let on): try await n.setCallEnabled(enabled: on)
                }
            } catch {
                Toasts.shared.error(error)
                await load()
            }
        }
    }

    private func addKeyword() async {
        let k = keyword.trimmingCharacters(in: .whitespaces)
        guard !k.isEmpty, !keywords.contains(k) else { return }
        keyword = ""
        withAnimation(.snappy) { keywords.append(k) }
        do {
            _ = try await API.call(session.client, "PUT", "/_matrix/client/v3/pushrules/global/content/\(API.path(k))",
                                   ["pattern": k, "actions": ["notify", ["set_tweak": "sound", "value": "default"], ["set_tweak": "highlight"]]])
        } catch { Toasts.shared.error(error) }
        await loadKeywords()
    }

    private func removeKeyword(_ k: String) async {
        withAnimation(.snappy) { keywords.removeAll { $0 == k } }
        do { _ = try await API.call(session.client, "DELETE", "/_matrix/client/v3/pushrules/global/content/\(API.path(k))") } catch { Toasts.shared.error(error) }
        await loadKeywords()
    }
}
