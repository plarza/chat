import MatrixRustSDK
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
    @State private var ignored: [String] = []
    @State private var confirmReset = false
    @State private var confirmNewKey = false
    @State private var reset: IdentityResetHandle?
    @State private var resetPassword = ""
    @State private var enterKey = false

    var body: some View {
        @Bindable var prefs = prefs
        SettingsPage(title: "Security") {
            SectionLabel("This device")
            SettingsGroup {
                SettingsRow("Verification", icon: "checkmark.shield") {
                    switch session.verified {
                    case true?: Text("Verified").foregroundStyle(theme.success)
                    case false?: Text("Not verified").foregroundStyle(theme.warning)
                    case nil: Text("Checking…").foregroundStyle(theme.subtle)
                    }
                }
                if session.verified == false {
                    if verification.hasOtherDevices != false {
                        ActionRow(title: "Verify with another device", icon: "laptopcomputer.and.iphone") { verification.request() }
                    }
                    ActionRow(title: "Enter recovery key", icon: "key") { enterKey = true }
                }
            }

            SectionLabel("Recovery")
            SettingsGroup {
                SettingsRow("Key backup", icon: "lock.icloud") {
                    Text(recoveryLabel.text).foregroundStyle(recoveryLabel.color)
                }
                switch session.recovery {
                case .disabled:
                    ActionRow(title: "Set up recovery", icon: "plus.circle", busy: busy == "enable") { enable() }
                case .incomplete:
                    ActionRow(title: "Enter recovery key", icon: "key") { enterKey = true }
                case .enabled:
                    ActionRow(title: "Get a new recovery key", icon: "arrow.triangle.2.circlepath", busy: busy == "rotate") { confirmNewKey = true }
                default: EmptyView()
                }
            }
            if let shownKey { keyCard(shownKey).padding(.top, 12).transition(.opacity.combined(with: .scale(scale: 0.96))) }
            SectionFooter("Your recovery key unlocks your messages on a new device when you have no other one with you. Keep it somewhere safe.")

            SectionLabel("Privacy")
            SettingsGroup {
                ToggleRow(title: "Send read receipts", icon: "checkmark.message",
                          isOn: Binding(get: { session.sendReceipts }, set: { session.setPrivacy(receipts: $0) }))
                ToggleRow(title: "Show when you’re typing", icon: "ellipsis.bubble",
                          isOn: Binding(get: { session.sendTyping }, set: { session.setPrivacy(typing: $0) }))
                ToggleRow(title: "Show when you’re online", icon: "circle.dotted.circle",
                          isOn: Binding(get: { session.sharePresence }, set: { session.setPrivacy(presence: $0) }))
                ToggleRow(title: "Link previews", icon: "link", isOn: $prefs.linkPreviews)
                if prefs.linkPreviews {
                    ToggleRow(title: "In encrypted chats", icon: "lock.open", isOn: $prefs.linkPreviewsEncrypted)
                }
            }
            .animation(.snappy(duration: 0.25), value: prefs.linkPreviews)
            SectionFooter("Your server fetches the links it previews, so in encrypted chats it would see them.")

            if !ignored.isEmpty {
                SectionLabel("Ignored")
                SettingsGroup {
                    ForEach(ignored, id: \.self) { id in
                        SettingsRow(id, icon: "person.slash") {
                            Button("Unignore") { unignore(id) }
                                .font(.ui(size: 14, weight: .semibold))
                                .padding(.horizontal, 14).frame(minHeight: 34)
                                .background(theme.active, in: .capsule)
                                .buttonStyle(.plain)
                        }
                    }
                }
            }

            SectionLabel("Identity")
            SettingsGroup {
                ActionRow(title: "Reset identity", icon: "exclamationmark.arrow.triangle.2.circlepath", danger: true, busy: busy == "reset") { confirmReset = true }
            }
            SectionFooter("Only if you’ve lost every device and your recovery key: your other sessions will need verifying again, and messages that aren’t backed up can’t be read anymore.")
        }
        .animation(.snappy(duration: 0.25), value: shownKey)
        .task { ignored = (try? await session.client?.ignoredUsers()) ?? [] }
        .sheet(isPresented: $enterKey) { RecoveryView().themedSheet() }
        .confirmationDialog("Get a new recovery key?", isPresented: $confirmNewKey, titleVisibility: .visible) {
            Button("New key") { rotate() }
        } message: { Text("Your old key stops working.") }
        .confirmationDialog("Reset your identity?", isPresented: $confirmReset, titleVisibility: .visible) {
            Button("Reset", role: .destructive) { startReset() }
        } message: { Text("Your other sessions will need verifying again, and messages that aren’t in key backup can’t be read anymore.") }
        .alert("Confirm with your password", isPresented: Binding(get: { reset != nil && isPasswordReset }, set: { if !$0 { cancelReset() } })) {
            SecureField("Password", text: $resetPassword)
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
            Text(key).font(.ui(size: 16, design: .monospaced)).textSelection(.enabled).fixedSize(horizontal: false, vertical: true)
            HStack(spacing: 8) {
                Button { UIPasteboard.general.string = key; Haptics.tap(); toast("Copied") } label: { Label("Copy", systemImage: "doc.on.doc") }
                    .buttonStyle(PillButton())
                ShareLink(item: key) { Label("Save", systemImage: "square.and.arrow.up") }
                    .buttonStyle(PillButton())
            }
        }
        .padding(16)
        .background(theme.warning.opacity(0.12), in: .rect(cornerRadius: 22, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 22, style: .continuous).stroke(theme.warning.opacity(0.4), lineWidth: 1))
    }

    private func enable() {
        guard let client = session.client else { return }
        busy = "enable"
        Task {
            do { shownKey = try await client.encryption().enableRecovery(waitForBackupsToUpload: false, key: nil, progressListener: NoProgress()) }
            catch { Toasts.shared.error(error) }
            busy = nil
        }
    }

    private func rotate() {
        guard let client = session.client else { return }
        busy = "rotate"
        Task {
            do { shownKey = try await client.encryption().resetRecoveryKey() } catch { Toasts.shared.error(error) }
            busy = nil
        }
    }

    private func unignore(_ id: String) {
        withAnimation(.snappy) { ignored.removeAll { $0 == id } }
        Task { do { try await session.client?.unignoreUser(userId: id) } catch { Toasts.shared.error(error) } }
    }

    // MARK: Identity reset

    private var isPasswordReset: Bool {
        if case .uiaa? = reset?.authType() { true } else { false }
    }

    private func startReset() {
        guard let client = session.client else { return }
        busy = "reset"
        Task {
            do {
                guard let handle = try await client.encryption().resetIdentity() else {
                    busy = nil
                    toast("Identity reset")
                    return
                }
                if case .oAuth(let info) = handle.authType(), let url = URL(string: info.approvalUrl) {
                    // Approve on the account page, then the reset goes ahead.
                    openURL(url)
                    try await handle.reset(auth: .oAuth(session: info.session))
                    busy = nil
                    toast("Identity reset")
                } else {
                    reset = handle
                }
            } catch {
                busy = nil
                Toasts.shared.error(error)
            }
        }
    }

    private func finishReset() {
        guard let handle = reset, case .uiaa(let info) = handle.authType(), let me = session.userId else { return }
        let password = resetPassword
        resetPassword = ""
        Task {
            do {
                try await handle.reset(auth: .password(passwordDetails: AuthDataPasswordDetails(identifier: me, password: password, session: info.session)))
                toast("Identity reset")
            } catch { Toasts.shared.error(error) }
            reset = nil
            busy = nil
        }
    }

    private func cancelReset() {
        let handle = reset
        reset = nil
        busy = nil
        Task { await handle?.cancel() }
    }
}

