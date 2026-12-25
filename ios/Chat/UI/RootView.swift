import SwiftUI

struct RootView: View {
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme

    var body: some View {
        content.foregroundStyle(theme.fg).toasts()
            #if CHAT_BENCHMARK && targetEnvironment(simulator)
            .background(InteractionProbe())
            #endif
    }

    @ViewBuilder private var content: some View {
        switch session.status {
        case .booting: theme.main.ignoresSafeArea()
        case .signedOut, .signingIn: SignInView()
        case .failed(let message) where session.client == nil: StartupFailure(message: message)
        default: ChatNavigation()
        }
    }
}

private struct StartupFailure: View {
    let message: String
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @State private var confirming = false

    var body: some View {
        EmptyState(icon: "circle-alert", title: message, detail: "Your messages are still on this iPhone.") {
            Button("Try again") { Task { await session.boot() } }.buttonStyle(PillButton(prominent: true))
            Button("Sign out") { confirming = true }.buttonStyle(PillButton(danger: true))
        }
        .padding(32)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .confirmationDialog("Sign out?", isPresented: $confirming, titleVisibility: .visible) {
            Button("Sign out", role: .destructive) { Task { await session.signOut() } }
            Button("Cancel", role: .cancel) {}
        }
    }
}

private struct ChatNavigation: View {
    @Environment(AppModel.self) private var model
    @Environment(Verification.self) private var verification

    private var adding: Binding<Bool> {
        Binding { model.addingTo != nil } set: { if !$0 { model.addingTo = nil } }
    }

    private var verifying: Binding<Bool> {
        Binding { verification.showing && !model.showSettings } set: { presented in
            if !presented && !model.showSettings && verification.showing { verification.cancel() }
        }
    }

    var body: some View {
        @Bindable var model = model
        NavigationStack(path: $model.path) {
            ChatsView().navigationDestination(for: AppModel.Route.self) { route in
                // Identity includes the thread. A notification can replace the destination at
                // the same stack depth, with a different draft, scroll position and timeline.
                RoomScreen(route: route, cached: model.cachedTimeline(route), buffer: model.draft(for: route)).id(route)
            }
        }
        .sheet(isPresented: $model.showSettings) { SettingsView().themedSheet() }
        .sheet(isPresented: $model.pickingChat, onDismiss: { model.unaddressed = [] }) { SharePicker().themedSheet() }
        .sheet(isPresented: adding) {
            if let id = model.addingTo { AddToSpace(spaceId: id).themedSheet() }
        }
        .sheet(isPresented: $model.showRecovery) { RecoveryView().themedSheet() }
        .sheet(isPresented: verifying) { VerificationSheet().themedSheet() }
    }
}

extension View {
    /// A sheet gets the theme again (sheets don't inherit the environment's values reliably).
    func themedSheet() -> some View {
        themed().presentationCornerRadius(28)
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
