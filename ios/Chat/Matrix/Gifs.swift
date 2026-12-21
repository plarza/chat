import Foundation

/// GIF search: Discord's own picker endpoints, which serve Klipy's library. They need no account,
/// so the phone asks discord.com directly, as the web app does (src/lib/client/gifs.ts).
///
/// - `trending`: the category tiles and one GIF for the Trending tile.
/// - `trending-gifs`: what's trending.
/// - `search`: up to 100 results for a query; there are no further pages.
nonisolated enum Gifs {
    struct Gif: Identifiable, Hashable, Sendable {
        let id: String
        let title: String
        /// Animated WebP: shown in the picker and sent.
        let webp: URL
        let width: Int
        let height: Int

        /// A file name from its title: what Matrix clients show, and what search finds it by.
        var filename: String {
            let cleaned = title.components(separatedBy: CharacterSet(charactersIn: "\\/:*?\"<>|").union(.controlCharacters))
                .joined(separator: " ").split(whereSeparator: \.isWhitespace).joined(separator: " ")
            return "\(cleaned.isEmpty ? id : String(cleaned.prefix(96))).webp"
        }
    }

    struct Category: Identifiable, Hashable, Sendable {
        let name: String
        /// A moving preview for the tile.
        let src: URL
        var id: String { name }
    }

    /// Results asked for at a time (Discord takes 20 to 100).
    static let limit = 64
    /// Typing pauses this long before a search goes out.
    static let debounce = Duration.milliseconds(256)

    /// A malformed tile shouldn't discard its neighbours.
    private struct Item<T: Decodable>: Decodable {
        let value: T?
        init(from decoder: Decoder) { value = try? T(from: decoder) }
    }

    private static func imageURL(_ src: String) -> URL? {
        guard let url = URL(string: src), url.scheme?.lowercased() == "https", url.host?.isEmpty == false else { return nil }
        return url
    }

    private struct Raw: Decodable {
        let id: String
        let title: String?
        let gif_src: String
        let width: Int?
        let height: Int?
        var gif: Gif? {
            guard !id.isEmpty, let webp = imageURL(gif_src) else { return nil }
            return Gif(id: id, title: title ?? id, webp: webp, width: max(1, width ?? 1), height: max(1, height ?? 1))
        }
    }

    private static func unique<T: Identifiable>(_ items: [T]) -> [T] {
        var seen = Set<T.ID>()
        return items.filter { seen.insert($0.id).inserted }
    }

    private struct RawCategory: Decodable { let name: String; let src: String }
    private struct Trending: Decodable { let categories: [Item<RawCategory>]?; let gifs: [Item<Raw>]? }

    private static let session: URLSession = {
        let c = URLSessionConfiguration.default
        c.httpCookieStorage = nil
        c.httpShouldSetCookies = false
        return URLSession(configuration: c)
    }()

    private static func get<T: Decodable>(_ path: String, _ query: [String: String] = [:]) async throws -> T {
        var parts = URLComponents(string: "https://discord.com/api/v9/gifs/\(path)")!
        let locale = Locale.preferredLanguages.first ?? "en-US"
        parts.queryItems = (["locale": locale, "media_format": "webp"].merging(query) { $1 }).map { URLQueryItem(name: $0.key, value: $0.value) }
        let (data, response) = try await session.data(from: parts.url!)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard status == 200 else { throw ChatError("GIF search failed (\(status))") }
        return try JSONDecoder().decode(T.self, from: data)
    }

    static func trending() async throws -> (categories: [Category], preview: Gif?) {
        let t: Trending = try await get("trending")
        let categories = (t.categories ?? []).compactMap { item -> Category? in
            guard let c = item.value, !c.name.isEmpty, let url = imageURL(c.src) else { return nil }
            return Category(name: c.name, src: url)
        }
        return (unique(categories), t.gifs?.lazy.compactMap(\.value?.gif).first)
    }

    static func trendingGifs() async throws -> [Gif] {
        let raw: [Item<Raw>] = try await get("trending-gifs", ["limit": "\(limit)"])
        return unique(raw.compactMap(\.value?.gif))
    }

    static func search(_ q: String) async throws -> [Gif] {
        let raw: [Item<Raw>] = try await get("search", ["q": q, "limit": "\(limit)"])
        return unique(raw.compactMap(\.value?.gif))
    }

    // MARK: Bytes

    // NSCache is thread-safe.
    nonisolated(unsafe) private static let bytes: NSCache<NSURL, NSData> = {
        let c = NSCache<NSURL, NSData>()
        c.totalCostLimit = 32 * 1024 * 1024
        return c
    }()

    /// A GIF's file, kept in memory: what the picker showed is what gets sent.
    static func data(_ url: URL) async throws -> Data {
        if let hit = bytes.object(forKey: url as NSURL) { return hit as Data }
        let (data, response) = try await session.data(from: url)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        guard status == 200 else { throw ChatError("Couldn’t download the GIF (\(status))") }
        bytes.setObject(data as NSData, forKey: url as NSURL, cost: data.count)
        return data
    }

    static func cached(_ url: URL) -> Data? { bytes.object(forKey: url as NSURL) as Data? }

    /// Two columns, each GIF under the shorter one, in order: Discord's layout.
    static func columns(_ gifs: [Gif], count: Int = 2) -> [[Gif]] {
        var cols = Array(repeating: [Gif](), count: count), heights = Array(repeating: 0.0, count: count)
        for g in gifs {
            let i = heights.indices.min { heights[$0] < heights[$1] }!
            cols[i].append(g)
            heights[i] += Double(g.height) / Double(g.width)
        }
        return cols
    }
}