nonisolated final class NoProgress: EnableRecoveryProgressListener, @unchecked Sendable {
    func onUpdate(status: EnableRecoveryProgress) {}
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
        GeometryReader { g in
            ScrollView {
                form.frame(minHeight: g.size.height)
            }
            .scrollBounceBehavior(.basedOnSize)
            .scrollDismissesKeyboard(.interactively)
        }
        .background(theme.main)
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
        .onAppear { focused = true }
    }

    private var form: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text("Verify this device").font(.ui(size: 24, weight: .bold)).tracking(-0.4).accessibilityAddTraits(.isHeader)
            Text("Enter your recovery key to read your encrypted messages here.").font(.ui(size: 15)).foregroundStyle(theme.muted)
            TextField("Recovery key", text: $key, axis: .vertical)
                .font(.ui(size: 16, design: .monospaced))
                .textInputAutocapitalization(.never)
                .autocorrectionDisabled()
                .lineLimit(2...4)
                .focused($focused)
                .padding(16)
                .background(theme.sunken, in: .rect(cornerRadius: 20, style: .continuous))
            if let error { Text(error).font(.ui(size: 13)).foregroundStyle(theme.danger).transition(.opacity.combined(with: .offset(y: -4))) }
            Spacer()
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
        }
        .padding(24)
        .padding(.top, 8)
        .animation(.snappy(duration: 0.25), value: error)
    }
}

/// Verifying with another device: wait for it, compare the emoji, done.
struct VerificationSheet: View {
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme

    var body: some View {
        // Scrolls only when big text leaves it no room.
        GeometryReader { g in
            ScrollView {
                steps.frame(minHeight: g.size.height)
            }
            .scrollBounceBehavior(.basedOnSize)
        }
        .background(theme.main)
        .animation(.snappy(duration: 0.25), value: verification.step)
        // The emoji need the room the other steps don't.
        .presentationDetents(Self.tall(verification.step) ? [.large] : [.medium, .large])
        .presentationDragIndicator(.visible)
        .interactiveDismissDisabled(verification.step != .done && verification.step != .cancelled && verification.step != .failed)
    }

    private var steps: some View {
        VStack(spacing: 18) {
            switch verification.step {
            case .incoming(let name):
                header("shield.lefthalf.filled", "Verification request", "\(name) wants to verify this device.")
                Spacer()
                buttons(primary: ("Continue", verification.accept), secondary: ("Ignore", verification.cancel))
            case .requesting:
                header("laptopcomputer.and.iphone", "Open Chat on another device", "Accept the request there to continue.")
                Spacer()
                ProgressView()
                Spacer()
                buttons(primary: nil, secondary: ("Cancel", verification.cancel))
            case .ready:
                header("face.smiling", "Compare emoji", "Both devices will show the same emoji when it’s really you.")
                Spacer()
                buttons(primary: ("Show emoji", verification.startEmoji), secondary: ("Cancel", verification.cancel))
            case .waiting, .idle:
                header("hourglass", "Waiting for the other device", "")
                Spacer()
                ProgressView()
                Spacer()
                buttons(primary: nil, secondary: ("Cancel", verification.cancel))
            case .emoji(let pairs):
                header("checkmark.shield", "Do these match?", "Check they show in the same order on your other device.")
                LazyVGrid(columns: Array(repeating: GridItem(.flexible()), count: 4), spacing: 14) {
                    ForEach(pairs, id: \.self) { p in
                        VStack(spacing: 6) {
                            Text(p.symbol).font(.system(size: 40))
                            Text(p.name).font(.ui(size: 12, weight: .medium)).foregroundStyle(theme.muted).lineLimit(1).minimumScaleFactor(0.7)
                        }
                        .accessibilityElement(children: .combine)
                    }
                }
                .padding(.vertical, 8)
                Spacer()
                buttons(primary: ("They match", { verification.confirm(true) }), secondary: ("They don’t match", { verification.confirm(false) }))
            case .decimals(let values):
                header("number", "Do these match?", "")
                Text(values.map(String.init).joined(separator: "  ")).font(.ui(size: 34, weight: .semibold, design: .monospaced))
                    .lineLimit(1).minimumScaleFactor(0.5)
                Spacer()
                buttons(primary: ("They match", { verification.confirm(true) }), secondary: ("They don’t match", { verification.confirm(false) }))
            case .done:
                header("checkmark.seal.fill", "Verified", "This device can read your encrypted messages.", tint: theme.success)
                Spacer()
                buttons(primary: ("Done", verification.cancel), secondary: nil)
            case .cancelled, .failed:
                header("xmark.octagon", verification.step == .failed ? "Verification failed" : "Verification cancelled", "Nothing changed. You can try again from Settings.", tint: theme.danger)
                Spacer()
                buttons(primary: ("Close", verification.cancel), secondary: nil)
            }
        }
        .padding(24)
        .padding(.top, 12)
        .frame(maxWidth: .infinity)
    }

    private static func tall(_ step: Verification.Step) -> Bool {
        switch step { case .emoji, .decimals: true; default: false }
    }

    private func header(_ icon: String, _ title: String, _ detail: String, tint: Color? = nil) -> some View {
        VStack(spacing: 10) {
            Image(systemName: icon).font(.system(size: 34, weight: .medium)).foregroundStyle(tint ?? theme.fg)
                .frame(width: 72, height: 72).background(theme.sunken, in: .circle)
            Text(title).font(.ui(size: 21, weight: .bold)).tracking(-0.3).multilineTextAlignment(.center)
            if !detail.isEmpty { Text(detail).font(.ui(size: 15)).foregroundStyle(theme.muted).multilineTextAlignment(.center) }
        }
    }

    private func buttons(primary: (String, () -> Void)?, secondary: (String, () -> Void)?) -> some View {
        VStack(spacing: 8) {
            if let primary { Button(action: primary.1) { Text(primary.0).frame(maxWidth: .infinity) }.buttonStyle(PillButton(prominent: true)) }
            if let secondary { Button(action: secondary.1) { Text(secondary.0).frame(maxWidth: .infinity) }.buttonStyle(PillButton()) }
        }
    }
}
