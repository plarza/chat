import SwiftUI

/// Custom emoji and stickers (image packs, MSC2545), as the web app keeps them: yours in account
/// data, a room's in its state, and the rooms' packs you use everywhere.
@Observable
final class Emotes {
    struct Emote: Identifiable, Equatable {
        let shortcode: String
        let url: String
        let usage: [String]
        var body: String?
        var width: UInt64?, height: UInt64?, size: UInt64?
        var mimetype: String?
        var id: String { shortcode }
        /// What it's meant for: anything, unless it says otherwise.
        func fits(_ use: String) -> Bool { usage.isEmpty || usage.contains(use) }
    }
    struct Pack: Identifiable, Equatable { let id: String; let name: String; let emotes: [Emote] }

    static let shared = Emotes()
    static let userPack = "im.ponies.user_emotes"
    static let roomPack = "im.ponies.room_emotes"
    static let emoteRooms = "im.ponies.emote_rooms"

    /// The packs usable in each chat, once loaded.
    private var rooms: [String: [Pack]] = [:]

    func loaded(_ room: String?) -> Bool { room.map { rooms[$0] != nil } ?? true }
    func emoji(_ room: String?) -> [Pack] { packs(room, "emoticon") }
    func stickers(_ room: String?) -> [Pack] { packs(room, "sticker") }
    private var reads: [String: UUID] = [:]
    func clear() { rooms = [:]; reads = [:] }

    private func packs(_ room: String?, _ use: String) -> [Pack] {
        (room.flatMap { rooms[$0] } ?? []).map { Pack(id: $0.id, name: $0.name, emotes: $0.emotes.filter { $0.fits(use) }) }.filter { !$0.emotes.isEmpty }
    }

    /// The emoji a message names, by shortcode: the first pack to have one wins.
    func named(in text: String, room: String) -> [String: String] {
        var out: [String: String] = [:]
        for e in emoji(room).flatMap(\.emotes) where out[e.shortcode] == nil && text.contains(":\(e.shortcode):") { out[e.shortcode] = e.url }
        return out
    }

    /// Your emoji, this room's, then the packs you use everywhere; each once, none empty.
    func load(_ client: EngineClient?, room: String?) async {
        guard let client, let room else { return }
        let ticket = UUID()
        reads[room] = ticket
        var out: [Pack] = [Pack(id: "user", name: "Your emoji", emotes: Self.emotes(await Self.account(client, Self.userPack)))]
        if let state = try? await client.call("roomState", ["roomId": room, "type": Self.roomPack]) as? [[String: Any]] {
            for e in state where e["type"] as? String == Self.roomPack {
                out.append(Self.pack(room, e["state_key"] as? String ?? "", e["content"] as? [String: Any] ?? [:]))
            }
        }
        for (id, keys) in (await Self.account(client, Self.emoteRooms)["rooms"] as? [String: Any]) ?? [:] {
            for key in ((keys as? [String: Any]) ?? [:]).keys {
                guard let c = try? await API.call(client, "GET", "/_matrix/client/v3/rooms/\(API.path(id))/state/\(Self.roomPack)/\(API.path(key))") as? [String: Any] else { continue }
                out.append(Self.pack(id, key, c))
            }
        }
        var seen = Set<String>()
        guard reads[room] == ticket else { return }
        reads[room] = nil
        if rooms.count >= 24, rooms[room] == nil, let oldest = rooms.keys.first { rooms[oldest] = nil }
        rooms[room] = out.filter { !$0.emotes.isEmpty && seen.insert($0.id).inserted }
    }

    static func account(_ client: EngineClient, _ type: String) async -> [String: Any] {
        (try? await client.call("getAccountData", type) as? [String: Any]) ?? [:]
    }

    private static func pack(_ room: String, _ key: String, _ content: [String: Any]) -> Pack {
        Pack(id: "\(room)|\(key)", name: (content["pack"] as? [String: Any])?["display_name"] as? String ?? "Room emoji", emotes: emotes(content))
    }

    /// The pack's images.
    private static func emotes(_ content: [String: Any]) -> [Emote] {
        let usual = (content["pack"] as? [String: Any])?["usage"] as? [String]
        return ((content["images"] as? [String: Any]) ?? [:]).compactMap { code, v in
            guard let image = v as? [String: Any], let url = image["url"] as? String else { return nil }
            let usage = image["usage"] as? [String] ?? usual ?? []
            let info = image["info"] as? [String: Any] ?? [:]
            func number(_ k: String) -> UInt64? { (info[k] as? NSNumber).flatMap { UInt64(exactly: $0) } }
            return Emote(shortcode: code, url: url, usage: usage, body: image["body"] as? String,
                         width: number("w"), height: number("h"), size: number("size"), mimetype: info["mimetype"] as? String)
        }
        .sorted { $0.shortcode < $1.shortcode }
    }
}
