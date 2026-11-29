import MatrixRustSDK
import SwiftUI

/// Your settings, as the web app's account panel: icon tabs over soft rounded groups.
struct SettingsView: View {
    enum Tab: String, CaseIterable, Identifiable {
        case account, security, appearance
        var id: String { rawValue }
        var icon: String { switch self { case .account: "person.crop.circle"; case .security: "checkmark.shield"; case .appearance: "paintpalette" } }
        var title: String { rawValue.capitalized }
    }

    @Environment(Session.self) private var session
    @Environment(Appearance.self) private var appearance
    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var tab: Tab = .account
    @State private var confirmSignOut = false

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                ForEach(Tab.allCases) { t in
                    Button { withAnimation(.snappy(duration: 0.2)) { tab = t } } label: {
                        Image(systemName: t.icon).font(.system(size: 18, weight: .medium))
                            .frame(maxWidth: .infinity).frame(height: 40)
                            .background(tab == t ? theme.fg : theme.sunken, in: .capsule)
                            .foregroundStyle(tab == t ? theme.main : theme.muted)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(t.title)
                }
                Button { dismiss() } label: {
                    Image(systemName: "xmark").font(.system(size: 14, weight: .bold)).frame(width: 40, height: 40)
                        .background(theme.sunken, in: .circle).foregroundStyle(theme.muted)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Close")
            }
            .padding(.horizontal, 12)
            .padding(.top, 16)
            .padding(.bottom, 14)

            ScrollView {
                VStack(alignment: .leading, spacing: 0) {
                    switch tab {
                    case .account: account
                    case .security: security
                    case .appearance: AppearanceSettings()
                    }
                }
                .padding(.horizontal, 12)
                .padding(.bottom, 30)
            }
        }
        .background(theme.main)
        .presentationDragIndicator(.visible)
        .confirmationDialog("Sign out?", isPresented: $confirmSignOut, titleVisibility: .visible) {
            Button("Sign out", role: .destructive) { Task { dismiss(); await session.signOut() } }
        } message: {
            Text("Messages in encrypted rooms need your recovery key or another device to read again.")
        }
    }

    @ViewBuilder private var account: some View {
        VStack(spacing: 10) {
            Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 84)
            Text(session.displayName ?? "").font(.system(size: 21, weight: .semibold)).tracking(-0.3)
            Text(session.userId ?? "").font(.system(size: 14)).foregroundStyle(theme.subtle)
        }
        .frame(maxWidth: .infinity)
        .padding(.vertical, 20)
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))

        SettingsGroup {
            SettingsRow("Homeserver") { Text(session.client?.homeserver().replacingOccurrences(of: "https://", with: "") ?? "").foregroundStyle(theme.subtle).lineLimit(1) }
            SettingsRow("Device") { Text((try? session.client?.deviceId()) ?? "").font(.system(size: 13, design: .monospaced)).foregroundStyle(theme.subtle) }
        }
        .padding(.top, 24)

        SettingsGroup {
            Button { confirmSignOut = true } label: {
                SettingsRow("Sign out") { Image(systemName: "rectangle.portrait.and.arrow.right") }.foregroundStyle(theme.danger)
            }
            .buttonStyle(.plain)
        }
        .padding(.top, 24)
    }

    private var recoveryLabel: String {
        switch session.recovery { case .enabled: "On"; case .incomplete: "Incomplete"; case .disabled: "Off"; case .unknown: "…" }
    }

    @ViewBuilder private var security: some View {
        SectionLabel("This device")
        SettingsGroup {
            SettingsRow("Verification") {
                switch session.verified {
                case true?: Text("Verified").foregroundStyle(theme.success)
                case false?: Text("Not verified").foregroundStyle(theme.warning)
                case nil: Text("Checking…").foregroundStyle(theme.subtle)
                }
            }
            if session.verified == false {
                Button { dismiss(); model.showRecovery = true } label: {
                    SettingsRow("Enter recovery key") { Image(systemName: "chevron.right").foregroundStyle(theme.subtle) }
                }
                .buttonStyle(.plain)
            }
        }
        SectionLabel("Recovery")
        SettingsGroup {
            SettingsRow("Key backup") {
                Text(recoveryLabel)
                    .foregroundStyle(session.recovery == .enabled ? theme.success : theme.subtle)
            }
        }
    }
}

