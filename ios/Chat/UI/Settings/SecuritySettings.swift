import SwiftUI

/// Encryption and privacy, as the web app's Security section: verifying this device, the recovery
/// key, what others see you doing, who you've ignored, and resetting your identity.
struct SecuritySettings: View {
    @Environment(Session.self) private var session
    @Environment(Prefs.self) private var prefs
    @Environment(AppModel.self) private var model
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme
    @Environment(\.openURL) private var openURL

    @State private var busy: String?
    @State private var shownKey: String?
    private var ignored: [String] { session.settings?.ignored ?? [] }
    @State private var confirmReset = false
    @State private var confirmNewKey = false
    @State private var reset: Reset?
    /// A reset waiting for its approval: by password here, or on the account's page.
    struct Reset: Equatable { var password: Bool }
    @State private var resetPassword = ""
    @State private var enterKey = false

    var body: some View {
        @Bindable var prefs = prefs
        SettingsPage(title: "Security") {
            SettingsGroup("This device") {
                SettingsRow("Verification", icon: "shield-check") {
                    switch session.verified {
                    case true?: Text("Verified").foregroundStyle(theme.success)
                    case false?: Text("Not verified").foregroundStyle(theme.warning)
                    case nil: Text("Checking…").foregroundStyle(theme.subtle)
                    }
                }
                if session.verified == false {
                    if verification.hasOtherDevices != false {
                        ActionRow(title: "Verify with another device", icon: "monitor-smartphone") { verification.request() }
                    }
                    ActionRow(title: "Enter recovery key", icon: "key") { enterKey = true }
                }
            }

            SettingsGroup("Recovery") {
                SettingsRow("Key backup", icon: "cloud") {
                    Text(recoveryLabel.text).foregroundStyle(recoveryLabel.color)
                }
                switch session.recovery {
                case .disabled:
                    ActionRow(title: "Set up recovery", icon: "circle-plus", busy: busy == "enable") { enable() }
                case .incomplete:
                    // Offered once: with this device unverified it's already under This device.
                    if session.verified != false { ActionRow(title: "Enter recovery key", icon: "key") { enterKey = true } }
                case .enabled:
                    ActionRow(title: "Get a new recovery key", icon: "refresh-cw", busy: busy == "rotate") { confirmNewKey = true }
                default: EmptyView()
                }
            }
            if let shownKey {
                SettingsCard(surface: false) { keyCard(shownKey) }
            }

            SettingsGroup("Privacy") {
                if session.settings != nil {
                    ToggleRow(title: "Send read receipts",
                              isOn: Binding(get: { session.sendReceipts }, set: { session.setPrivacy(receipts: $0) }))
                    ToggleRow(title: "Show when you’re typing",
                              isOn: Binding(get: { session.sendTyping }, set: { session.setPrivacy(typing: $0) }))
                    ToggleRow(title: "Show when you’re online",
                              isOn: Binding(get: { session.sharePresence }, set: { session.setPrivacy(presence: $0) }))
                }
                ToggleRow(title: "Link previews", isOn: $prefs.linkPreviews)
                if prefs.linkPreviews {
                    ToggleRow(title: "In encrypted chats", isOn: $prefs.linkPreviewsEncrypted)
                }
            }
            .animation(.snappy(duration: 0.25), value: prefs.linkPreviews)

            if !ignored.isEmpty {
                SettingsGroup("Ignored") {
                    ForEach(ignored, id: \.self) { id in
                        SettingsRow(id, icon: "user-x") {
                            Button("Unignore") { unignore(id) }
                                .font(.ui(size: 14, weight: .semibold))
                                .padding(.horizontal, 14).frame(minHeight: 34)
                                .foregroundStyle(theme.fg)
                                .buttonStyle(.plain)
                                .glassEffect(.regular.interactive(), in: .capsule)
                        }
                    }
                }
            }

            SettingsGroup("Identity") {
                ActionRow(title: "Reset identity", icon: "rotate-ccw", danger: true, busy: busy == "reset") { confirmReset = true }
            }
        }
        .animation(.snappy(duration: 0.25), value: shownKey)
        .sheet(isPresented: $enterKey) { RecoveryView().themedSheet() }
        .confirmationDialog("Get a new recovery key?", isPresented: $confirmNewKey, titleVisibility: .visible) {
            Button("New key") { rotate() }
            Button("Cancel", role: .cancel) {}
        } message: { Text("Your old key stops working.") }
        .confirmationDialog("Reset your identity?", isPresented: $confirmReset, titleVisibility: .visible) {
            Button("Reset", role: .destructive) { startReset() }
            Button("Cancel", role: .cancel) {}
        } message: { Text("Your other sessions will need verifying again, and messages that aren’t in key backup can’t be read anymore.") }
        .alert("Confirm with your password", isPresented: Binding(get: { reset != nil && isPasswordReset }, set: { if !$0 { cancelReset() } })) {
            SecureField("Password", text: $resetPassword, prompt: Text("Password").foregroundStyle(theme.subtle))
            Button("Cancel", role: .cancel) { cancelReset() }
            Button("Reset", role: .destructive) { finishReset() }
        }
    }

