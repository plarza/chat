import Foundation
import Network
import UniformTypeIdentifiers

/// Serves the bundled web app (`web/` in the bundle) on `http://localhost:<port>/`, inside the app.
///
/// Loopback rather than a custom URL scheme: WebKit gives a custom scheme an opaque origin and no
/// secure context, so no Web Locks, no `crypto.subtle` and no stable IndexedDB, all of which the
/// SDK needs. `localhost` is a secure context. The port is fixed so the origin, and with it the
/// SDK's stores, is the same on every launch. Every path that isn't a file is `index.html`.
nonisolated final class AppServer: @unchecked Sendable {
    static let port: UInt16 = 47_823
    static let origin = URL(string: "http://localhost:\(port)/")!
    static let shared = AppServer()

    private let root = Bundle.main.resourceURL!.appending(path: "web", directoryHint: .isDirectory)
    private let queue = DispatchQueue(label: "network.aza.chat.server", qos: .userInitiated, attributes: .concurrent)
    private var listener: NWListener?
    private let lock = NSLock()
    /// Files already mapped, by path: the SDK's ~50 MB wasm is mapped once, not on every load.
    private var cache: [String: Data] = [:]

    /// Starts listening, or starts again after iOS closed the socket while the app was suspended.
    /// Returns once the port is open, so the page can load straight after.
    func start() async {
        if lock.withLock({ listener?.state == .ready }) { return }
        for attempt in 0..<20 {
            if await listen() { return }
            try? await Task.sleep(for: .milliseconds(50 * (attempt + 1)))
        }
    }

    private func listen() async -> Bool {
        let params = NWParameters.tcp
        params.allowLocalEndpointReuse = true
        // Only this device: the loopback interface, never the Wi-Fi.
        params.requiredInterfaceType = .loopback
        guard let listener = try? NWListener(using: params, on: NWEndpoint.Port(rawValue: Self.port)!) else { return false }
        lock.withLock {
            self.listener?.cancel()
            self.listener = listener
        }
        listener.newConnectionHandler = { [weak self] connection in self?.serve(connection) }
        return await withCheckedContinuation { done in
            let once = Once()
            listener.stateUpdateHandler = { [weak self] state in
                switch state {
                case .ready: once.run { done.resume(returning: true) }
                case .failed(let error):
                    NSLog("[server] listener failed: \(error)")
                    // iOS reclaims the socket while the app is suspended: listen again.
                    if !once.run({ done.resume(returning: false) }) { Task { await self?.start() } }
                case .cancelled: once.run { done.resume(returning: false) }
                default: break
                }
            }
            listener.start(queue: queue)
        }
    }

    // MARK: HTTP/1.1, just enough: GET and HEAD, keep-alive, byte ranges.

    private func serve(_ connection: NWConnection) {
        guard case .hostPort(let host, _) = connection.endpoint, Self.isLoopback(host) else { return connection.cancel() }
        connection.start(queue: queue)
        read(connection, buffer: Data())
    }

    private func read(_ connection: NWConnection, buffer: Data) {
        connection.receive(minimumIncompleteLength: 1, maximumLength: 64 * 1024) { [weak self] data, _, done, error in
            guard let self else { return connection.cancel() }
            var buffer = buffer
            if let data { buffer.append(data) }
            if let end = buffer.firstRange(of: Data("\r\n\r\n".utf8)) {
                let head = String(decoding: buffer[..<end.lowerBound], as: UTF8.self)
                let rest = Data(buffer[end.upperBound...])
                self.respond(to: head, on: connection) { self.read(connection, buffer: rest) }
            } else if done || error != nil || buffer.count > 256 * 1024 {
                connection.cancel()
            } else {
                self.read(connection, buffer: buffer)
            }
        }
    }

    private func respond(to head: String, on connection: NWConnection, then next: @escaping @Sendable () -> Void) {
        let lines = head.split(separator: "\r\n", omittingEmptySubsequences: false)
        let parts = lines.first?.split(separator: " ") ?? []
        guard parts.count >= 2 else { return connection.cancel() }
        let method = String(parts[0])
        var headers: [String: String] = [:]
        for line in lines.dropFirst() {
            guard let colon = line.firstIndex(of: ":") else { continue }
            headers[line[..<colon].lowercased()] = line[line.index(after: colon)...].trimmingCharacters(in: .whitespaces)
        }
        let rawPath = String(parts[1]).split(separator: "?", maxSplits: 1).first.map(String.init) ?? "/"
        let path = rawPath.removingPercentEncoding ?? rawPath

        guard method == "GET" || method == "HEAD" else {
            return send(status: "405 Method Not Allowed", headers: ["Content-Length": "0"], body: nil, on: connection, then: next)
        }
        guard !path.contains("..") else {
            return send(status: "404 Not Found", headers: ["Content-Length": "0"], body: nil, on: connection, then: next)
        }
        let (file, data) = load(path)
        guard let data else {
            return send(status: "404 Not Found", headers: ["Content-Length": "0"], body: nil, on: connection, then: next)
        }
        var out: [String: String] = [
            "Content-Type": Self.mimeType(file.pathExtension),
            "Accept-Ranges": "bytes",
            // Hashed bundles never change; anything else might with an update of the app.
            "Cache-Control": path.hasPrefix("/_app/immutable/") ? "public, max-age=31536000, immutable" : "no-cache",
        ]
        var status = "200 OK"
        var body = data
        if let range = headers["range"], let (lo, hi) = Self.parseRange(range, count: data.count) {
            status = "206 Partial Content"
            body = data.subdata(in: lo..<(hi + 1))
            out["Content-Range"] = "bytes \(lo)-\(hi)/\(data.count)"
        }
        out["Content-Length"] = String(body.count)
        send(status: status, headers: out, body: method == "HEAD" ? nil : body, on: connection, then: next)
    }

    private func load(_ path: String) -> (URL, Data?) {
        var file = root.appending(path: String(path.drop(while: { $0 == "/" })))
        var isDir: ObjCBool = false
        if !FileManager.default.fileExists(atPath: file.path, isDirectory: &isDir) || isDir.boolValue {
            file = root.appending(path: "index.html")
        }
        lock.lock()
        defer { lock.unlock() }
        if let hit = cache[file.path] { return (file, hit) }
        let data = try? Data(contentsOf: file, options: .alwaysMapped)
        if let data { cache[file.path] = data }
        return (file, data)
    }

    private func send(status: String, headers: [String: String], body: Data?, on connection: NWConnection, then next: @escaping @Sendable () -> Void) {
        var head = "HTTP/1.1 \(status)\r\n"
        for (k, v) in headers { head += "\(k): \(v)\r\n" }
        head += "Connection: keep-alive\r\n\r\n"
        connection.send(content: Data(head.utf8), isComplete: false, completion: .contentProcessed { _ in })
        connection.send(content: body ?? Data(), isComplete: false, completion: .contentProcessed { error in
            if error == nil { next() } else { connection.cancel() }
        })
    }

    private static func isLoopback(_ host: NWEndpoint.Host) -> Bool {
        switch host {
        case .ipv4(let a): a == .loopback
        case .ipv6(let a): a == .loopback || a.asIPv4 == .loopback
        case .name(let n, _): n == "localhost"
        @unknown default: false
        }
    }

    private static func parseRange(_ header: String, count: Int) -> (Int, Int)? {
        guard header.hasPrefix("bytes="), count > 0 else { return nil }
        let spec = header.dropFirst(6).split(separator: ",").first ?? ""
        let ends = spec.split(separator: "-", maxSplits: 1, omittingEmptySubsequences: false)
        guard ends.count == 2 else { return nil }
        if ends[0].isEmpty, let n = Int(ends[1]) { return (max(0, count - n), count - 1) }
        guard let lo = Int(ends[0]), lo < count else { return nil }
        let hi = Int(ends[1]).map { min($0, count - 1) } ?? count - 1
        return lo <= hi ? (lo, hi) : nil
    }

    static func mimeType(_ ext: String) -> String {
        switch ext.lowercased() {
        case "html": "text/html; charset=utf-8"
        case "js", "mjs": "text/javascript; charset=utf-8"
        case "css": "text/css; charset=utf-8"
        case "wasm": "application/wasm"
        case "json", "map": "application/json"
        case "webmanifest": "application/manifest+json"
        case "svg": "image/svg+xml"
        case "woff2": "font/woff2"
        default: UTType(filenameExtension: ext)?.preferredMIMEType ?? "application/octet-stream"
        }
    }
}

nonisolated private final class Once: @unchecked Sendable {
    private let lock = NSLock()
    private var done = false
    /// Runs `body` the first time only; false when it had already run.
    @discardableResult func run(_ body: () -> Void) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        guard !done else { return false }
        done = true
        body()
        return true
    }
}
