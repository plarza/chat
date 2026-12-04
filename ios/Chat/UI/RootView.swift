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
                    Button("Cancel", role: .cancel) {}
                }
            default:
                NavigationStack(path: $model.path) {
                    ChatsView()
                        .navigationDestination(for: AppModel.Route.self) { route in
                            Group {
                                switch route {
                                case .room(let id): RoomScreen(roomId: id)
                                case .thread(let id, let root): RoomScreen(roomId: id, threadRoot: root)
                                }
                            }
                            // Going straight from one chat to another (a tapped notification) keeps the
                            // stack's place: without this, the last chat's messages and draft stayed.
                            .id(route)
                        }
                }
                .sheet(isPresented: $model.showSettings) { SettingsView().themedSheet() }
                .sheet(isPresented: $model.pickingChat, onDismiss: { model.unaddressed = [] }) { SharePicker().themedSheet() }
                .sheet(isPresented: Binding { model.addingTo != nil } set: { if !$0 { model.addingTo = nil } }) {
                    if let id = model.addingTo { AddToSpace(spaceId: id).themedSheet() }
                }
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
    /// A sheet gets the theme again (sheets don't inherit the environment's values reliably). It's
    /// named for the tour, which measures every sheet against the others (UITests/Lint.swift).
    func themedSheet() -> some View {
        themed().presentationCornerRadius(28).accessibilityElement(children: .contain).accessibilityIdentifier("sheet")
    }
}

/// The app's buttons: pills of glass, the prominent one tinted with the accent (or red).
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
            .foregroundStyle(prominent ? (danger ? .white : theme.accentFg) : (danger ? theme.danger : theme.fg))
            .glassEffect(prominent ? .regular.tint(danger ? theme.danger : theme.accent).interactive() : danger ? .regular.tint(theme.danger.opacity(0.15)).interactive() : .regular.interactive(), in: .capsule)
            .opacity(enabled ? 1 : 0.4)
            .animation(.easeOut(duration: 0.15), value: enabled)
    }
}