struct SectionLabel: View {
    let text: String
    init(_ text: String) { self.text = text }
    @Environment(\.theme) private var theme
    var body: some View {
        Text(text).font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
            .padding(.horizontal, 16).padding(.top, 24).padding(.bottom, 8)
    }
}

/// A group of rows on one soft surface, with hairlines between.
struct SettingsGroup<Content: View>: View {
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme
    var body: some View {
        VStack(spacing: 0) {
            Group(subviews: content) { subviews in
                ForEach(Array(subviews.enumerated()), id: \.offset) { i, v in
                    if i > 0 { theme.line.frame(height: 0.5).padding(.leading, 16) }
                    v
                }
            }
        }
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
    }
}

struct SettingsRow<Trailing: View>: View {
    let title: String
    @ViewBuilder var trailing: Trailing
    init(_ title: String, @ViewBuilder trailing: () -> Trailing) { self.title = title; self.trailing = trailing() }
    var body: some View {
        HStack(spacing: 12) {
            Text(title).font(.system(size: 16))
            Spacer(minLength: 8)
            trailing.font(.system(size: 15))
        }
        .padding(.horizontal, 16)
        .frame(minHeight: 52)
        .contentShape(.rect)
    }
}

/// Mode, accent, bubbles and the themes, as the web app's Appearance section.
struct AppearanceSettings: View {
    @Environment(Appearance.self) private var appearance
    @Environment(\.theme) private var theme

    var body: some View {
        @Bindable var appearance = appearance
        SettingsGroup {
            SettingsRow("Mode") {
                HStack(spacing: 2) {
                    ForEach(Appearance.Mode.allCases, id: \.self) { m in
                        Button { appearance.mode = m } label: {
                            Text(m.rawValue.capitalized).font(.system(size: 14, weight: .medium))
                                .padding(.horizontal, 12).frame(height: 32)
                                .background(appearance.mode == m ? theme.fg : .clear, in: .capsule)
                                .foregroundStyle(appearance.mode == m ? theme.main : theme.muted)
                        }
                        .buttonStyle(.plain)
                    }
                }
            }
            PickerRow(title: "Accent", value: $appearance.accent)
            PickerRow(title: "Your bubbles", value: $appearance.bubbleMine, bubble: .mine)
            PickerRow(title: "Everyone else’s", value: $appearance.bubbleTheirs, bubble: .theirs)
        }
        SectionLabel("Light theme")
        ThemeGrid(themes: Theme.light, selected: $appearance.lightTheme)
        SectionLabel("Dark theme")
        ThemeGrid(themes: Theme.dark, selected: $appearance.darkTheme)
    }
}

/// The colour picker every colour choice uses: the theme's thirteen colours and a custom one,
/// in two rows of seven. Picking the chosen one again goes back to the theme's own.
struct PickerRow: View {
    enum Bubble { case mine, theirs }
    let title: String
    @Binding var value: String
    var bubble: Bubble?
    @Environment(\.theme) private var theme
    @State private var custom: Color = .blue

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(title).font(.system(size: 16))
            let swatches = Palette.of(theme)
            let columns = Array(repeating: GridItem(.flexible(), spacing: 0), count: 7)
            LazyVGrid(columns: columns, spacing: 10) {
                ForEach(swatches) { s in
                    let on = value == "p:\(s.id)"
                    Button { value = on ? "theme" : "p:\(s.id)" } label: { swatch(hex: s.hex, on: on) }
                        .buttonStyle(.plain)
                        .accessibilityLabel(s.name)
                }
                ColorPicker("Custom", selection: Binding(get: { value.hasPrefix("#") ? Color(hex: value) ?? custom : custom }, set: { c in
                    custom = c
                    value = c.hexString
                }), supportsOpacity: false)
                .labelsHidden()
                .frame(width: 30, height: 30)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
    }

