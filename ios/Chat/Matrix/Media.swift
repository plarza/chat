import ImageIO
import SwiftUI
import UIKit
import UniformTypeIdentifiers

/// Images from the homeserver: the engine fetches, decrypts and caches them; decoded images stay
/// in memory, keyed by source and size, so scrolling back never decodes twice.
nonisolated final class Media: @unchecked Sendable {
    static let shared = Media()

    private let lock = NSLock()
    private var _client: EngineClient?
    private let originals: NSCache<NSString, NSData> = {
        let cache = NSCache<NSString, NSData>()
        cache.totalCostLimit = 48 * 1024 * 1024
        return cache
    }()
    private let cache: NSCache<NSString, UIImage> = {
        let images = NSCache<NSString, UIImage>()
        images.totalCostLimit = 40 * 1024 * 1024
        images.countLimit = 384
        return images
    }()
    private struct Request {
        let id: UUID
        let task: Task<UIImage?, Never>
    }
    private var inflight: [String: Request] = [:]

    var client: EngineClient? {
        get { lock.withLock { _client } }
        set {
            let old = lock.withLock {
                guard _client !== newValue else { return [Request]() }
                _client = newValue
                cache.removeAllObjects()
                originals.removeAllObjects()
                defer { inflight.removeAll() }
                return Array(inflight.values)
            }
            for request in old { request.task.cancel() }
            LinkPreviews.shared.reset()
        }
    }

    func cached(_ key: String) -> UIImage? { cache.object(forKey: key as NSString) }

    static func key(mxc: String?, json: String?, size: CGFloat?) -> String {
        "\(mxc ?? json ?? "")#\(size.map { UInt64(($0 * 3).rounded()) } ?? 0)"
    }

    /// An mxc:// URL (avatars) or a media source's JSON (messages), as a thumbnail of `size`
    /// points, or the original when `size` is nil.
    func image(mxc: String? = nil, json: String? = nil, size: CGFloat?, reload: Bool = false) async -> UIImage? {
        guard let source = mxc ?? json else { return nil }
        let key = Self.key(mxc: mxc, json: json, size: size)
        if !reload, let image = cached(key) { return image }
        let px = size.map { max(1, Int(($0 * 3).rounded())) }
        let request: Request? = lock.withLock {
            if let pending = inflight[key] { return pending }
            guard let engine = _client else { return nil }
            let id = UUID()
            let task = Task.detached(priority: .userInitiated) { [weak self] () -> UIImage? in
                guard let self else { return nil }
                defer {
                    lock.withLock { if inflight[key]?.id == id { inflight[key] = nil } }
                }
                guard !Task.isCancelled, let image = await Self.load(engine, source: source, limit: px, reload: reload),
                      !Task.isCancelled else { return nil }
                let ready = await image.byPreparingForDisplay() ?? image
                let cost = ready.cgImage.map { $0.bytesPerRow * $0.height } ?? Int(ready.size.width * ready.size.height * 4)
                return lock.withLock {
                    guard _client === engine && inflight[key]?.id == id else { return nil }
                    if cost < 16 * 1024 * 1024 { cache.setObject(ready, forKey: key as NSString, cost: cost) }
                    return ready
                }
            }
            let pending = Request(id: id, task: task)
            inflight[key] = pending
            return pending
        }
        let image = await request?.task.value
        return Task.isCancelled ? nil : image
    }

    /// EngineClient waits for an open store. Its HTTP layer handles rate
    /// limits and busy servers once for all consumers of the same request.
    private static func load(_ engine: EngineClient, source: String, limit: Int?, reload: Bool) async -> UIImage? {
        do {
            let bytes = try await engine.media(source, size: limit, reload: reload).data
            guard !Task.isCancelled else { return nil }
            if let image = decode(bytes, limit: limit) { return image }
        } catch {
            guard let status = (error as? ChatError)?.status,
                  [400, 404, 415, 501].contains(status) else { return nil }
        }
        // Some servers cannot thumbnail a format the device can display.
        // Encrypted and local media were already returned at original size.
        guard let limit, !Task.isCancelled else { return nil }
        if let data = source.data(using: .utf8),
           let record = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
           record["file"] != nil || record["local"] != nil { return nil }
        guard let bytes = try? await engine.media(source).data, !Task.isCancelled else { return nil }
        return decode(bytes, limit: limit)
    }

    /// Encrypted media may only be available at original resolution. Decode
    /// the pixels for the tile directly, with the file's orientation applied.
    private static func decode(_ data: Data, limit: Int?) -> UIImage? {
        guard let limit else { return UIImage(data: data) }
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true,
            kCGImageSourceThumbnailMaxPixelSize: limit
        ]
        guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary) else { return nil }
        return UIImage(cgImage: image)
    }
}

