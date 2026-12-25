import AzaStoreRows
import ChatEngine
import CryptoKit
import Foundation
import os

nonisolated let engineLog = Logger(subsystem: "network.aza.chat", category: "engine")

// Chat's engine (sdk/, the same Rust the web app runs as wasm), as the app and its notification
// extension use it: one account's store in the app group, opened with a key from the Keychain.
// Every request is `call(method, argument)` with the web app's names (protocol.ts); lists come as
// rows (Rows.swift), and what a screen watches as updates to them.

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

nonisolated extension Bytes {
    /// Read in place: the buffer lives as long as anything that came from it.
    var update: Update { Update(base: UnsafeRawPointer(bitPattern: UInt(address())) ?? UnsafeRawPointer(bitPattern: 8)!, count: Int(count()), owner: self) }

    /// The bytes themselves, not copied.
    var data: Data {
        let n = Int(count())
        guard n > 0, let at = UnsafeMutableRawPointer(bitPattern: UInt(address())) else { return Data() }
        return Data(bytesNoCopy: at, count: n, deallocator: .custom { _, _ in withExtendedLifetime(self) {} })
    }
}

/// What a topic says next: the changes to its list since the last time.
nonisolated struct TopicUpdate: Sendable {
    let changes: [Change]
    /// The first since the engine opened: what was shown before it goes.
    let first: Bool

    /// A state (`session`, `typing:…`): its value.
    func decoded<T: Decodable>(_ type: T.Type) -> T? {
        guard let row = changes.first?.rows.first else { return nil }
        do { return try row.withBytes(0) { try JSONDecoder().decode(type, from: Data($0)) } } catch {
            engineLog.error("couldn't read \(String(describing: type), privacy: .public)")
            return nil
        }
    }
}

/// A topic, for as long as it's iterated: across the background, where the engine is closed, and
/// until the account is. Waiting for the next update is what makes the engine look, so a busy
/// screen gets one update for many changes. It ends when the topic can't be opened.
nonisolated struct TopicUpdates: AsyncSequence, Sendable {
    let client: EngineClient
    let topic: String

    func makeAsyncIterator() -> Iterator { Iterator(client: client, topic: topic) }

    struct Iterator: AsyncIteratorProtocol {
        let client: EngineClient
        let topic: String
        private var engine: Engine?
        private var watch: Watch?

        init(client: EngineClient, topic: String) {
            self.client = client
            self.topic = topic
        }

        mutating func next() async -> TopicUpdate? {
            while !Task.isCancelled {
                do {
                    if watch == nil {
                        let open = try await client.live(after: engine)
                        (engine, watch) = (open, try await open.watch(topic: topic))
                    }
                    if let bytes = try await watch?.next() {
                        let update = bytes.update
                        return TopicUpdate(changes: update.changes, first: update.version == 1)
                    }
                    // Closed: it goes on when the engine opens again.
                    watch = nil
                } catch {
                    return nil
                }
            }
            return nil
        }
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

    private init(_ engine: Engine, account: Account, sync: Bool) {
        self.account = account
        self.sync = sync
        self.dir = account.dir
        userId = engine.userId()
        deviceId = engine.deviceId()
        homeserver = engine.homeserver()
        current = engine
    }

    static func open(_ account: Account, sync: Bool) async throws -> EngineClient {
        let engine = try await create(account, sync)
        return EngineClient(engine, account: account, sync: sync)
    }

    private static func create(_ account: Account, _ sync: Bool) async throws -> Engine {
        // The engine's own log is made before anything else is.
        start()
        return try await translating { try await Engine.open(dir: account.dir, key: account.keyBytes, sync: sync) }
    }

    var isOpen: Bool { lock.withLock { current != nil } }
    /// Asks the open engine something it answers at once, on this thread; nothing while it's closed.
    func now<T>(_ ask: (Engine) throws -> T) -> T? { lock.withLock { current }.flatMap { try? ask($0) } }

    /// The open engine, waiting while it's closed. `after`: another than this one.
    fileprivate func live(after old: Engine? = nil) async throws -> Engine {
        try Task.checkCancellation()
        let id = UUID()
        return try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { continuation in
                lock.withLock {
                    if Task.isCancelled || ended { continuation.resume(throwing: CancellationError()) }
                    else if let current, current !== old { continuation.resume(returning: current) }
                    else if current == nil, let failure { continuation.resume(throwing: failure) }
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
            let next = try await Self.create(account, sync)
            lock.withLock { current = next }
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
            self.finishWaiters(.failure(CancellationError()))
            try await translating { try await engine.logout(dir: self.dir) }
        }
    }

    /// Watches a topic, for as long as the answer is iterated.
    func updates(_ topic: String) -> TopicUpdates { TopicUpdates(client: self, topic: topic) }

    /// A topic's state, each time it changes.
    func states<T: Decodable & Sendable>(_ topic: String, as type: T.Type) -> AsyncStream<T> {
        let updates = updates(topic)
        let (stream, output) = AsyncStream<T>.makeStream(bufferingPolicy: .bufferingNewest(1))
        let reader = Task.detached(priority: .userInitiated) {
            defer { output.finish() }
            for await u in updates {
                if let value = u.decoded(type), case .terminated = output.yield(value) { break }
            }
        }
        output.onTermination = { _ in reader.cancel() }
        return stream
    }

    // MARK: Calls

    static func json(_ arg: Any?) throws -> String {
        guard let arg, !(arg is NSNull) else { return "" }
        return String(decoding: try JSONSerialization.data(withJSONObject: arg, options: [.fragmentsAllowed]), as: UTF8.self)
    }

    /// What was asked for is done, also when whoever asked has gone: a message isn't half sent.
    private func ask(_ method: String, _ json: String) async throws -> String {
        let e = try await live()
        return try await Task { try await translating { try await e.call(method: method, arg: json) } }.value
    }

    /// Any request of the web app's (protocol.ts `Api`): its argument and answer as JSON values.
    @discardableResult
    func call(_ method: String, _ arg: Any? = nil) async throws -> Any? {
        let out = try await ask(method, Self.json(arg))
        return out.isEmpty ? nil : try JSONSerialization.jsonObject(with: Data(out.utf8), options: [.fragmentsAllowed])
    }

    /// The same, its answer decoded.
    func call<T: Decodable>(_ method: String, _ arg: Any? = nil, as: T.Type) async throws -> T {
        try JSONDecoder().decode(T.self, from: Data(try await ask(method, Self.json(arg)).utf8))
    }

    /// A request whose answer is a list. It stops when the task that asks is cancelled.
    func list(_ method: String, _ arg: Any? = nil) async throws -> [Change] {
        let json = try Self.json(arg)
        let e = try await live()
        return try await translating { try await e.list(method: method, arg: json) }.update.changes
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
        return (m.data.data, m.mimetype)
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
        try await Task { try await translating { try await e.sendAttachment(args: json, data: data, thumbnail: thumbnail) } }.value
    }

}
