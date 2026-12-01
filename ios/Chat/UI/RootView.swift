import SwiftUI

struct RootView: View {
    @Environment(AppModel.self) private var model
    @Environment(Session.self) private var session
    @Environment(Verification.self) private var verification
    @Environment(\.theme) private var theme
    @State private var confirmSignOut = false

    var body: some View {
        @Bindable var model = model
        @Bindable var verification = verification
        Group {
            switch session.status {
            case .booting:
                theme.main.ignoresSafeArea()
            case .signedOut, .signingIn:
                SignInView()
            case .failed(let message) where session.client == nil:
                VStack(spacing: 14) {
                    Text(message).font(.ui(size: 15)).foregroundStyle(theme.muted).multilineTextAlignment(.center)
                    Button("Try again") { Task { await session.boot() } }.buttonStyle(PillButton(prominent: true))
                    Button("Sign out") { confirmSignOut = true }.buttonStyle(PillButton(danger: true))
                }
                .padding(32)
                .confirmationDialog("Sign out?", isPresented: $confirmSignOut, titleVisibility: .visible) {
                    Button("Sign out", role: .destructive) { Task { await session.signOut() } }
                }
            default:
                NavigationStack(path: $model.path) {
                    ChatsView()
                        .navigationDestination(for: AppModel.Route.self) { route in
                            switch route {
                            case .room(let id): RoomScreen(roomId: id)
                            case .thread(let id, let root): RoomScreen(roomId: id, threadRoot: root)
                            }
                        }
                }
                .sheet(isPresented: $model.showSettings) { SettingsView().themedSheet() }
                .sheet(isPresented: $model.pickingChat, onDismiss: { model.unaddressed = [] }) { SharePicker().themedSheet() }
                .sheet(isPresented: $model.showRecovery) { RecoveryView().themedSheet() }
                // Over the chats; Settings shows its own while it's open.
                .sheet(isPresented: Binding(get: { verification.showing && !model.showSettings }, set: { if !$0 { verification.cancel() } })) {
                    VerificationSheet().themedSheet()
                }
            }
        }
        .foregroundStyle(theme.fg)
        .toasts()
    }
}

extension View {
    /// A sheet gets the theme again (sheets don't inherit the environment's values reliably).
    func themedSheet() -> some View { themed().presentationCornerRadius(28) }
}

/// The web app's buttons: full pills, a soft fill or the accent.
struct PillButton: ButtonStyle {
    var prominent = false
    var danger = false
    @Environment(\.theme) private var theme
    /// Disabled (nothing to save, a field still empty) it fades, so it doesn't look tappable.
    @Environment(\.isEnabled) private var enabled

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .font(.ui(size: 15, weight: .semibold))
            .padding(.horizontal, 20)
            .frame(minHeight: 44)
            .background(prominent ? (danger ? theme.danger : theme.accent) : (danger ? theme.danger.opacity(0.12) : theme.sunken), in: .capsule)
            .foregroundStyle(prominent ? (danger ? .white : theme.accentFg) : (danger ? theme.danger : theme.fg))
            .opacity(!enabled ? 0.4 : configuration.isPressed ? 0.75 : 1)
            .scaleEffect(configuration.isPressed ? 0.97 : 1)
            .animation(.snappy(duration: 0.15), value: configuration.isPressed)
            .animation(.easeOut(duration: 0.15), value: enabled)
    }
}

/// A round 40pt control on the sunken surface, like the web app's sidebar buttons.
struct CircleButton: View {
    var icon: String
    var size: CGFloat = 40
    var action: () -> Void
    @Environment(\.theme) private var theme

    var body: some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: size * 0.4, weight: .medium))
                .frame(width: size, height: size)
                .background(theme.sunken, in: .circle)
                .foregroundStyle(theme.muted)
        }
        .buttonStyle(.plain)
    }
}
