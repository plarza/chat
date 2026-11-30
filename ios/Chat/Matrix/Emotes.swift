import MatrixRustSDK
import SwiftUI

/// Custom emoji and stickers (image packs, MSC2545), as the web app keeps them: yours in account
/// data, a room's in its state, and the rooms' packs you use everywhere.
@Observable
final class Emotes {
    struct Emote: Identifiable, Equatable { let shortcode: String; let url: String; var id: String { shortcode } }
    struct Pack: Identifiable, Equatable { let id: String; let name: String; let emotes: [Emote] }

    static let shared = Emotes()
    static let userPack = "im.ponies.user_emotes"
    static let roomPack = "im.ponies.room_emotes"
    static let emoteRooms = "im.ponies.emote_rooms"

    private(set) var packs: [Pack] = []

    /// Your emoji, this room's, then the packs you use everywhere; each once, none empty.
    func load(_ client: Client?, room: String?) async {
        guard let client else { return }
        var out: [Pack] = [Pack(id: "user", name: "Your emoji", emotes: Self.emotes(await Self.account(client, Self.userPack)))]
        if let room, let state = try? await API.call(client, "GET", "/_matrix/client/v3/rooms/\(API.path(room))/state") as? [[String: Any]] {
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
        packs = out.filter { !$0.emotes.isEmpty && seen.insert($0.id).inserted }
    }

    static func account(_ client: Client, _ type: String) async -> [String: Any] {
        guard let json = try? await client.accountData(eventType: type) else { return [:] }
        return (try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any]) ?? [:]
    }

    private static func pack(_ room: String, _ key: String, _ content: [String: Any]) -> Pack {
        Pack(id: "\(room)|\(key)", name: (content["pack"] as? [String: Any])?["display_name"] as? String ?? "Room emoji", emotes: emotes(content))
    }

    /// The pack's emoji: images meant for use as one (all of them, unless it says otherwise).
    private static func emotes(_ content: [String: Any]) -> [Emote] {
        let usual = (content["pack"] as? [String: Any])?["usage"] as? [String]
        return ((content["images"] as? [String: Any]) ?? [:]).compactMap { code, v in
            guard let image = v as? [String: Any], let url = image["url"] as? String else { return nil }
            let usage = image["usage"] as? [String] ?? usual ?? []
            return usage.isEmpty || usage.contains("emoticon") ? Emote(shortcode: code, url: url) : nil
        }
        .sorted { $0.shortcode < $1.shortcode }
    }
}