    private func swatch(hex: String, on: Bool) -> some View {
        let color = Color(hex: hex) ?? .gray
        let fill: Color = bubble == .theirs ? color.mix(with: theme.main, by: 0.82) : color
        return ZStack {
            Circle().fill(fill)
            Circle().strokeBorder(theme.dark ? .white.opacity(0.16) : .black.opacity(0.1), lineWidth: 1)
            if bubble != nil {
                Text("Aa").font(.system(size: 10, weight: .bold))
                    .foregroundStyle(bubble == .mine ? onColor(hex, min: 3) : theme.fg)
            }
        }
        .frame(width: 30, height: 30)
        .padding(3)
        .overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 2))
    }
}

extension Color {
    var hexString: String {
        let c = UIColor(self).resolvedColor(with: .current)
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        c.getRed(&r, green: &g, blue: &b, alpha: &a)
        return String(format: "#%02x%02x%02x", Int(max(0, min(1, r)) * 255), Int(max(0, min(1, g)) * 255), Int(max(0, min(1, b)) * 255))
    }
}

/// Themes three to a row, each a small picture of itself.
struct ThemeGrid: View {
    let themes: [Theme]
    @Binding var selected: String
    @Environment(\.theme) private var theme

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 3), spacing: 14) {
            ForEach(themes) { t in
                let on = selected == t.id
                Button { selected = t.id } label: {
                    VStack(alignment: .leading, spacing: 6) {
                        preview(t)
                            .padding(3)
                            .overlay(RoundedRectangle(cornerRadius: 19, style: .continuous).stroke(on ? theme.fg : .clear, lineWidth: 2))
                        Text(t.name).font(.system(size: 12.5, weight: on ? .semibold : .regular))
                            .foregroundStyle(on ? theme.fg : theme.muted).lineLimit(2).padding(.leading, 4)
                    }
                }
                .buttonStyle(.plain)
            }
        }
    }

    private func preview(_ t: Theme) -> some View {
        let pal = Palette.of(t)
        return RoundedRectangle(cornerRadius: 16, style: .continuous)
            .fill(t.main)
            .overlay(alignment: .topLeading) {
                VStack(alignment: .leading, spacing: 5) {
                    HStack(spacing: 3) { ForEach(0..<3) { i in Circle().fill(t.fg.opacity(i == 0 ? 1 : 0.3)).frame(width: 6, height: 6) } }
                    Capsule().fill(t.fg.opacity(0.55)).frame(width: 28, height: 4)
                    Capsule().fill(t.raised).frame(width: 40, height: 4)
                    Spacer()
                    HStack {
                        Spacer()
                        Capsule().fill(t.mine).frame(width: 34, height: 10)
                    }
                    HStack {
                        Capsule().fill(t.raised).frame(width: 40, height: 10)
                        Spacer()
                        Circle().fill(Color(hex: pal.first { $0.id == "blue" }?.hex ?? "#0a84ff") ?? .blue).frame(width: 0, height: 0)
                    }
                }
                .padding(9)
            }
            .overlay(RoundedRectangle(cornerRadius: 16, style: .continuous).stroke(theme.line, lineWidth: 1))
            .aspectRatio(1.4, contentMode: .fit)
    }
}

/// Unlock encrypted history on this device with the recovery key.
struct RecoveryView: View {
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var key = ""
    @State private var busy = false
    @State private var error: String?

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Verify this device").font(.system(size: 24, weight: .bold)).tracking(-0.4)
            Text("Enter your recovery key to read your encrypted messages here.").font(.system(size: 15)).foregroundStyle(theme.muted)
            TextField("Recovery key", text: $key, axis: .vertical)
                .font(.system(size: 16, design: .monospaced))
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .lineLimit(2...4)
                .padding(16)
                .background(theme.sunken, in: .rect(cornerRadius: 20, style: .continuous))
            if let error { Text(error).font(.system(size: 13)).foregroundStyle(theme.danger) }
            Spacer()
            Button {
                busy = true
                error = nil
                Task {
                    do { try await session.recover(key: key); dismiss() } catch { self.error = "That key didn't work" }
                    busy = false
                }
            } label: {
                ZStack { Text("Verify").opacity(busy ? 0 : 1); if busy { ProgressView() } }.frame(maxWidth: .infinity)
            }
            .buttonStyle(PillButton(prominent: true))
            .disabled(key.trimmingCharacters(in: .whitespacesAndNewlines).count < 8 || busy)
        }
        .padding(24)
        .background(theme.main)
        .presentationDetents([.medium, .large])
    }
}
