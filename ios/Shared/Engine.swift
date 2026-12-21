import ChatEngine
import CryptoKit
import Foundation
import os

nonisolated let engineLog = Logger(subsystem: "network.aza.chat", category: "engine")

// Chat's engine (sdk/, the same Rust the web app runs as wasm), as the app and its notification
// extension use it: one account's store in the app group, opened with a key from the Keychain.
// Every request is `call(method, argument)` with the web app's names and JSON (protocol.ts);
// everything the UI watches arrives on topics.

/// The signed-in account: where its store is and the key that opens it. In the Keychain, shared
/// with the notification extension.
nonisolated struct Account: Codable, Sendable {
    /// Its folder, under the app group's Application Support.
    var folder: String
    /// The store's key (32 bytes, base64).
    var key: String

    static let keychain = "account"

    static func load() -> Account? { Keychain.load(keychain, as: Account.self) }
    /// Throws `Keychain.Locked` before the phone's first unlock, when there may be one.
    static func read() throws -> Account? { try Keychain.read(keychain, as: Account.self) }
    func save() throws { try Keychain.save(Self.keychain, self) }
    static func delete() throws { try Keychain.delete(keychain) }

    /// A new account's: a fresh folder and key.
    static func new() -> Account {
        let bytes = SymmetricKey(size: .bits256).withUnsafeBytes { Data($0) }
        return Account(folder: "chat/\(UUID().uuidString)", key: bytes.base64EncodedString())
    }

    var keyBytes: Data { Data(base64Encoded: key) ?? Data() }

    /// The folder, made if it's missing.
    var dir: String {
        let url = Store.base.appending(path: folder)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url.path(percentEncoded: false)
    }
}

/// One update on a topic: `kind` is `snapshot`, `delta` or `event`, as on the web.
nonisolated struct TopicUpdate: Sendable {
    let kind: String
    let data: Data
}

/// A listener is scoped to one native open. Closing invalidates the old
/// generation before the next open can publish into existing view streams.
nonisolated final class Topics: @unchecked Sendable {
    private typealias Consumer = AsyncStream<TopicUpdate>.Continuation
    private final class Feed {
        var consumers: [UUID: Consumer] = [:]
        var snapshot: TopicUpdate?
        var bootstrap: [TopicUpdate] = []
        var observed = false
    }

    private final class Input: Listener, Sendable {
        let topics: Topics
        let generation: UInt64
        init(_ topics: Topics, _ generation: UInt64) {
            self.topics = topics
            self.generation = generation
        }
        func emit(topic: String, kind: String, payload: String) {
            topics.receive(topic, generation, TopicUpdate(kind: kind, data: Data(payload.utf8)))
        }
    }

    private let lock = NSRecursiveLock()
    private var generation: UInt64 = 0
    private var feeds: [String: Feed] = [:]

    func listener() -> any Listener {
        lock.withLock {
            generation &+= 1
            return Input(self, generation)
        }
    }

    func invalidate() {
        lock.withLock { generation &+= 1 }
    }

    private func feed(_ name: String) -> Feed {
        if let known = feeds[name] { return known }
        let channel = Feed()
        feeds[name] = channel
        return channel
    }

    private func receive(_ name: String, _ token: UInt64, _ event: TopicUpdate) {
        lock.withLock {
            guard token == generation else { return }
            // Transient streams are requested explicitly. A delayed update
            // after the last subscriber leaves must not recreate their cache.
            if name.contains(":"), feeds[name] == nil { return }
            let channel = feed(name)
            if name == "rooms" {
                if channel.consumers.isEmpty && !channel.observed { channel.bootstrap.append(event) }
            } else if !name.hasPrefix("timeline:"), event.kind == "snapshot" || name == "signedOut" {
                channel.snapshot = event
            }
            for receiver in channel.consumers.values { receiver.yield(event) }
        }
    }

    func stream(_ name: String, onEnd: (@Sendable () -> Void)? = nil) -> AsyncStream<TopicUpdate> {
        let id = UUID()
        let replaceable = ["session", "crypto", "spaces", "history"].contains(name) || name.hasPrefix("typing:")
        let pair = AsyncStream<TopicUpdate>.makeStream(bufferingPolicy: replaceable ? .bufferingNewest(1) : .unbounded)
        // Registration and replay share one critical section with publication.
        // Otherwise an arriving delta could be delivered before its snapshot.
        lock.withLock {
            let channel = feed(name)
            channel.observed = true
            channel.consumers[id] = pair.continuation
            if let snapshot = channel.snapshot { pair.continuation.yield(snapshot) }
            for event in channel.bootstrap { pair.continuation.yield(event) }
            channel.bootstrap = []
        }
        pair.continuation.onTermination = { [weak self] _ in
            self?.remove(name, id)
            onEnd?()
        }
        return pair.stream
    }

    private func remove(_ name: String, _ id: UUID) {
        lock.withLock {
            guard let channel = feeds[name] else { return }
            channel.consumers[id] = nil
            if channel.consumers.isEmpty && name.contains(":") { feeds[name] = nil }
        }
    }

    func reset() {
        let old = lock.withLock {
            generation &+= 1
            defer { feeds.removeAll() }
            return feeds.values.flatMap { $0.consumers.values }
        }
        for receiver in old { receiver.finish() }
    }
}