    private var recoveryLabel: (text: String, color: Color) {
        switch session.recovery {
        case .enabled: ("On", theme.success)
        case .incomplete: ("Key needed", theme.warning)
        case .disabled: ("Off", theme.subtle)
        case .unknown: ("…", theme.subtle)
        }
    }

    private func keyCard(_ key: String) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("Your new recovery key").font(.ui(size: 14, weight: .semibold))
                Spacer()
                Button { shownKey = nil } label: { Text("Done").font(.ui(size: 14, weight: .semibold)).frame(minWidth: 44, minHeight: 36) }
                    .buttonStyle(.plain)
            }
            // Never on screen: dots in the key's groups. Copy and Save give the key itself.
            Text(String(key.map { $0.isWhitespace ? $0 : "•" })).font(.ui(size: 16, design: .monospaced))
                .fixedSize(horizontal: false, vertical: true)
                .accessibilityLabel("Recovery key, hidden")
            HStack(spacing: 8) {
                Button { UIPasteboard.general.string = key; Haptics.tap(); toast("Copied") } label: { Label("Copy", icon: "copy") }
                    .buttonStyle(PillButton())
                ShareLink(item: key) { Label("Save", icon: "share") }
                    .buttonStyle(PillButton())
            }
        }
        .padding(16)
        .background(theme.warning.opacity(0.12), in: .rect(cornerRadius: Spacing.corner, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: Spacing.corner, style: .continuous).stroke(theme.warning.opacity(0.4), lineWidth: 1))
    }

    private func enable() {
        guard let client = session.client else { return }
        busy = "enable"
        Task {
            do { shownKey = try await client.call("enableRecovery") as? String }
            catch { Toasts.shared.error(error) }
            busy = nil
        }
    }

    private func rotate() {
        guard let client = session.client else { return }
        busy = "rotate"
        Task {
            do { shownKey = try await client.call("resetRecoveryKey") as? String } catch { Toasts.shared.error(error) }
            busy = nil
        }
    }

    private func unignore(_ id: String) {
        Task { do { try await session.client?.call("unignoreUser", id) } catch { Toasts.shared.error(error) } }
    }

    // MARK: Identity reset

    private var isPasswordReset: Bool { reset?.password == true }

    private func startReset() {
        guard let client = session.client else { return }
        busy = "reset"
        Task {
            do {
                guard let r = try await client.call("resetIdentity") as? [String: Any] else {
                    busy = nil
                    toast("Identity reset")
                    return
                }
                if r["kind"] as? String == "oauth", let link = r["approvalUrl"] as? String, let url = URL(string: link) {
                    // Approve on the account page, then the reset goes ahead: asked again until it's approved.
                    openURL(url)
                    let until = ContinuousClock.now + .seconds(300)
                    while true {
                        try await Task.sleep(for: .seconds(3))
                        do { try await client.call("confirmIdentityReset", [String: Any]()); break } catch {
                            if ContinuousClock.now > until { throw error }
                        }
                    }
                    busy = nil
                    toast("Identity reset")
                } else {
                    reset = Reset(password: true)
                }
            } catch {
                busy = nil
                Toasts.shared.error(error)
            }
        }
    }

    private func finishReset() {
        guard reset != nil, let client = session.client else { return }
        let password = resetPassword
        resetPassword = ""
        Task {
            do {
                try await client.call("confirmIdentityReset", ["password": password])
                toast("Identity reset")
            } catch { Toasts.shared.error(error) }
            reset = nil
            busy = nil
        }
    }

    private func cancelReset() {
        reset = nil
        busy = nil
        Task { _ = try? await session.client?.call("cancelIdentityReset") }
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
    @FocusState private var focused: Bool

    var body: some View {
        FittedSheet {
            VStack(spacing: 0) {
                SheetHeader(icon: "key", title: "Verify this device", detail: "Enter your recovery key to read your encrypted messages here.")
                // Dots as it's typed or pasted, never the key.
                SecureField("Recovery key", text: $key, prompt: Text("Recovery key").foregroundStyle(theme.subtle))
                    .font(.ui(size: 16, design: .monospaced))
                    .textInputAutocapitalization(.never)
                    .autocorrectionDisabled()
                    .focused($focused)
                    .padding(.horizontal, 16).frame(minHeight: 50)
                    .background(theme.sunken, in: .capsule)
                    .padding(.top, 24)
                if let error {
                    Text(error).font(.ui(size: 13.5)).foregroundStyle(theme.danger)
                        .padding(.top, 8)
                        .transition(.opacity.combined(with: .offset(y: -4)))
                }
                Button {
                    busy = true
                    error = nil
                    Task {
                        do { try await session.recover(key: key); Haptics.success(); dismiss() } catch { self.error = "That key didn’t work"; Haptics.error() }
                        busy = false
                    }
                } label: {
                    ZStack { Text("Verify").opacity(busy ? 0 : 1); if busy { ProgressView().tint(theme.accentFg) } }.frame(maxWidth: .infinity)
                }
                .buttonStyle(PillButton(prominent: true))
                .disabled(key.trimmingCharacters(in: .whitespacesAndNewlines).count < 8 || busy)
                .padding(.top, 28)
            }
            .animation(.snappy(duration: 0.25), value: error)
        }
        .scrollDismissesKeyboard(.interactively)
        .onAppear { focused = true }
    }
}