extension Media {
    func cachedOriginal(json: String) -> Data? { originals.object(forKey: json as NSString) as Data? }

    /// A moving picture needs its original bytes. Never let a late result
    /// from a signed-out account repopulate the new account's cache.
    func original(json: String) async -> Data? {
        if let hit = cachedOriginal(json: json) { return hit }
        guard let owner = client, let data = try? await owner.media(json).data, !Task.isCancelled else { return nil }
        return lock.withLock {
            guard _client === owner else { return nil }
            originals.setObject(data as NSData, forKey: json as NSString, cost: data.count)
            return data
        }
    }
}

/// A downloaded file, on disk while this is kept: deleted when it's let go.
nonisolated final class MediaFile: @unchecked Sendable {
    let url: URL
    private let directory: URL

    init(data: Data, filename: String, mimetype: String) throws {
        let fm = FileManager.default
        let dir = fm.temporaryDirectory.appending(component: UUID().uuidString, directoryHint: .isDirectory)
        var name = (filename as NSString).lastPathComponent
        let ext = UTType(mimeType: mimetype)?.preferredFilenameExtension
        if name.isEmpty || name == "." || name == ".." || name == "/" || name.utf8.count > 255 || name.utf8.contains(0) {
            name = "file"
        }
        if (name as NSString).pathExtension.isEmpty, let ext {
            if name.utf8.count + 1 + ext.utf8.count > 255 { name = "file" }
            name += "." + ext
        }
        directory = dir
        url = dir.appending(component: name, directoryHint: .notDirectory)
        try fm.createDirectory(at: dir, withIntermediateDirectories: false)
        do { try data.write(to: url) }
        catch {
            try? fm.removeItem(at: dir)
            throw error
        }
    }
    deinit { try? FileManager.default.removeItem(at: directory) }
}

extension Media {
    /// The whole file (a video to play or save), decrypted to a temporary file.
    @concurrent func file(json: String, filename: String, mimetype: String, reload: Bool = false) async -> MediaFile? {
        guard let owner = client, let result = try? await owner.media(json, reload: reload),
              !Task.isCancelled, owner === client else { return nil }
        let type = result.mimetype.flatMap { $0 == "application/octet-stream" ? nil : $0 } ?? mimetype
        let file = try? MediaFile(data: result.data, filename: filename, mimetype: type)
        return !Task.isCancelled && owner === client ? file : nil
    }
}

/// A homeserver image that fades in once loaded; one already in memory shows on the first frame,
/// so scrolling back never flashes a placeholder.
struct RemoteImage<Placeholder: View>: View {
    var mxc: String?
    var json: String?
    var size: CGFloat?
    var fit: Bool
    var placeholder: () -> Placeholder

    private struct Loaded {
        let key: String
        let image: UIImage
    }
    @State private var loaded: Loaded?

    init(mxc: String? = nil, json: String? = nil, size: CGFloat?, fit: Bool = false, @ViewBuilder placeholder: @escaping () -> Placeholder) {
        self.mxc = mxc
        self.json = json
        self.size = size
        self.fit = fit
        self.placeholder = placeholder
    }

