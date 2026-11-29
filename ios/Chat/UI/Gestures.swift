import SwiftUI
import UIKit

/// A horizontal drag one way only, that starts only when the finger clearly moves sideways: the
/// list keeps every vertical drag, and the screen's edge stays the system's.
struct HorizontalSwipe: UIGestureRecognizerRepresentable {
    /// -1: toward the left; 1: toward the right.
    let sign: CGFloat
    var enabled = true
    let changed: (CGFloat) -> Void
    let ended: (CGFloat, CGFloat) -> Void

    func makeUIGestureRecognizer(context: Context) -> UIPanGestureRecognizer {
        let g = UIPanGestureRecognizer()
        g.delegate = context.coordinator
        g.maximumNumberOfTouches = 1
        g.isEnabled = enabled
        return g
    }

    func updateUIGestureRecognizer(_ recognizer: UIPanGestureRecognizer, context: Context) {
        context.coordinator.sign = sign
        recognizer.isEnabled = enabled
    }

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Coordinator { Coordinator(sign: sign) }

    func handleUIGestureRecognizerAction(_ g: UIPanGestureRecognizer, context: Context) {
        let t = g.translation(in: g.view).x * sign
        switch g.state {
        case .changed: changed(max(0, t))
        case .ended: ended(max(0, t), g.velocity(in: g.view).x * sign)
        case .cancelled, .failed: ended(0, 0)
        default: break
        }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var sign: CGFloat
        init(sign: CGFloat) { self.sign = sign }

        func gestureRecognizerShouldBegin(_ g: UIGestureRecognizer) -> Bool {
            guard let pan = g as? UIPanGestureRecognizer else { return false }
            let v = pan.velocity(in: pan.view)
            guard abs(v.x) > abs(v.y) * 1.4, v.x * sign > 0 else { return false }
            // Leave the edge to going back.
            let x = pan.location(in: nil).x
            return x > 28
        }
    }
}

/// Two quick taps, recognised alongside everything else: links, menus and single taps still
/// work at once, nothing waits for a second tap.
struct DoubleTap: UIGestureRecognizerRepresentable {
    var enabled = true
    let action: () -> Void

    func updateUIGestureRecognizer(_ recognizer: UITapGestureRecognizer, context: Context) { recognizer.isEnabled = enabled }

    func makeUIGestureRecognizer(context: Context) -> UITapGestureRecognizer {
        let g = UITapGestureRecognizer()
        g.numberOfTapsRequired = 2
        g.cancelsTouchesInView = false
        g.delaysTouchesEnded = false
        g.delegate = context.coordinator
        g.isEnabled = enabled
        return g
    }

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Coordinator { Coordinator() }

    func handleUIGestureRecognizerAction(_ g: UITapGestureRecognizer, context: Context) {
        if g.state == .ended { action() }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        func gestureRecognizer(_ g: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { true }
    }
}

/// Turns the navigation stack's swipe back from anywhere on or off for the screen it's on (the
/// edge swipe always works).
struct SwipeBack: UIViewControllerRepresentable {
    let anywhere: Bool

    func makeUIViewController(context: Context) -> Controller { Controller() }
    func updateUIViewController(_ vc: Controller, context: Context) {
        vc.anywhere = anywhere
        vc.apply()
    }

    final class Controller: UIViewController {
        var anywhere = true
        override func viewDidAppear(_ animated: Bool) {
            super.viewDidAppear(animated)
            apply()
        }
        func apply() {
            guard let nav = navigationController ?? parent?.navigationController else { return }
            // With its bar hidden, SwiftUI's stack refuses both swipes back: these allow them
            // whenever there's somewhere to go back to.
            let delegate = PopDelegate.for(nav)
            if let edge = nav.interactivePopGestureRecognizer {
                edge.delegate = delegate
                edge.isEnabled = true
            }
            if let content = nav.interactiveContentPopGestureRecognizer {
                content.delegate = delegate
                content.isEnabled = anywhere
            }
        }
    }
}

/// Lets a navigation stack's swipes back begin: rightward, and only with a screen to go back to.
final class PopDelegate: NSObject, UIGestureRecognizerDelegate {
    private weak var nav: UINavigationController?
    private static var all: [ObjectIdentifier: PopDelegate] = [:]

    static func `for`(_ nav: UINavigationController) -> PopDelegate {
        if let d = all[ObjectIdentifier(nav)] { return d }
        let d = PopDelegate()
        d.nav = nav
        all[ObjectIdentifier(nav)] = d
        return d
    }

