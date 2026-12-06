import SwiftUI

/// Verifying this device with another of yours, by comparing emoji: asked from here, or from
/// there. The engine runs it (its `verification` topic); this shows each step.
@Observable
final class Verification {
    enum Step: Equatable {
        case idle
        /// Another device asks to verify this one.
        case incoming(name: String)
        case requesting, ready, waiting
        case emoji([Pair])
        case decimals([UInt16])
        case done, cancelled, failed
    }
    struct Pair: Equatable, Hashable { let symbol: String; let name: String }

    private(set) var step: Step = .idle
    /// The other device, when it asked: it's the one this verifies, not this one.
    private(set) var asker: String?
    private(set) var hasOtherDevices: Bool?
    var showing = false

    @ObservationIgnored private var client: EngineClient?
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []

    private struct Flow: Decodable {
        struct Request: Decodable { var deviceId: String; var deviceName: String? }
        struct Emoji: Decodable { var symbol: String; var description: String }
        var step: String
        var request: Request?
        var emojis: [Emoji]?
        var decimals: [UInt16]?
    }

    init(session: Session) {
        session.whenStarted { [weak self] client in self?.start(client) }
        session.whenStopped { [weak self] in self?.stop() }
    }

    private func start(_ client: EngineClient) {
        self.client = client
        tasks.append(Task { [weak self] in
            for await u in client.updates("verification") {
                guard let f = Wire.decode(Flow.self, u.data) else { continue }
                self?.handle(f)
            }
        })
        tasks.append(Task { [weak self] in
            for await u in client.updates("crypto") {
                guard let c = Wire.decode(Wire.Crypto.self, u.data) else { continue }
                self?.hasOtherDevices = c.hasOtherDevices
            }
        })
    }

    private func stop() {
        for t in tasks { t.cancel() }
        tasks = []
        client = nil
        step = .idle
        showing = false
    }

    private func handle(_ f: Flow) {
        switch f.step {
        case "incoming":
            guard [.idle, .done, .cancelled, .failed].contains(step), let r = f.request else { return }
            let name = r.deviceName ?? r.deviceId
            asker = name
            step = .incoming(name: name)
            showing = true
            Haptics.tap()
        case "requesting": if step != .requesting { step = .requesting }
        case "ready": step = .ready
        case "waiting", "qrScanned": step = .waiting
        case "sas":
            if let e = f.emojis, !e.isEmpty {
                step = .emoji(e.map { Pair(symbol: $0.symbol, name: $0.description) })
                Haptics.tap()
            } else if let d = f.decimals {
                step = .decimals(d)
            } else {
                step = .waiting
            }
        case "done": step = .done; Haptics.success()
        case "cancelled": if step != .idle { step = .cancelled }
        case "failed": step = .failed; Haptics.error()
        default: break
        }
    }

    // MARK: Actions

    private func run(_ method: String, _ arg: Any? = nil) {
        guard let client else { return }
        Task { do { try await client.call(method, arg) } catch { step = .failed } }
    }

    func request() {
        asker = nil
        step = .requesting
        showing = true
        run("requestVerification")
    }

    func accept() {
        step = .waiting
        run("acceptVerification")
    }

    func startEmoji() {
        step = .waiting
        run("startSas")
    }

    func confirm(_ match: Bool) {
        step = .waiting
        run("confirmSas", match)
    }

    func cancel() {
        let active = ![.idle, .done, .cancelled, .failed].contains(step)
        showing = false
        step = .idle
        guard let client else { return }
        Task { _ = try? await client.call(active ? "cancelVerification" : "dismissVerification") }
    }
}