    var body: some View {
        let key = Media.key(mxc: mxc, json: json, size: size)
        // A reused view can still hold the previous row's state for one frame.
        let current = loaded?.key == key ? loaded?.image : Media.shared.cached(key)
        ZStack {
            if let image = current {
                Image(uiImage: image).resizable().aspectRatio(contentMode: fit ? .fit : .fill)
                    .transition(.opacity.animation(.easeOut(duration: 0.15)))
            } else {
                placeholder()
            }
        }
        .task(id: key) {
            if loaded?.key == key { return }
            loaded = nil
            guard let image = await Media.shared.image(mxc: mxc, json: json, size: size),
                  !Task.isCancelled else { return }
            loaded = Loaded(key: key, image: image)
        }
    }
}

/// What a link shows: the homeserver fetches the page and reads its OpenGraph tags, as the web
/// app asks it to. Kept in memory once fetched.
nonisolated struct LinkInfo: Equatable, Sendable {
    var url: URL
    var title: String?
    var detail: String?
    var site: String?
    var image: String?
    var imageSize: CGSize?
}

nonisolated final class LinkPreviews: @unchecked Sendable {
    static let shared = LinkPreviews()
    private let lock = NSLock()
    private var done: [URL: LinkInfo?] = [:]
    private var order: [URL] = []
    private var jobs: [URL: (UUID, Task<LinkInfo?, Never>)] = [:]

    func reset() {
        let waiting = lock.withLock {
            done.removeAll()
            order.removeAll()
            defer { jobs.removeAll() }
            return Array(jobs.values)
        }
        Self.links.removeAllObjects()
        for (_, task) in waiting { task.cancel() }
    }

    func cached(_ url: URL) -> LinkInfo?? { lock.withLock { done[url] } }

    func fetch(_ url: URL) async -> LinkInfo? {
        if let hit = cached(url) { return hit }
        guard let client = Media.shared.client else { return nil }
        let job = lock.withLock {
            if let pending = jobs[url] { return pending }
            let next = (UUID(), Task { await Self.request(client, url) })
            jobs[url] = next
            return next
        }
        let info = await job.1.value
        guard Media.shared.client === client else { return nil }
        lock.withLock {
            guard jobs[url]?.0 == job.0 else { return }
            jobs[url] = nil
            if done[url] == nil { order.append(url) }
            done[url] = .some(info)
            if order.count > 192 { done.removeValue(forKey: order.removeFirst()) }
        }
        return info
    }

    private static func request(_ client: EngineClient, _ url: URL) async -> LinkInfo? {
        var info: LinkInfo?
        let q = url.absoluteString.addingPercentEncoding(withAllowedCharacters: .alphanumerics.union(.init(charactersIn: "-._~"))) ?? ""
        if let og = try? await client.api("GET", "/_matrix/client/v1/media/preview_url?url=\(q)") as? [String: Any] {
            let title = og["og:title"] as? String
            let detail = og["og:description"] as? String
            let image = og["og:image"] as? String
            if title != nil || detail != nil || image != nil {
                let w = (og["og:image:width"] as? Double) ?? (og["og:image:width"] as? String).flatMap(Double.init)
                let h = (og["og:image:height"] as? Double) ?? (og["og:image:height"] as? String).flatMap(Double.init)
                info = LinkInfo(url: url, title: title, detail: detail, site: (og["og:site_name"] as? String) ?? url.host(),
                                image: image?.hasPrefix("mxc://") == true ? image : nil,
                                imageSize: w.flatMap { w in h.map { CGSize(width: w, height: $0) } })
            }
        }
        return info
    }

    /// The first web link in a message, if there's one to preview.
    static func firstLink(_ body: String) -> URL? {
        guard body.contains("http") else { return nil }
        let key = body as NSString
        if let hit = links.object(forKey: key) { return hit.url }
        let url = finder?.matches(in: body, range: NSRange(body.startIndex..., in: body)).lazy
            .compactMap(\.url).first { ($0.scheme == "https" || $0.scheme == "http") && $0.host() != "matrix.to" }
        links.setObject(Found(url), forKey: key)
        return url
    }

    private final class Found { let url: URL?; init(_ u: URL?) { url = u } }
    nonisolated(unsafe) private static let links: NSCache<NSString, Found> = { let c = NSCache<NSString, Found>(); c.countLimit = 2000; return c }()
    nonisolated private static let finder = try? NSDataDetector(types: NSTextCheckingResult.CheckingType.link.rawValue)
}
