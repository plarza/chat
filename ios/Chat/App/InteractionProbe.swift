#if CHAT_BENCHMARK && targetEnvironment(simulator)
import SwiftUI
import UIKit

/// Isolated benchmark builds only. Records durations without coordinates, text,
/// account or room IDs. A display link is a frame opportunity, not proof of paint.
struct InteractionProbe: UIViewRepresentable {
    final class Mount: UIView {
        override func didMoveToWindow() {
            super.didMoveToWindow()
            guard let window, TouchClock.shared.view !== window else { return }
            TouchClock.shared.view?.removeGestureRecognizer(TouchClock.shared)
            window.addGestureRecognizer(TouchClock.shared)
        }
    }

    func makeUIView(context: Context) -> Mount { Mount() }
    func updateUIView(_ view: Mount, context: Context) {}
}

final class TouchClock: UIGestureRecognizer {
    static let shared: TouchClock = {
        let clock = TouchClock(target: nil, action: nil)
        clock.cancelsTouchesInView = false
        clock.delaysTouchesBegan = false
        clock.delaysTouchesEnded = false
        return clock
    }()
    private var lastRelease: CFTimeInterval = 0
    private var down: CFTimeInterval = 0
    private var serial = 0
    private var samples = "gesture,phase,ms\n"
    private let file = URL.cachesDirectory.appending(path: "chat-interactions.csv")

    override func canPrevent(_ other: UIGestureRecognizer) -> Bool { false }
    override func canBePrevented(by other: UIGestureRecognizer) -> Bool { false }

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        serial += 1
        down = event.timestamp
        lastRelease = 0
        frame("down", since: down)
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        lastRelease = event.timestamp
        frame("up", since: lastRelease)
        state = .failed
    }

    func mark(_ phase: String) {
        guard lastRelease > 0 && CACurrentMediaTime() - lastRelease < 1 else { return }
        frame(phase, since: lastRelease)
    }

    private func frame(_ phase: String, since: CFTimeInterval) {
        guard serial <= 256 else { return }
        let id = serial
        let callback = Frame { [weak self] time in
            guard let self else { return }
            samples += "\(id),\(phase),\((time - since) * 1000)\n"
            // Bound the diagnostic and keep writes off the interaction path.
            let copy = samples, output = file
            Self.io.async { try? copy.write(to: output, atomically: true, encoding: .utf8) }
        }
        CADisplayLink(target: callback, selector: #selector(Frame.next(_:))).add(to: .main, forMode: .common)
    }

    private static let io = DispatchQueue(label: "chat.bench", qos: .utility)
    private final class Frame: NSObject {
        let report: (Double) -> Void
        init(_ report: @escaping (Double) -> Void) { self.report = report }
        @objc func next(_ link: CADisplayLink) {
            link.invalidate()
            report(link.targetTimestamp)
        }
    }
}
#endif
