import SwiftUI
import UIKit

/// Puts a view over everything on the screen but the keyboard. It's in a window of its own that never takes the
/// keyboard's focus: whoever is writing still is, and nothing under it moves. A sheet or a cover puts the keyboard away.
private struct Over<Item: Identifiable, Content: View>: ViewModifier {
    @Binding var item: Item?
    let content: (Item) -> Content
    @Environment(\.self) private var environment
    @State private var held = Held()

    @MainActor final class Held { var window: UIWindow? }

    func body(content base: Content_) -> some View {
        base
            .onChange(of: item?.id, initial: true) { show() }
            .onDisappear { close() }
    }
    typealias Content_ = _ViewModifier_Content<Self>

    private func show() {
        guard let item else { return close() }
        guard let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene }).first(where: { $0.activationState == .foregroundActive }) ?? UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene }).first else { return }
        let window = UIWindow(windowScene: scene)
        window.windowLevel = .statusBar + 1
        window.backgroundColor = .clear
        window.overrideUserInterfaceStyle = environment.colorScheme == .dark ? .dark : .light
        let host = UIHostingController(rootView: content(item).environment(\.self, environment).ignoresSafeArea(.keyboard))
        host.view.backgroundColor = .clear
        window.rootViewController = host
        window.isHidden = false
        held.window?.isHidden = true
        held.window = window
    }

    private func close() {
        held.window?.isHidden = true
        held.window = nil
    }
}

extension View {
    /// Shows a view over everything while there's an item, leaving the keyboard to whoever has it.
    func over<Item: Identifiable>(item: Binding<Item?>, @ViewBuilder content: @escaping (Item) -> some View) -> some View {
        modifier(Over(item: item, content: content))
    }
}
