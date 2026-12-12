import Foundation

/// A room as the list shows it: plain values.
nonisolated struct RoomSummary: Identifiable, Equatable, Sendable {
    enum Mode: Sendable { case all, mentions, mute }
    struct Preview: Equatable, Sendable {
        var senderName: String?
        var isOwn: Bool
        var text: String
        var date: Date
        var sending: Bool
        /// A line about the chat itself ("aiden accepted an invite"): it names who already.
        var isUpdate = false
        /// A photo, video or sticker: shown small before the words.
        var still: Still? = nil
    }

    var id: String
    var name: String
    var avatarURL: String?
    var topic: String?
    /// Its address (`#room:server`), if it has one.
    var alias: String?
    var isDM: Bool
    var isSpace: Bool
    var isEncrypted: Bool
    var isFavourite: Bool
    var isLowPriority: Bool
    var isInvite: Bool
    var inviterName: String?
    var dmUserId: String?
    var memberCount: Int
    var unreadMessages: Int
    var unreadNotifications: Int
    var unreadMentions: Int
    var markedUnread: Bool
    var mode: Mode?
    var latest: Preview?
    var pinned: [String]
    var hasCall: Bool
    /// When `latest` is a chat update, the latest message before it, for Show chat updates off.
    var lastMessage: Preview? = nil

    /// What the list's badge shows: a count to look at, a dot for unread, or nothing.
    var badge: (count: Int, mention: Bool, dot: Bool) {
        if isInvite { return (0, true, false) }
        if mode == .mute { return (0, false, false) }
        if unreadMentions > 0 { return (unreadMentions, true, false) }
        if isDM && unreadNotifications > 0 { return (unreadNotifications, true, false) }
        if unreadNotifications > 0 { return (unreadNotifications, false, false) }
        if markedUnread || (mode != .mentions && unreadMessages > 0) { return (0, false, true) }
        return (0, false, false)
    }
    var isUnread: Bool { let b = badge; return b.count > 0 || b.dot }
}

/// A joined space, with every room under it (all levels).
nonisolated struct SpaceSummary: Identifiable, Equatable, Sendable {
    var id: String
    var name: String
    var avatarURL: String?
    var level: Int
    var descendants: [String]
}

/// Every room, in the engine's order (latest activity first), and the spaces they're in.
@Observable
final class Rooms {
    private(set) var order: [String] = []
    private(set) var byId: [String: RoomSummary] = [:]
    private(set) var spaces: [SpaceSummary] = []
    private(set) var loaded = false
    /// The spaces you can put rooms in.
    private(set) var editable: Set<String> = []

    @ObservationIgnored private var client: EngineClient?
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []

    init(session: Session) {
        session.whenStarted { [weak self] client in self?.start(client) }
        session.whenStopped { [weak self] in self?.stop() }
        session.sending = { [weak self] in self?.byId.values.contains { $0.latest?.sending == true } ?? false }
    }

    /// Invites to rooms and to spaces: a space is joined from here before it's in the strip.
    var invites: [RoomSummary] {
        let summaries = byId
        return order.compactMap { id in
            guard let r = summaries[id], r.isInvite else { return nil }
            return r
        }
    }

    /// Top-level spaces in your order (account data, shared with the web); ones not in it go last.
    var topSpaces: [SpaceSummary] {
        let rank = Dictionary(spaceOrder.enumerated().map { ($1, $0) }, uniquingKeysWith: { a, _ in a })
        return spaces.filter { $0.level == 0 }.enumerated()
            .sorted { (rank[$0.element.id] ?? 1_000_000 + $0.offset) < (rank[$1.element.id] ?? 1_000_000 + $1.offset) }
            .map(\.element)
    }
    private(set) var spaceOrder: [String] = []
    private static let spaceOrderType = "network.aza.chat.space_order"

    /// Puts a space before another (or last), and saves the order for every device.
    func moveSpace(_ id: String, before: String?) {
        var ids = topSpaces.map(\.id).filter { $0 != id }
        let at = before.flatMap { ids.firstIndex(of: $0) } ?? ids.count
        ids.insert(id, at: at)
        guard ids != topSpaces.map(\.id) else { return }
        spaceOrder = ids
        act { try await $0.call("setAccountData", ["type": Self.spaceOrderType, "content": ["order": ids]]) }
    }

    func summary(_ id: String) -> RoomSummary? { byId[id] }

    /// The joined rooms in a space (all levels), or every joined room.
    func rooms(in space: String?) -> [RoomSummary] {
        let wanted = space.flatMap { id in spaces.first { $0.id == id }.map { Set($0.descendants) } }
        let summaries = byId
        return order.compactMap { id in
            guard wanted?.contains(id) != false, let r = summaries[id], !r.isSpace, !r.isInvite else { return nil }
            return r
        }
    }

    /// The engine lists each descendant once, even for nested or overlapping spaces.
    /// Traverse only those IDs. Badges never need the sorted list of every room.
    func badge(space: SpaceSummary) -> (mentions: Int, unread: Bool) {
        let summaries = byId
        var mentions = 0
        var unread = false
        for id in space.descendants {
            guard let r = summaries[id], !r.isSpace, !r.isInvite else { continue }
            let b = r.badge
            if b.mention { mentions += b.count }
            if b.count > 0 || b.dot { unread = true }
        }
        return (mentions, unread)
    }

    // MARK: Lifecycle