/// What went wrong, in words to show: the engine's errors as Chat's.
nonisolated struct ChatError: LocalizedError, Sendable {
    let message: String
    /// The server's Matrix error code (`M_FORBIDDEN`).
    var errcode: String?
    /// The HTTP status the server answered.
    var status: Int?
    /// The server's answer, as JSON text.
    var bodyText: String?
    /// No answer came: offline, or timed out.
    var network = false

    var errorDescription: String? { message }
    /// The server's answer, as JSON.
    var body: [String: Any]? { bodyText.flatMap { try? JSONSerialization.jsonObject(with: Data($0.utf8)) as? [String: Any] } }

    init(_ message: String) { self.message = message }

    init(_ e: EngineError) {
        switch e {
        case .Failed(let message, let errcode, let status, let body, let network):
            self.message = message
            self.errcode = errcode
            self.status = status.map(Int.init)
            bodyText = body
            self.network = network
        }
    }
}

/// Runs an engine call, its error as Chat's.
@inline(__always)
nonisolated func translating<T>(_ run: () async throws -> T) async throws -> T {
    do { return try await run() } catch let e as EngineError { throw ChatError(e) }
}

/// One logical account across foreground transitions. Store opens and closes
/// are serial. A suspended foreground call is cancellable and a failed reopen
/// completes every outstanding waiter.
nonisolated final class EngineClient: @unchecked Sendable {
    let account: Account
    let topics: Topics
    let sync: Bool
    let dir: String
    let userId: String
    let deviceId: String
    let homeserver: String

    private let lock = NSLock()
    private var current: Engine?
    private var barrier: Task<Void, Never>?
    private var waiters: [UUID: CheckedContinuation<Engine, Error>] = [:]
    private var failure: ChatError?
    private var ended = false
    private var interests: [String: Set<UUID>] = [:]

    private init(_ engine: Engine, account: Account, topics: Topics, sync: Bool) {
        self.account = account
        self.topics = topics
        self.sync = sync
        self.dir = account.dir
        userId = engine.userId()
        deviceId = engine.deviceId()
        homeserver = engine.homeserver()
        current = engine
    }

    static func open(_ account: Account, sync: Bool, topics: Topics) async throws -> EngineClient {
        let engine = try await create(account, sync, topics)
        return EngineClient(engine, account: account, topics: topics, sync: sync)
    }

    private static func create(_ account: Account, _ sync: Bool, _ topics: Topics) async throws -> Engine {
        let listener = topics.listener()
        return try await translating {
            try await Engine.open(dir: account.dir, key: account.keyBytes, sync: sync, listener: listener)
        }
    }

    var isOpen: Bool { lock.withLock { current != nil } }

    private func live() async throws -> Engine {
        try Task.checkCancellation()
        if let value = lock.withLock({ current }) { return value }
        let id = UUID()
        return try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { continuation in
                lock.withLock {
                    if Task.isCancelled || ended { continuation.resume(throwing: CancellationError()) }
                    else if let current { continuation.resume(returning: current) }
                    else if let failure { continuation.resume(throwing: failure) }
                    else { waiters[id] = continuation }
                }
            }
        } onCancel: {
            let waiter = self.lock.withLock { self.waiters.removeValue(forKey: id) }
            waiter?.resume(throwing: CancellationError())
        }
    }

    private func transition(_ operation: @escaping @Sendable () async throws -> Void) async throws {
        let change = lock.withLock {
            let predecessor = barrier
            let task = Task {
                await predecessor?.value
                try await operation()
            }
            barrier = Task { _ = await task.result }
            return task
        }
        try await change.value
    }

    private func finishWaiters(_ result: Result<Engine, Error>) {
        let pending = lock.withLock {
            defer { waiters = [:] }
            return waiters.values
        }
        for waiter in pending { waiter.resume(with: result) }
    }

    private func suspend(ending: Bool) async {
        let old = lock.withLock {
            if ending { ended = true }
            defer { current = nil }
            return current
        }
        topics.invalidate()
        if ending { finishWaiters(.failure(CancellationError())) }
        await old?.close()
    }

    func pause() async { try? await transition { await self.suspend(ending: false) } }
    func finish() async { try? await transition { await self.suspend(ending: true) } }

    private func reopen() async throws {
        if lock.withLock({ ended }) { throw CancellationError() }
        guard !isOpen else { return }
        lock.withLock { failure = nil }
        do {
            let next = try await Self.create(account, sync, topics)
            let active = lock.withLock {
                current = next
                return Array(interests.keys)
            }
            for topic in active { begin(topic, engine: next) }
            finishWaiters(.success(next))
        } catch {
            let reason = ChatError(error.localizedDescription)
            lock.withLock { failure = reason }
            finishWaiters(.failure(reason))
            throw error
        }
    }

    func resume() async throws { try await transition { try await self.reopen() } }

    func wake() { lock.withLock { current }?.wake() }

    func logout() async throws {
        try await transition {
            try await self.reopen()
            let engine = try await self.live()
            self.lock.withLock { self.ended = true; self.current = nil }
            self.topics.invalidate()
            self.finishWaiters(.failure(CancellationError()))
            try await translating { try await engine.logout(dir: self.dir) }
        }
    }

    func updates(_ topic: String) -> AsyncStream<TopicUpdate> { topics.stream(topic) }

    func decoded<T: Decodable & Sendable>(_ input: AsyncStream<TopicUpdate>, as type: T.Type) -> AsyncStream<T> {
        let (stream, output) = AsyncStream<T>.makeStream()
        let reader = Task.detached(priority: .userInitiated) {
            let decoder = JSONDecoder()
            defer { output.finish() }
            for await item in input {
                if Task.isCancelled { break }
                do {
                    let change = try decoder.decode(type, from: item.data)
                    if case .terminated = output.yield(change) { break }
                } catch {
                    engineLog.error("Invalid update for \(String(describing: type), privacy: .public)")
                }
            }
        }
        output.onTermination = { _ in reader.cancel() }
        return stream
    }

    private func begin(_ topic: String, engine: Engine) {
        Task { [weak self] in
            guard let self, lock.withLock({ current === engine && interests[topic] != nil }) else { return }
            do {
                try await engine.subscribe(topic: topic)
                lock.withLock {
                    if current === engine && interests[topic] == nil { engine.unsubscribe(topic: topic) }
                }
            } catch {
                engineLog.error("Subscription failed: \(error.localizedDescription, privacy: .private)")
            }
        }
    }

    private func leave(_ topic: String, _ id: UUID) {
        lock.withLock {
            guard interests[topic]?.remove(id) != nil, interests[topic]?.isEmpty == true else { return }
            interests[topic] = nil
            current?.unsubscribe(topic: topic)
        }
    }

    func watch(_ topic: String) -> AsyncStream<TopicUpdate> {
        let id = UUID()
        let stream = topics.stream(topic) { [weak self] in self?.leave(topic, id) }
        let (engine, first) = lock.withLock {
            interests[topic, default: []].insert(id)
            return (current, interests[topic]?.count == 1)
        }
        if let engine {
            if first { begin(topic, engine: engine) }
            else if topic.hasPrefix("timeline:") {
                Task { [weak self] in _ = try? await self?.call("timelineSnapshot", ["topic": topic]) }
            }
        }
        return stream
    }


    // MARK: Calls

    static func json(_ arg: Any?) throws -> String {
        guard let arg, !(arg is NSNull) else { return "" }
        return String(decoding: try JSONSerialization.data(withJSONObject: arg, options: [.fragmentsAllowed]), as: UTF8.self)
    }

    /// Any request of the web app's (protocol.ts `Api`): its argument and answer as JSON values.
    @discardableResult
    func call(_ method: String, _ arg: Any? = nil) async throws -> Any? {
        let json = try Self.json(arg)
        let e = try await live()
        let out = try await translating { try await e.call(method: method, arg: json) }
        return out.isEmpty ? nil : try JSONSerialization.jsonObject(with: Data(out.utf8), options: [.fragmentsAllowed])
    }

    /// The same, its answer decoded.
    func call<T: Decodable>(_ method: String, _ arg: Any? = nil, as: T.Type) async throws -> T {
        let json = try Self.json(arg)
        let e = try await live()
        let out = try await translating { try await e.call(method: method, arg: json) }
        return try JSONDecoder().decode(T.self, from: Data(out.utf8))
    }

    /// A client-server API request the engine has no call for, as the session (it refreshes the
    /// token and waits out rate limits).
    @discardableResult
    func api(_ method: String, _ path: String, _ body: Any? = nil) async throws -> Any? {
        var arg: [String: Any] = ["method": method, "path": path]
        if let body { arg["body"] = body }
        return try await call("api", arg)
    }

    // MARK: Media

    /// Media bytes: an `mxc://` address or a message's media source; a thumbnail of `size` pixels
    /// square, or the whole file.
    func media(_ source: String, size: Int? = nil, animated: Bool = false, reload: Bool = false) async throws -> (data: Data, mimetype: String?) {
        let e = try await live()
        let m = try await translating { try await e.media(source: source, width: size.map(UInt32.init), height: size.map(UInt32.init), animated: animated, reload: reload) }
        return (m.data, m.mimetype)
    }

    /// Uploads to the media repository: its `mxc://` address.
    func upload(_ data: Data, mimetype: String) async throws -> String {
        let e = try await live()
        return try await translating { try await e.uploadMedia(data: data, mimetype: mimetype) }
    }

    /// Sends a file (`args` as protocol.ts `OutgoingAttachment` without its bytes).
    func sendAttachment(_ args: [String: Any], data: Data, thumbnail: Data?) async throws {
        let json = try Self.json(args)
        let e = try await live()
        try await translating { try await e.sendAttachment(args: json, data: data, thumbnail: thumbnail) }
    }

}
