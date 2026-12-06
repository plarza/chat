import SwiftUI
import UIKit

/// Images from the homeserver: the engine fetches, decrypts and caches them; decoded images stay
/// in memory, keyed by source and size, so scrolling back never decodes twice.
nonisolated final class Media: @unchecked Sendable {
    static let shared = Media()

    private let lock = NSLock()
    private var _client: EngineClient?
    private var _awake: @Sendable () async -> Void = {}
    private let cache: NSCache<NSString, UIImage> = {
        let c = NSCache<NSString, UIImage>()
        c.totalCostLimit = 96 * 1024 * 1024
        return c
    }()
    private var inflight: [String: Task<UIImage?, Never>] = [:]

    var client: EngineClient? {
        get { lock.withLock { _client } }
        set { lock.withLock { _client = newValue; if newValue == nil { cache.removeAllObjects() } } }
    }

    /// Waits for the store to be open, as the app comes back.
    var awake: @Sendable () async -> Void {
        get { lock.withLock { _awake } }
        set { lock.withLock { _awake = newValue } }
    }

    func cached(_ key: String) -> UIImage? { cache.object(forKey: key as NSString) }

    static func key(mxc: String?, json: String?, size: CGFloat?) -> String {
        "\(mxc ?? json ?? "")#\(size.map { UInt64(($0 * 3).rounded()) } ?? 0)"
    }

    /// An mxc:// URL (avatars) or a media source's JSON (messages), as a thumbnail of `size`
    /// points, or the original when `size` is nil.
    func image(mxc: String? = nil, json: String? = nil, size: CGFloat?) async -> UIImage? {
        let px = size.map { UInt64(($0 * 3).rounded()) }
        let key = Self.key(mxc: mxc, json: json, size: size)
        if let hit = cached(key) { return hit }
        let task: Task<UIImage?, Never> = lock.withLock {
            if let t = inflight[key] { return t }
            let t = Task.detached(priority: .userInitiated) { [weak self] () -> UIImage? in
                guard let self, let client = self.client, let source = mxc ?? json else { return nil }
                await self.awake()
                let data = await Self.patiently { try await client.media(source, size: px.map(Int.init)).data }
                guard let data, let image = UIImage(data: data) else { return nil }
                let ready = await image.byPreparingForDisplay() ?? image
                self.cache.setObject(ready, forKey: key as NSString, cost: Int(ready.size.width * ready.size.height * ready.scale * ready.scale * 4))
                return ready
            }
            inflight[key] = t
            return t
        }
        let image = await task.value
        lock.withLock { inflight[key] = nil }
        return image
    }
}

extension Media {
    /// A server sheds load rather than queue it: vmhs makes at most sixteen thumbnails at once and
    /// answers the rest 503 (busy), as a screen of avatars asks for more. Those are asked again, a
    /// little later each time, rather than left as initials.
    static func patiently(_ get: @Sendable () async throws -> Data) async -> Data? {
        for attempt in 0... {
            do { return try await get() } catch {
                let status = (error as? ChatError)?.status ?? 0
                let message = "\(status) \(error.localizedDescription)"
                guard attempt < 5, message.range(of: #"busy|retry later|M_LIMIT_EXCEEDED|\b(429|503)\b"#, options: [.regularExpression, .caseInsensitive]) != nil else { return nil }
                try? await Task.sleep(for: .milliseconds(300 * (1 << attempt) + Int.random(in: 0..<300)))
            }
        }
        return nil
    }
}

/// A downloaded file, on disk while this is kept: deleted when it's let go.
nonisolated final class MediaFile: @unchecked Sendable {
    let path: String
    init(path: String) { self.path = path }
    deinit { try? FileManager.default.removeItem(atPath: (path as NSString).deletingLastPathComponent) }
}

extension Media {
    /// The whole file (a video to play or save), decrypted to a temporary file.
    func file(json: String, filename: String, mimetype: String) async -> MediaFile? {
        await awake()
        guard let client, let data = await Self.patiently({ try await client.media(json).data }) else { return nil }
        let dir = FileManager.default.temporaryDirectory.appending(path: UUID().uuidString)
        let name = filename.isEmpty ? "file" : (filename as NSString).lastPathComponent
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let url = dir.appending(path: name)
            try data.write(to: url)
            return MediaFile(path: url.path(percentEncoded: false))
        } catch { return nil }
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

    @State private var image: UIImage?

    init(mxc: String? = nil, json: String? = nil, size: CGFloat?, fit: Bool = false, @ViewBuilder placeholder: @escaping () -> Placeholder) {
        self.mxc = mxc
        self.json = json
        self.size = size
        self.fit = fit
        self.placeholder = placeholder
        _image = State(initialValue: Media.shared.cached(Media.key(mxc: mxc, json: json, size: size)))
    }

    var body: some View {
        ZStack {
            if let image {
                Image(uiImage: image).resizable().aspectRatio(contentMode: fit ? .fit : .fill)
                    .transition(.opacity.animation(.easeOut(duration: 0.15)))
            } else {
                placeholder()
            }
        }
        .task(id: Media.key(mxc: mxc, json: json, size: size)) {
            let key = Media.key(mxc: mxc, json: json, size: size)
            if let hit = Media.shared.cached(key) { if image !== hit { image = hit }; return }
            guard mxc != nil || json != nil else { image = nil; return }
            let loaded = await Media.shared.image(mxc: mxc, json: json, size: size)
            if !Task.isCancelled { image = loaded }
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

    func cached(_ url: URL) -> LinkInfo?? { lock.withLock { done[url] } }

    func fetch(_ url: URL) async -> LinkInfo? {
        if let hit = cached(url) { return hit }
        guard let client = Media.shared.client else { return nil }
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
        lock.withLock { done[url] = info }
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
    nonisolated(unsafe) private static let finder = try? NSDataDetector(types: NSTextCheckingResult.CheckingType.link.rawValue)
}
