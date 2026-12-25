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
            SettingsGroup("By default") {
                ChoiceRow(title: "Groups", options: Self.modes, selection: bind($groups) { set(.groups($0)) })
                ChoiceRow(title: "DMs", options: Self.modes, selection: bind($dms) { set(.dms($0)) })
            }

            SettingsGroup("Notify me about") {
                ToggleRow(title: "Mentions of me", isOn: bind($userMention) { set(.userMention($0)) })
                ToggleRow(title: "@room", isOn: bind($roomMention) { set(.roomMention($0)) })
                ToggleRow(title: "Invites", isOn: bind($invites) { set(.invites($0)) })
                ToggleRow(title: "Calls", isOn: bind($calls) { set(.calls($0)) })
            }

            SettingsGroup("Keywords") {
                // Swipe one away to remove it, as in any list.
                ForEach(keywords, id: \.self) { k in
                    SettingsRow(k, icon: "text-search")
                        .swipeActions {
                            Button("Remove", icon: "trash", role: .destructive) { Task { await removeKeyword(k) } }
                        }
                }
                HStack(spacing: 12) {
                    // Lines up with the keywords above it, icon over icon and text over text.
                    Image(icon: "plus").font(.system(size: 16, weight: .medium)).frame(width: 26).foregroundStyle(theme.subtle)
                        .accessibilityHidden(true)
                    TextField("Add a word that notifies you", text: $keyword, prompt: Text("Add a word that notifies you").foregroundStyle(theme.subtle))
                        .alignmentGuide(.listRowSeparatorLeading) { $0[.leading] }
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
                            .buttonStyle(.borderless)
                    }
                }
            }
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

    private static func wire(_ m: Mode) -> String { switch m { case .all: "all"; case .mentions: "mentions"; case .off: "mute" } }
    private static func mode(_ m: String?) -> Mode { switch m { case "all": .all; case "mute": .off; default: .mentions } }

    private func load() async {
        guard let client = session.client, let n = try? await client.call("notificationSettings") as? [String: Any] else { return }
        groups = Self.mode(n["groups"] as? String)
        dms = Self.mode(n["dms"] as? String)
        userMention = n["userMention"] as? Bool ?? true
        roomMention = n["roomMention"] as? Bool ?? true
        invites = n["invites"] as? Bool ?? true
        calls = n["calls"] as? Bool ?? true
        keywords = n["keywords"] as? [String] ?? []
        loaded = true
    }

    private func loadKeywords() async {
        guard let n = try? await session.client?.call("notificationSettings") as? [String: Any] else { return }
        keywords = n["keywords"] as? [String] ?? []
    }

    private func set(_ change: Change) {
        guard let client = session.client else { return }
        let (key, value): (String, Any) = switch change {
        case .groups(let m): ("groups", Self.wire(m))
        case .dms(let m): ("dms", Self.wire(m))
        case .userMention(let on): ("userMention", on)
        case .roomMention(let on): ("roomMention", on)
        case .invites(let on): ("invites", on)
        case .calls(let on): ("calls", on)
        }
        Task {
            do { try await client.call("setNotificationSetting", ["key": key, "value": value]) } catch {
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
        do { try await session.client?.call("setKeyword", ["keyword": k, "on": true]) } catch { Toasts.shared.error(error) }
        await loadKeywords()
    }

    private func removeKeyword(_ k: String) async {
        withAnimation(.snappy) { keywords.removeAll { $0 == k } }
        do { try await session.client?.call("setKeyword", ["keyword": k, "on": false]) } catch { Toasts.shared.error(error) }
        await loadKeywords()
    }
}