/// Verifying with another device: wait for it, compare the emoji, done. Each step as tall as it is.
struct VerificationSheet: View {
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme

    var body: some View {
        FittedSheet {
            VStack(spacing: 0) {
                step
            }
        }
        .animation(.snappy(duration: 0.25), value: verification.step)
        .interactiveDismissDisabled(verification.step != .done && verification.step != .cancelled && verification.step != .failed)
    }

    @ViewBuilder private var step: some View {
        switch verification.step {
        case .incoming(let name):
            SheetHeader(icon: "shield", title: "Verification request", detail: "\(name) is asking to be verified. Continue if it’s yours.")
            SheetButtons(primary: ("Continue", verification.accept), secondary: ("Ignore", verification.cancel)).padding(.top, 28)
        case .requesting:
            SheetHeader(icon: "", title: "Open Chat on another device", detail: "Accept the request there to continue.", busy: true)
            SheetButtons(secondary: ("Cancel", verification.cancel)).padding(.top, 28)
        case .ready:
            SheetHeader(icon: "smile", title: "Compare emoji", detail: "Both devices will show the same emoji when it’s really you.")
            SheetButtons(primary: ("Show emoji", verification.startEmoji), secondary: ("Cancel", verification.cancel)).padding(.top, 28)
        case .waiting, .idle:
            SheetHeader(icon: "", title: "Waiting for the other device", busy: true)
            SheetButtons(secondary: ("Cancel", verification.cancel)).padding(.top, 28)
        case .emoji(let pairs):
            SheetHeader(icon: "shield-check", title: "Do these match?", detail: "Check they show in the same order on your other device.")
            // Rows of four, the last (of seven, three) centred under them.
            VStack(spacing: 18) {
                ForEach(Array(stride(from: 0, to: pairs.count, by: 4)), id: \.self) { start in
                    HStack(spacing: 0) {
                        ForEach(pairs[start..<min(start + 4, pairs.count)], id: \.self) { p in
                            VStack(spacing: 6) {
                                Text(p.symbol).font(.system(size: 40))
                                Text(p.name).font(.ui(size: 12, weight: .medium)).foregroundStyle(theme.muted).lineLimit(1).minimumScaleFactor(0.7)
                            }
                            .frame(width: 84)
                            .accessibilityElement(children: .combine)
                        }
                    }
                }
            }
            .padding(.top, 24)
            SheetButtons(primary: ("They match", { verification.confirm(true) }), secondary: ("They don’t match", { verification.confirm(false) })).padding(.top, 28)
        case .decimals(let values):
            SheetHeader(icon: "hash", title: "Do these match?", detail: "Check they show in the same order on your other device.")
            Text(values.map(String.init).joined(separator: "  ")).font(.ui(size: 34, weight: .semibold, design: .monospaced))
                .lineLimit(1).minimumScaleFactor(0.5)
                .padding(.top, 24)
            SheetButtons(primary: ("They match", { verification.confirm(true) }), secondary: ("They don’t match", { verification.confirm(false) })).padding(.top, 28)
        case .done:
            SheetHeader(icon: "badge-check", title: "Verified", detail: verification.asker.map { "\($0) can now read your encrypted messages." } ?? "This device can read your encrypted messages.", tint: theme.success)
            SheetButtons(primary: ("Done", verification.cancel)).padding(.top, 28)
        case .cancelled, .failed:
            SheetHeader(icon: "octagon-x", title: verification.step == .failed ? "Verification failed" : "Verification cancelled", detail: "Nothing changed. You can try again from Settings.", tint: theme.danger)
            SheetButtons(primary: ("Close", verification.cancel)).padding(.top, 28)
        }
    }
}
