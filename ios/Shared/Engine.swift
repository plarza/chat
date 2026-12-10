import ChatEngine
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
    func save() { Keychain.save(Self.keychain, self) }
    static func delete() { Keychain.delete(keychain) }

    /// A new account's: a fresh folder and key.
    static func new() -> Account {
        var bytes = [UInt8](repeating: 0, count: 32)
        _ = SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes)
        return Account(folder: "chat/\(UUID().uuidString)", key: Data(bytes).base64EncodedString())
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

/// What the engine emits, handed to whoever watches each topic. Updates on a topic nobody watches
/// yet are kept for its first watcher (the room list arrives as the store opens, before the app's
/// models listen); after that, only its latest snapshot is. Not a timeline's: its diffs go from
/// one version of its list to the next, so a snapshot kept from before would be the wrong list to
/// apply them to. A timeline's watcher has its list from the engine (`EngineClient.watch`).
nonisolated final class Topics: Listener, @unchecked Sendable {
    private let lock = NSLock()
    private var watchers: [String: [UUID: AsyncStream<TopicUpdate>.Continuation]] = [:]
    private var waiting: [String: [TopicUpdate]] = [:]
    private var snapshots: [String: TopicUpdate] = [:]
    /// Topics that have had a watcher: their updates are no longer kept for one.
    private var watched = Set<String>()

    func emit(topic: String, kind: String, payload: String) {
        let update = TopicUpdate(kind: kind, data: Data(payload.utf8))
        let kept = !Self.isTimeline(topic)
        let to: [AsyncStream<TopicUpdate>.Continuation] = lock.withLock {
            if kind == "snapshot", kept { snapshots[topic] = update }
            let list = watchers[topic].map { Array($0.values) } ?? []
            if kept, list.isEmpty, !watched.contains(topic), kind != "event" || topic == "signedOut" {
                var w = waiting[topic, default: []]
                if kind == "snapshot" { w = [] }
                if w.count < 5000 { w.append(update) }
                waiting[topic] = w
            }
            return list
        }
        for c in to { c.yield(update) }
    }

    static func isTimeline(_ topic: String) -> Bool { topic.hasPrefix("timeline:") }

    /// Every update on `topic` from now on, after what was kept for it.
    func stream(_ topic: String) -> AsyncStream<TopicUpdate> {
        let (stream, continuation) = AsyncStream.makeStream(of: TopicUpdate.self)
        let id = UUID()
        let replay: [TopicUpdate] = lock.withLock {
            watchers[topic, default: [:]][id] = continuation
            watched.insert(topic)
            if let w = waiting.removeValue(forKey: topic), !w.isEmpty { return w }
            return snapshots[topic].map { [$0] } ?? []
        }
        for u in replay { continuation.yield(u) }
        continuation.onTermination = { [weak self] _ in
            self?.lock.withLock { _ = self?.watchers[topic]?.removeValue(forKey: id) }
        }
        return stream
    }

    /// Watchers of `topic` right now.
    func count(_ topic: String) -> Int { lock.withLock { watchers[topic]?.count ?? 0 } }

    func reset() {
        let all: [AsyncStream<TopicUpdate>.Continuation] = lock.withLock {
            defer { watchers = [:]; waiting = [:]; snapshots = [:]; watched = [] }
            return watchers.values.flatMap(\.values)
        }
        for c in all { c.finish() }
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

/// An account, open: syncing (the app) or just looking (the notification extension). It stays
/// the same object while the app goes to the background and back: the engine under it closes
/// (iOS kills an app that's suspended holding a lock on a file it shares) and opens again, and
/// what was watched is watched again. A call made while it's closed waits for it to open.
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
    private var waiting: [CheckedContinuation<Engine, Never>] = []
    /// Topics started in the engine (a timeline, typing), by how many watch them.
    private var started: [String: Int] = [:]

    private init(engine: Engine, account: Account, topics: Topics, sync: Bool) {
        current = engine
        self.account = account
        self.topics = topics
        self.sync = sync
        dir = account.dir
        userId = engine.userId()
        deviceId = engine.deviceId()
        homeserver = engine.homeserver()
    }

    /// Opens an account's store: its session, or the sign-in that just finished.
    static func open(_ account: Account, sync: Bool, topics: Topics) async throws -> EngineClient {
        let engine = try await Self.engine(account, sync: sync, topics: topics)
        return EngineClient(engine: engine, account: account, topics: topics, sync: sync)
    }

    private static func engine(_ account: Account, sync: Bool, topics: Topics) async throws -> Engine {
        let dir = account.dir
        return try await translating { try await Engine.open(dir: dir, key: account.keyBytes, sync: sync, listener: topics) }
    }

    /// The engine, once it's open.
    private func live() async -> Engine {
        if let e = lock.withLock({ current }) { return e }
        return await withCheckedContinuation { c in
            let now: Engine? = lock.withLock {
                if let e = current { return e }
                waiting.append(c)
                return nil
            }
            if let now { c.resume(returning: now) }
        }
    }

    var isOpen: Bool { lock.withLock { current != nil } }

    /// Closes the engine: syncing stops and the store is let go. Answers once it has.
    func pause() async {
        guard let e = lock.withLock({ () -> Engine? in defer { current = nil }; return current }) else { return }
        await e.close()
    }

    /// Opens it again, and starts again what was watched.
    func resume() async throws {
        guard !isOpen else { return }
        let e = try await Self.engine(account, sync: sync, topics: topics)
        let (wake, topics): ([CheckedContinuation<Engine, Never>], [String]) = lock.withLock {
            current = e
            defer { waiting = [] }
            return (waiting, Array(started.keys))
        }
        for t in topics { try? await e.subscribe(topic: t) }
        for c in wake { c.resume(returning: e) }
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
        let e = await live()
        let out = try await translating { try await e.call(method: method, arg: json) }
        return out.isEmpty ? nil : try JSONSerialization.jsonObject(with: Data(out.utf8), options: [.fragmentsAllowed])
    }

    /// The same, its answer decoded.
    func call<T: Decodable>(_ method: String, _ arg: Any? = nil, as: T.Type) async throws -> T {
        let json = try Self.json(arg)
        let e = await live()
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

    // MARK: Topics

    /// A topic the engine always sends (`session`, `rooms`, `crypto`, `upload:…`).
    func updates(_ topic: String) -> AsyncStream<TopicUpdate> { topics.stream(topic) }

    /// A topic's updates read as `T`, off the main thread: a timeline's snapshot can be large.
    func decoded<T: Decodable & Sendable>(_ stream: AsyncStream<TopicUpdate>, as type: T.Type) -> AsyncStream<T> {
        let (out, continuation) = AsyncStream.makeStream(of: T.self, bufferingPolicy: .unbounded)
        let reader = Task.detached(priority: .userInitiated) {
            for await u in stream {
                do { continuation.yield(try JSONDecoder().decode(T.self, from: u.data)) } catch {
                    engineLog.error("couldn't read \(String(describing: T.self), privacy: .public): \(String(describing: error), privacy: .public)")
                }
            }
            continuation.finish()
        }
        continuation.onTermination = { _ in reader.cancel() }
        return out
    }

    /// A topic the engine starts for its first watcher and stops after its last (`timeline:…`,
    /// `typing:…`): its updates while the stream is read.
    func watch(_ topic: String) -> AsyncStream<TopicUpdate> {
        let inner = topics.stream(topic)
        let first: Bool = lock.withLock {
            started[topic, default: 0] += 1
            return started[topic] == 1
        }
        if first {
            Task { let e = await live(); try? await e.subscribe(topic: topic) }
        } else if Topics.isTimeline(topic) {
            // Its list as it is now, for this watcher too (and the others, who keep theirs).
            Task { [weak self] in _ = try? await self?.call("timelineSnapshot", ["topic": topic]) }
        }
        let (stream, continuation) = AsyncStream.makeStream(of: TopicUpdate.self)
        let reader = Task {
            for await u in inner { continuation.yield(u) }
            continuation.finish()
        }
        continuation.onTermination = { [weak self] _ in
            reader.cancel()
            guard let self else { return }
            let (last, e): (Bool, Engine?) = self.lock.withLock {
                self.started[topic, default: 1] -= 1
                if self.started[topic] == 0 { self.started[topic] = nil; return (true, self.current) }
                return (false, nil)
            }
            if last { e?.unsubscribe(topic: topic) }
        }
        return stream
    }

    // MARK: Media

    /// Media bytes: an `mxc://` address or a message's media source; a thumbnail of `size` pixels
    /// square, or the whole file.
    func media(_ source: String, size: Int? = nil, animated: Bool = false) async throws -> (data: Data, mimetype: String?) {
        let e = await live()
        let m = try await translating { try await e.media(source: source, width: size.map(UInt32.init), height: size.map(UInt32.init), animated: animated) }
        return (m.data, m.mimetype)
    }

    /// Uploads to the media repository: its `mxc://` address.
    func upload(_ data: Data, mimetype: String) async throws -> String {
        let e = await live()
        return try await translating { try await e.uploadMedia(data: data, mimetype: mimetype) }
    }

    /// Sends a file (`args` as protocol.ts `OutgoingAttachment` without its bytes).
    func sendAttachment(_ args: [String: Any], data: Data, thumbnail: Data?) async throws {
        let json = try Self.json(args)
        let e = await live()
        try await translating { try await e.sendAttachment(args: json, data: data, thumbnail: thumbnail) }
    }

    // MARK: Lifecycle

    /// The network came back, or the app came to the front: sync now.
    func wake() { lock.withLock { current }?.wake() }

    /// Signs out at the server and deletes the store.
    func logout() async throws {
        let e = await live()
        let dir = dir
        try await translating { try await e.logout(dir: dir) }
        lock.withLock { current = nil }
    }
}
