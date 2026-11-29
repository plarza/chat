import MatrixRustSDK
import SwiftUI
import UIKit

/// Images from the homeserver: the SDK fetches and caches them on disk; decoded images stay in
/// memory, keyed by source and size, so scrolling back never decodes twice.
nonisolated final class Media: @unchecked Sendable {
    static let shared = Media()

    private let lock = NSLock()
    private var _client: Client?
    private let cache: NSCache<NSString, UIImage> = {
        let c = NSCache<NSString, UIImage>()
        c.totalCostLimit = 96 * 1024 * 1024
        return c
    }()
    private var inflight: [String: Task<UIImage?, Never>] = [:]

    var client: Client? {
        get { lock.withLock { _client } }
        set { lock.withLock { _client = newValue; if newValue == nil { cache.removeAllObjects() } } }
    }

    func cached(_ key: String) -> UIImage? { cache.object(forKey: key as NSString) }

    /// An mxc:// URL (avatars) or a media source's JSON (messages), as a thumbnail of `size`
    /// points, or the original when `size` is nil.
    func image(mxc: String? = nil, json: String? = nil, size: CGFloat?) async -> UIImage? {
        let px = size.map { UInt64(($0 * 3).rounded()) }
        let key = "\(mxc ?? json ?? "")#\(px ?? 0)"
        if let hit = cached(key) { return hit }
        let task: Task<UIImage?, Never> = lock.withLock {
            if let t = inflight[key] { return t }
            let t = Task.detached(priority: .userInitiated) { [weak self] () -> UIImage? in
                guard let self, let client = self.client else { return nil }
                guard let source = try? (mxc.map { try MediaSource.fromUrl(url: $0) } ?? json.map { try MediaSource.fromJson(json: $0) }) else { return nil }
                let data: Data?
                if let px { data = try? await client.getMediaThumbnail(mediaSource: source, width: px, height: px, animated: false) }
                else { data = try? await client.getMediaContent(mediaSource: source) }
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

/// A homeserver image that fades in once loaded.
struct RemoteImage<Placeholder: View>: View {
    var mxc: String? = nil
    var json: String? = nil
    var size: CGFloat?
    @ViewBuilder var placeholder: () -> Placeholder

    @State private var image: UIImage?

    var body: some View {
        ZStack {
            if let image {
                Image(uiImage: image).resizable().scaledToFill().transition(.opacity.animation(.easeOut(duration: 0.15)))
            } else {
                placeholder()
            }
        }
        .task(id: "\(mxc ?? json ?? "")\(size ?? 0)") {
            let key = "\(mxc ?? json ?? "")#\(size.map { UInt64(($0 * 3).rounded()) } ?? 0)"
            if let hit = Media.shared.cached(key) { image = hit; return }
            guard mxc != nil || json != nil else { image = nil; return }
            let loaded = await Media.shared.image(mxc: mxc, json: json, size: size)
            if !Task.isCancelled { image = loaded }
        }
    }
}
