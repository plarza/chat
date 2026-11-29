import MatrixRustSDK
import SwiftUI

/// Your settings, as the web app's account panel has them: a list of sections, each its own page.
/// The sheet's grabber closes it; there's no close button to reach for.
struct SettingsView: View {
    enum Page: Hashable { case account, notifications, chats, appearance, emoji, security, sessions }

    @Environment(Session.self) private var session
    @Environment(Appearance.self) private var appearance
    @Environment(Prefs.self) private var prefs
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var path: [Page] = []
    @State private var confirmSignOut = false

    var body: some View {
        NavigationStack(path: $path) {
            SettingsPage(title: "Settings") {
                NavigationLink(value: Page.account) { profile }
                    .buttonStyle(PressScale())

                SettingsGroup {
                    NavRow(title: "Notifications", icon: "bell", value: Page.notifications)
                    NavRow(title: "Chats", icon: "bubble.left.and.text.bubble.right", value: Page.chats)
                    NavRow(title: "Appearance", icon: "paintpalette", detail: appearance.mode.rawValue.capitalized, value: Page.appearance)
                    NavRow(title: "Emoji", icon: "smiley", value: Page.emoji)
                }
                .padding(.top, 20)

                SettingsGroup {
                    NavRow(title: "Security", icon: "checkmark.shield",
                           detail: session.verified == false ? "Not verified" : session.recovery == .incomplete ? "Key needed" : nil,
                           detailColor: theme.warning, value: Page.security)
                    NavRow(title: "Sessions", icon: "laptopcomputer.and.iphone", value: Page.sessions)
                }
                .padding(.top, 20)

                SettingsGroup {
                    ActionRow(title: "Sign out", icon: "rectangle.portrait.and.arrow.right", danger: true) { confirmSignOut = true }
                }
                .padding(.top, 20)

                Text("Chat \(Bundle.main.version)")
                    .font(.system(size: 12.5)).foregroundStyle(theme.subtle)
                    .frame(maxWidth: .infinity).padding(.top, 24)
            }
            .navigationDestination(for: Page.self) { page in
                switch page {
                case .account: AccountSettings()
                case .notifications: NotificationSettingsPage()
                case .chats: ChatsSettings()
                case .appearance: AppearanceSettings()
                case .emoji: EmojiSettings()
                case .security: SecuritySettings()
                case .sessions: SessionsSettings()
                }
            }
        }
        .tint(theme.fg)
        .toasts()
        .sheet(isPresented: Binding(get: { verification.showing }, set: { if !$0 { verification.cancel() } })) {
            VerificationSheet().themedSheet()
        }
        .presentationDragIndicator(.visible)
        .confirmationDialog("Sign out?", isPresented: $confirmSignOut, titleVisibility: .visible) {
            Button("Sign out", role: .destructive) { Task { dismiss(); await session.signOut() } }
        } message: {
            Text("Messages in encrypted rooms need your recovery key or another device to read again.")
        }
    }

    private var profile: some View {
        HStack(spacing: 14) {
            Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 60)
            VStack(alignment: .leading, spacing: 3) {
                Text(session.displayName ?? session.userId ?? "").font(.system(size: 19, weight: .semibold)).tracking(-0.3).lineLimit(1)
                Text(session.userId ?? "").font(.system(size: 14)).foregroundStyle(theme.subtle).lineLimit(1)
            }
            Spacer(minLength: 8)
            Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
        }
        .padding(16)
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
        .contentShape(.rect)
        .foregroundStyle(theme.fg)
    }
}

/// Cards shrink a touch while pressed.
struct PressScale: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 0.98 : 1)
            .opacity(configuration.isPressed ? 0.85 : 1)
            .animation(.snappy(duration: 0.15), value: configuration.isPressed)
    }
}

extension Bundle {
    var version: String {
        let v = infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.0"
        let b = infoDictionary?["CFBundleVersion"] as? String ?? ""
        return b.isEmpty || b == "1" ? v : "\(v) (\(b))"
    }
}

/// Mode, accent, how messages show, bubble colours and the themes, as the web app's Appearance.
struct AppearanceSettings: View {
    @Environment(Appearance.self) private var appearance

    var body: some View {
        @Bindable var appearance = appearance
        SettingsPage(title: "Appearance") {
            SettingsGroup {
                SettingsRow("Mode") {
                    Segmented(options: Appearance.Mode.allCases.map { ($0, $0.rawValue.capitalized) }, selection: $appearance.mode)
                }
                SettingsRow("Messages") {
                    Segmented(options: [(Appearance.Layout.bubbles, "Bubbles"), (.rows, "Rows")], selection: $appearance.layout)
                }
            }
            SettingsGroup {
                PickerRow(title: "Accent", value: $appearance.accent)
                if appearance.layout == .bubbles {
                    PickerRow(title: "Your bubbles", value: $appearance.bubbleMine, bubble: .mine)
                    PickerRow(title: "Everyone else’s", value: $appearance.bubbleTheirs, bubble: .theirs)
                }
            }
            .padding(.top, 20)
            SectionLabel("App icon")
            AppIconPicker()
            SectionLabel("Light theme")
            ThemeGrid(themes: Theme.light, selected: $appearance.lightTheme)
            SectionLabel("Dark theme")
            ThemeGrid(themes: Theme.dark, selected: $appearance.darkTheme)
        }
    }
}

/// The Home Screen icon: the app's own, or one of the alternates (Resources/Icons).
struct AppIconPicker: View {
    struct Choice: Identifiable { let id: String?; let name: String; let preview: String }
    static let choices: [Choice] = [
        Choice(id: nil, name: "Chat", preview: "Icons/AppIcon"),
        Choice(id: "Federation", name: "Federation", preview: "Icons/Federation"),
        Choice(id: "DotMatrix", name: "Dot Matrix", preview: "Icons/DotMatrix"),
        Choice(id: "Lattice", name: "Lattice", preview: "Icons/Lattice"),
        Choice(id: "Smile", name: "Smile", preview: "Icons/Smile"),
        Choice(id: "Pinwheel", name: "Pinwheel", preview: "Icons/Pinwheel"),
    ]

    @Environment(\.theme) private var theme
    @State private var current = UIApplication.shared.alternateIconName

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 3), spacing: 16) {
            ForEach(Self.choices, id: \.name) { c in
                let on = current == c.id
                Button { pick(c.id) } label: {
                    VStack(spacing: 7) {
                        Image(c.preview).resizable().aspectRatio(1, contentMode: .fit)
                            .frame(width: 72, height: 72)
                            .padding(4)
                            .overlay(RoundedRectangle(cornerRadius: 24, style: .continuous).stroke(on ? theme.fg : .clear, lineWidth: 2.5))
                        Text(c.name).font(.system(size: 12.5, weight: on ? .semibold : .regular))
                            .foregroundStyle(on ? theme.fg : theme.muted)
                    }
                    .frame(maxWidth: .infinity)
                    .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .accessibilityLabel("\(c.name) icon")
                .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
        .padding(.vertical, 16)
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
    }

    private func pick(_ id: String?) {
        guard id != current, UIApplication.shared.supportsAlternateIcons else { return }
        let old = current
        current = id
        Haptics.selection()
        UIApplication.shared.setAlternateIconName(id) { error in
            if let error { Task { @MainActor in current = old; Toasts.shared.error(error) } }
        }
    }
}