    private func start(_ client: EngineClient) {
        self.client = client
        tasks.append(Task { [weak self] in
            for await e in client.decoded(client.updates("rooms"), as: Wire.RoomsEvent.self) { self?.apply(e) }
        })
        tasks.append(Task { [weak self] in
            for await list in client.decoded(client.updates("spaces"), as: [Wire.Space].self) {
                let next = list.map(\.app)
                if self?.spaces != next { self?.spaces = next }
                self?.loadEditable()
            }
        })
        Task { [weak self] in
            if let obj = try? await client.call("getAccountData", Self.spaceOrderType) as? [String: Any], let order = obj["order"] as? [String] {
                self?.spaceOrder = order
            }
        }
    }

    private func stop() {
        for t in tasks { t.cancel() }
        tasks = []
        client = nil
        order = []
        byId = [:]
        badgeCount = 0
        deliveredBadge = nil
        chosen = [:]
        spaces = []
        editable = []
        spaceOrder = []
        loaded = false
    }

    private func loadEditable() {
        guard let client else { return }
        Task { [weak self] in
            guard let ids = try? await client.call("editableSpaces") as? [String] else { return }
            if self?.editable != Set(ids) { self?.editable = Set(ids) }
        }
    }

    @ObservationIgnored private var badgeCount = 0
    @ObservationIgnored private var deliveredBadge: Int?

    private func notifications(_ room: RoomSummary?) -> Int {
        guard let room, !room.isInvite, room.mode != .mute else { return 0 }
        return room.unreadNotifications
    }

    private func replace(_ id: String, with room: RoomSummary?) {
        let old = byId[id]
        guard old != room else { return }
        badgeCount += notifications(room) - notifications(old)
        byId[id] = room
    }

    private func updateBadge() {
        guard deliveredBadge != badgeCount else { return }
        deliveredBadge = badgeCount
        UNUserNotificationBadge.set(badgeCount)
    }

    private func apply(_ e: Wire.RoomsEvent) {
        var list = order
        if let o = e.order { list = o }
        if let ops = e.ops { Wire.apply(ops, to: &list) }
        for r in e.rooms {
            var s = r.app
            if let m = chosenMode(s.id) { s.mode = m.mode }
            replace(s.id, with: s)
        }
        if order != list {
            // A room removed from the list no longer contributes to space or app badges.
            // The engine includes its summary again if it returns.
            if byId.count > list.count {
                let active = Set(list)
                for id in byId.keys where !active.contains(id) { replace(id, with: nil) }
            }
            order = list
        }
        if loaded != e.loaded { loaded = e.loaded }
        updateBadge()
    }

    /// The space a room sits in directly: the deepest one holding it.
    func parent(of roomId: String) -> String? {
        spaces.filter { $0.descendants.contains(roomId) }.max { $0.level < $1.level }?.id
    }

    /// Puts a room in a space, out of the other spaces it was in.
    func moveToSpace(_ roomId: String, _ spaceId: String) {
        let name = spaces.first { $0.id == spaceId }?.name ?? "the space"
        act {
            try await $0.call("addToSpace", ["roomId": roomId, "spaceId": spaceId, "move": true])
            Toasts.shared.show("Moved to \(name)")
        }
    }

    func removeFromSpace(_ roomId: String, _ spaceId: String) {
        let name = spaces.first { $0.id == spaceId }?.name ?? "the space"
        act {
            try await $0.call("removeFromSpace", ["roomId": roomId, "spaceId": spaceId])
            Toasts.shared.show("Removed from \(name)")
        }
    }

    /// A notification mode just chosen here: shown until the push rules sync back.
    @ObservationIgnored private var chosen: [String: (mode: RoomSummary.Mode?, at: Date)] = [:]
    private func chosenMode(_ id: String) -> (mode: RoomSummary.Mode?, at: Date)? {
        guard let c = chosen[id], Date.now.timeIntervalSince(c.at) < 20 else { return nil }
        return c
    }

    // MARK: Actions

    /// Runs `f` with the engine, showing what goes wrong.
    private func act(_ f: @escaping @MainActor (EngineClient) async throws -> Void) {
        guard let client else { return }
        Task { do { try await f(client) } catch { Toasts.shared.error(error) } }
    }

    func setMode(_ id: String, _ mode: RoomSummary.Mode?) {
        chosen[id] = (mode, .now)
        if var room = byId[id] {
            room.mode = mode
            replace(id, with: room)
            updateBadge()
        }
        let m = switch mode { case .all: "all"; case .mentions: "mentions"; case .mute: "mute"; case nil: "default" }
        act { try await $0.call("setNotificationMode", ["roomId": id, "mode": m]) }
    }

    func markRead(_ id: String) {
        act { try await $0.call("markRead", ["roomId": id, "fully": true]) }
    }

    func markUnread(_ id: String) {
        byId[id]?.markedUnread = true
        act { try await $0.call("setMarkedUnread", ["roomId": id, "unread": true]) }
    }

    /// Pinned to the top of the list, on every device (the `m.favourite` tag).
    func setFavourite(_ id: String, _ on: Bool) {
        byId[id]?.isFavourite = on
        if on { byId[id]?.isLowPriority = false }
        act { try await $0.call("setFavourite", ["roomId": id, "favourite": on]) }
    }

    /// Kept at the bottom of the list (the `m.lowpriority` tag).
    func setLowPriority(_ id: String, _ on: Bool) {
        byId[id]?.isLowPriority = on
        if on { byId[id]?.isFavourite = false }
        act { try await $0.call("setLowPriority", ["roomId": id, "lowPriority": on]) }
    }

    func join(_ id: String) async throws { try await client?.call("joinRoom", ["idOrAlias": id]) }

    func leave(_ id: String) async throws {
        let invite = byId[id]?.isInvite == true
        try await client?.call(invite ? "rejectInvite" : "leaveRoom", id)
        Suggestions.forget(id)
    }
}
