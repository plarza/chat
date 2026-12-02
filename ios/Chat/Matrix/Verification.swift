import MatrixRustSDK
import SwiftUI

nonisolated final class VerificationDelegate: SessionVerificationControllerDelegate, @unchecked Sendable {
    enum Event: Sendable {
        case request(SessionVerificationRequestDetails), accepted, sas, data([(String, String)]), decimals([UInt16]), failed, cancelled, finished
    }
    let out = Forward<Event>()
    func didReceiveVerificationRequest(details: SessionVerificationRequestDetails) { out.send(.request(details)) }
    func didAcceptVerificationRequest() { out.send(.accepted) }
    func didStartSasVerification() { out.send(.sas) }
    func didReceiveVerificationData(data: SessionVerificationData) {
        switch data {
        case .emojis(let emojis, _): out.send(.data(emojis.map { ($0.symbol(), $0.description()) }))
        case .decimals(let values): out.send(.decimals(values))
        }
    }
    func didFail() { out.send(.failed) }
    func didCancel() { out.send(.cancelled) }
    func didFinish() { out.send(.finished) }
}

/// Verifying this device with another of yours, by comparing emoji: asked from here, or from there.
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

    @ObservationIgnored private var controller: SessionVerificationController?
    @ObservationIgnored private var delegate = VerificationDelegate()
    @ObservationIgnored private var task: Task<Void, Never>?
    @ObservationIgnored private var incoming: SessionVerificationRequestDetails?

    init(session: Session) {
        session.whenStarted { [weak self] client, _ in self?.start(client) }
        session.whenStopped { [weak self] in self?.stop() }
    }

    private func start(_ client: Client) {
        task = Task { [weak self, delegate] in
            for await e in delegate.out.stream { self?.handle(e) }
        }
        Task { [weak self] in
            let e = client.encryption()
            await e.waitForE2eeInitializationTasks()
            self?.hasOtherDevices = try? await e.hasDevicesToVerifyAgainst()
            // The controller needs your identity, which can take a sync to arrive.
            for attempt in 0..<10 {
                if let c = try? await client.getSessionVerificationController() {
                    c.setDelegate(delegate: self?.delegate)
                    self?.controller = c
                    return
                }
                try? await Task.sleep(for: .seconds(2 * (attempt + 1)))
            }
        }
    }

    private func stop() {
        controller?.setDelegate(delegate: nil)
        controller = nil
        task?.cancel()
        delegate = VerificationDelegate()
        step = .idle
        showing = false
    }

    private func handle(_ e: VerificationDelegate.Event) {
        switch e {
        case .request(let details):
            guard [.idle, .done, .cancelled, .failed].contains(step) else { return }
            incoming = details
            asker = details.deviceDisplayName ?? details.deviceId
            step = .incoming(name: details.deviceDisplayName ?? details.deviceId)
            showing = true
            Haptics.tap()
        case .accepted: step = .ready
        case .sas: step = .waiting
        case .data(let pairs): step = .emoji(pairs.map { Pair(symbol: $0.0, name: $0.1) }); Haptics.tap()
        case .decimals(let v): step = .decimals(v)
        case .failed: step = .failed; Haptics.error()
        case .cancelled: step = .cancelled
        case .finished: step = .done; Haptics.success()
        }
    }

    // MARK: Actions

    func request() {
        guard let controller else { return toast("Still setting up encryption. Try again in a moment.", danger: true) }
        asker = nil
        step = .requesting
        showing = true
        Task {
            do { try await controller.requestDeviceVerification() } catch { step = .failed }
        }
    }

    func accept() {
        guard let controller, let r = incoming else { return }
        step = .waiting
        Task {
            do {
                try await controller.acknowledgeVerificationRequest(senderId: r.senderProfile.userId, flowId: r.flowId)
                try await controller.acceptVerificationRequest()
                step = .ready
            } catch { step = .failed }
        }
    }

    func startEmoji() {
        step = .waiting
        Task { do { try await controller?.startSasVerification() } catch { step = .failed } }
    }

    func confirm(_ match: Bool) {
        step = .waiting
        Task {
            do {
                if match { try await controller?.approveVerification() } else { try await controller?.declineVerification() }
            } catch { step = .failed }
        }
    }

    func cancel() {
        let active = ![.idle, .done, .cancelled, .failed].contains(step)
        showing = false
        step = .idle
        if active { Task { try? await controller?.cancelVerification() } }
    }
}
