import MatrixRustSDK
import SwiftUI

/// Your settings, as the web app's account panel has them: a list of sections, each its own page.
/// The sheet's grabber closes it; there's no close button to reach for.
struct SettingsView: View {
    enum Page: Hashable { case account, notifications, appearance, emoji, security, sessions, gestures, appIcon }

    @Environment(Session.self) private var session
    @Environment(Appearance.self) private var appearance
    @Environment(Prefs.self) private var prefs
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var path: [Page] = []
    @State private var confirmSignOut = false
    @State private var banner: String?

    var body: some View {
        NavigationStack(path: $path) {
            SettingsPage(title: "Settings") {
                NavigationLink(value: Page.account) { profile }
                    .buttonStyle(PressScale())

                // Every page in one block, in the web app's order.
                SettingsGroup {
                    NavRow(title: "Notifications", icon: "bell", value: Page.notifications)
                    NavRow(title: "Appearance", icon: "paintpalette", detail: appearance.mode.rawValue.capitalized, value: Page.appearance)
                    NavRow(title: "Emoji", icon: "face.smiling", value: Page.emoji)
                    NavRow(title: "Security", icon: "checkmark.shield",
                           detail: session.verified == false ? "Not verified" : session.recovery == .incomplete ? "Key needed" : nil,
                           detailColor: theme.warning, value: Page.security)
                    NavRow(title: "Sessions", icon: "laptopcomputer.and.iphone", value: Page.sessions)
                    // This phone's own, as the web app's Keyboard is the computer's.
                    NavRow(title: "Gestures", icon: "hand.draw", value: Page.gestures)
                    NavRow(title: "App icon", icon: "app.badge", value: Page.appIcon)
                    ActionRow(title: "Sign out", icon: "rectangle.portrait.and.arrow.right", danger: true) { confirmSignOut = true }
                }
                .padding(.top, 20)

                Text("Chat \(Bundle.main.version)")
                    .font(.ui(size: 12.5)).foregroundStyle(theme.subtle)
                    .frame(maxWidth: .infinity).padding(.top, 24)
            }
            .navigationDestination(for: Page.self) { page in
                switch page {
                case .account: AccountSettings()
                case .notifications: NotificationSettingsPage()
                case .appearance: AppearanceSettings()
                case .emoji: EmojiSettings()
                case .security: SecuritySettings()
                case .sessions: SessionsSettings()
                case .gestures: GestureSettings()
                case .appIcon: SettingsPage(title: "App icon") { AppIconPicker().padding(.top, 16) }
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

    /// You, as others see you: your banner if you've set one, picture and name. Opens Account.
    private var profile: some View {
        VStack(alignment: .leading, spacing: 0) {
            if let banner {
                RemoteImage(mxc: banner, size: 600) { theme.raised }.frame(height: 72).frame(maxWidth: .infinity).clipped()
            }
            HStack(spacing: 14) {
                Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 60)
                    .padding(banner == nil ? 0 : 4)
                    .background(banner == nil ? .clear : theme.sunken, in: .circle)
                    .padding(.top, banner == nil ? 0 : -32)
                    .padding(.leading, banner == nil ? 0 : -4)
                VStack(alignment: .leading, spacing: 3) {
                    Text(session.displayName ?? session.userId ?? "").font(.ui(size: 21, weight: .bold)).tracking(-0.5).lineLimit(1)
                    Text(session.userId ?? "").font(.ui(size: 14.5)).foregroundStyle(theme.subtle).lineLimit(1)
                }
                Spacer(minLength: 8)
                Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
            }
            .padding(16)
            .padding(.top, banner == nil ? 0 : -16)
        }
        .background(theme.sunken)
        .clipShape(.rect(cornerRadius: 26, style: .continuous))
        .contentShape(.rect)
        .foregroundStyle(theme.fg)
        .task(id: session.userId) {
            guard let client = session.client, let me = session.userId else { return }
            let profile = try? await API.call(client, "GET", "/_matrix/client/v3/profile/\(API.path(me))") as? [String: Any]
            banner = profile?[ProfileField.banner] as? String
        }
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

/// How chats look, as the web app's Appearance: the preview at the top, staying there while the
/// choices scroll under it, then mode, layout, colours, themes and what the timeline shows.
struct AppearanceSettings: View {
    @Environment(Appearance.self) private var appearance
    @Environment(Prefs.self) private var prefs
    @Environment(\.theme) private var theme

    var body: some View {
        @Bindable var appearance = appearance
        @Bindable var prefs = prefs
        // The theme's own colours, before any choice: what each picker's Default gives.
        let base = Theme.find(theme.id, dark: theme.dark)
        SettingsPage(title: "Appearance") {
            AppearancePreview()
        } content: {
            SettingsGroup {
                SettingsRow("Mode") {
                    Segmented(options: Appearance.Mode.allCases.map { ($0, $0.rawValue.capitalized) }, selection: $appearance.mode)
                }
                SettingsRow("Messages") {
                    Segmented(options: [(Appearance.Layout.bubbles, "Bubbles"), (.rows, "Rows")], selection: $appearance.layout)
                }
            }
            ColorChoice(title: "Accent", value: choice(appearance.accent), fallback: base.accent) { appearance.accent = $0 ?? "theme" }
            if appearance.layout == .bubbles {
                ColorChoice(title: "Your bubbles", value: choice(appearance.bubbleMine), fallback: base.mine) { appearance.bubbleMine = $0 ?? "theme" }
                ColorChoice(title: "Everyone else’s", value: choice(appearance.bubbleTheirs), fallback: base.raised) { appearance.bubbleTheirs = $0 ?? "theme" }
            }
            SectionLabel("Light")
            ThemeGrid(themes: Theme.light, selected: $appearance.lightTheme)
            SectionLabel("Dark")
            ThemeGrid(themes: Theme.dark, selected: $appearance.darkTheme)
            SettingsGroup {
                ToggleRow(title: "Show deleted messages", isOn: $prefs.showDeleted)
                ToggleRow(title: "Show chat updates", isOn: $prefs.showUpdates)
            }
            .padding(.top, 26)
        }
        .animation(.snappy(duration: 0.25), value: appearance.layout)
    }

    private func choice(_ stored: String) -> String? { stored == "theme" ? nil : stored }
}

/// The Home Screen icon: the app's own, or one of the alternates (Resources/Icons).
struct AppIconPicker: View {
    struct Choice: Identifiable { let id: String?; let name: String; let preview: String }
    static let choices: [Choice] = [
        Choice(id: nil, name: "Chunky", preview: "Icons/Chunky"),
        Choice(id: "Chat", name: "Chat", preview: "Icons/Chat"),
        Choice(id: "Lattice", name: "Lattice", preview: "Icons/Lattice"),
        Choice(id: "Smile", name: "Smile", preview: "Icons/Smile"),
    ]

    @Environment(\.theme) private var theme
    @State private var current = UIApplication.shared.alternateIconName

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8), count: 4), spacing: 16) {
            ForEach(Self.choices, id: \.name) { c in
                let on = current == c.id
                Button { pick(c.id) } label: {
                    // Pictures only, no names: the ring says which is yours.
                    Image(c.preview).resizable().aspectRatio(1, contentMode: .fit)
                        .frame(width: 62, height: 62)
                        .padding(4)
                        .overlay(RoundedRectangle(cornerRadius: 21, style: .continuous).stroke(on ? theme.fg : .clear, lineWidth: 2.5))
                        .frame(maxWidth: .infinity)
                    .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .accessibilityLabel("\(c.name) icon")
                .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
        // Room at the sides too, so the chosen icon's ring never meets the card's edge.
        .padding(.vertical, 16).padding(.horizontal, 12)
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