    func gestureRecognizerShouldBegin(_ g: UIGestureRecognizer) -> Bool {
        guard let nav, nav.viewControllers.count > 1, nav.transitionCoordinator == nil else { return false }
        if g === nav.interactiveContentPopGestureRecognizer, let pan = g as? UIPanGestureRecognizer {
            let v = pan.velocity(in: pan.view)
            return v.x > 0 && abs(v.x) > abs(v.y) * 1.2
        }
        return true
    }

    // The list's scrolling waits for a swipe back that's already clearly sideways.
    func gestureRecognizer(_ g: UIGestureRecognizer, shouldBeRequiredToFailBy other: UIGestureRecognizer) -> Bool { false }
    func gestureRecognizer(_ g: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool { false }
}

/// A sideways drag either way, starting only when the finger clearly moves sideways.
struct SidewaysSwipe: UIGestureRecognizerRepresentable {
    let changed: (CGFloat) -> Void
    let ended: (CGFloat, CGFloat) -> Void

    func makeUIGestureRecognizer(context: Context) -> UIPanGestureRecognizer {
        let g = UIPanGestureRecognizer()
        g.delegate = context.coordinator
        g.maximumNumberOfTouches = 1
        return g
    }

    func makeCoordinator(converter: CoordinateSpaceConverter) -> Coordinator { Coordinator() }

    func handleUIGestureRecognizerAction(_ g: UIPanGestureRecognizer, context: Context) {
        let t = g.translation(in: g.view).x
        switch g.state {
        case .changed: changed(t)
        case .ended: ended(t, g.velocity(in: g.view).x)
        case .cancelled, .failed: ended(0, 0)
        default: break
        }
    }

    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        func gestureRecognizerShouldBegin(_ g: UIGestureRecognizer) -> Bool {
            guard let pan = g as? UIPanGestureRecognizer else { return false }
            let v = pan.velocity(in: pan.view)
            return abs(v.x) > abs(v.y) * 1.4 && pan.location(in: nil).x > 20
        }
        // Alongside a row's own press handling; never alongside the list's scrolling.
        func gestureRecognizer(_ g: UIGestureRecognizer, shouldRecognizeSimultaneouslyWith other: UIGestureRecognizer) -> Bool {
            !(other.view is UIScrollView)
        }
    }
}

/// A row with an action on each side: drag it past the line and let go.
struct SwipeActions: ViewModifier {
    struct Action { let icon: String; let label: String; let tint: Color; let run: () -> Void }
    let leading: Action
    let trailing: Action
    @State private var dx: CGFloat = 0
    @State private var armed = false
    @State private var axis: Bool?
    private static let threshold: CGFloat = 76
    /// When a row last moved sideways: the tap that ends a swipe isn't a tap.
    static var lastSwipe = Date.distantPast
    static var justSwiped: Bool { Date.now.timeIntervalSince(lastSwipe) < 0.35 }

    func body(content: Content) -> some View {
        content
            .offset(x: dx)
            .background(alignment: dx > 0 ? .leading : .trailing) {
                let a = dx > 0 ? leading : trailing
                let p = min(abs(dx) / Self.threshold, 1)
                // Only while swiping: otherwise it isn't there at all, for VoiceOver either.
                if dx != 0 {
                    Image(systemName: a.icon)
                        .font(.system(size: 17, weight: .semibold))
                        .foregroundStyle(armed ? .white : a.tint)
                        .frame(width: 44, height: 44)
                        .background(armed ? a.tint : a.tint.opacity(0.15), in: .circle)
                        .scaleEffect(0.5 + 0.5 * p)
                        .opacity(Double(p))
                        .padding(.horizontal, 18)
                        .animation(.snappy(duration: 0.15), value: armed)
                        .accessibilityHidden(true)
                }
            }
            // Alongside the row's own tap: decided sideways or not on the first movement, and only
            // sideways drags move the row.
            .simultaneousGesture(DragGesture(minimumDistance: 14).onChanged { v in
                if axis == nil { axis = abs(v.translation.width) > abs(v.translation.height) * 1.4 && v.startLocation.x > 20 }
                guard axis == true else { return }
                SwipeActions.lastSwipe = .now
                let t = v.translation.width
                let m = abs(t)
                dx = (m < Self.threshold ? m : Self.threshold + (m - Self.threshold) * 0.3) * (t < 0 ? -1 : 1)
                let now = m >= Self.threshold
                if now != armed { armed = now; if now { Haptics.snap() } }
            }.onEnded { v in
                if axis == true, armed { (v.translation.width > 0 ? leading : trailing).run() }
                axis = nil
                armed = false
                withAnimation(.spring(duration: 0.35, bounce: 0.2)) { dx = 0 }
            })
            .accessibilityAction(named: leading.label, leading.run)
            .accessibilityAction(named: trailing.label, trailing.run)
    }
}
