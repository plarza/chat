import AzaStoreRows
import Foundation

/// One mailbox per account. Only the currently attached engine can publish
/// into it, even if a stream from an old sign-in finishes decoding later.
@Observable
final class Rooms {
    private var mailbox = Mailbox()
    private(set) var spaces: [SpaceSummary] = []
    private(set) var topSpaces: [SpaceSummary] = []
    private(set) var editable: Set<String> = []
    @ObservationIgnored private var members: [String: Set<String>] = [:]
    @ObservationIgnored private var parents: [String: String] = [:]
    @ObservationIgnored private var rank: [String] = []
    @ObservationIgnored private weak var session: Session?
    @ObservationIgnored private var client: EngineClient?
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored private var commands: [String: (UUID, Task<Void, Never>)] = [:]
    @ObservationIgnored private var delivered: Int?
    private static let orderKey = "network.aza.chat.space_order"

    init(session: Session) {
        self.session = session
        session.whenStarted { [weak self] engine in self?.start(engine) }
        session.whenStopped { [weak self] in self?.stop() }
        session.whenSettingsChange { [weak self] settings in
            guard let self, commands[Self.orderKey] == nil, rank != settings.spaceOrder else { return }
            arrange(settings.spaceOrder)
        }
    }

    var loaded: Bool { mailbox.loaded }
    var invites: [RoomEntry] { mailbox.catalog.invites }
    func summary(_ id: String) -> RoomSummary? { mailbox.entry(id)?.summary }

    func catalog(in space: String?) -> RoomCatalog {
        guard let space else { return mailbox.catalog }
        _ = spaces
        // A removed space must never fall back to an unscoped search.
        return mailbox.catalog.scoped(to: members[space] ?? [])
    }
    func rows(in space: String?) -> [RoomEntry] { catalog(in: space).chats }
    func rooms(in space: String?) -> [RoomSummary] { rows(in: space).map(\.summary) }

    func badge(space: SpaceSummary) -> (mentions: Int, chats: Int) {
        var total = 0, unread = 0
        for id in space.descendants {
            guard let row = mailbox.entry(id), row.group != .invite, row.group != .space else { continue }
            total += row.badge.mentions
            if row.badge.unread { unread += 1 }
        }
        return (total, unread)
    }

    /// Chats other than this one with something for you.
    func waiting(besides id: String) -> Int {
        mailbox.catalog.chats.count { $0.id != id && $0.summary.badge.count > 0 && $0.summary.mode != .mute }
    }

    private func publish() {
        let total = mailbox.notifications
        if delivered != total {
            delivered = total
            UNUserNotificationBadge.set(total)
        }
        session?.outgoingChanged(mailbox.sending)
    }

    private func start(_ engine: EngineClient) {
        if client != nil { stop() }
        client = engine
        tasks = [
            Task { [weak self] in
                for await change in Self.read(engine.updates("rooms"), RoomsChange.init) {
                    guard !Task.isCancelled, let self, client === engine else { return }
                    mailbox.apply(change)
                    publish()
                }
            },
            Task { [weak self] in
                var spaces = [SpaceSummary]()
                for await update in engine.updates("spaces") {
                    guard !Task.isCancelled, let self, client === engine else { return }
                    if update.first { spaces = [] }
                    for change in update.changes { spaces.apply(change, SpaceSummary.init) }
                    install(spaces)
                    guard let ids = try? await engine.call("editableSpaces") as? [String],
                          !Task.isCancelled, client === engine else { continue }
                    let next = Set(ids)
                    if editable != next { editable = next }
                }
            }
        ]
    }

    /// Reads each update away from the main thread, in order.
    private nonisolated static func read<T: Sendable>(_ updates: TopicUpdates, _ make: @escaping @Sendable (TopicUpdate) -> T) -> AsyncStream<T> {
        let (stream, output) = AsyncStream<T>.makeStream()
        let reader = Task.detached(priority: .userInitiated) {
            defer { output.finish() }
            for await u in updates {
                if case .terminated = output.yield(make(u)) { return }
            }
        }
        output.onTermination = { _ in reader.cancel() }
        return stream
    }

    private func stop() {
        client = nil
        tasks.forEach { $0.cancel() }
        tasks.removeAll()
        for (_, task) in commands.values { task.cancel() }
        commands.removeAll()
        mailbox = Mailbox()
        delivered = nil
        publish()
        rank = []
        install([])
        editable = []
    }

    private func install(_ list: [SpaceSummary]) {
        guard spaces != list else { return }
        members.removeAll(keepingCapacity: true)
        parents.removeAll(keepingCapacity: true)
        for space in list.sorted(by: { $0.level < $1.level }) {
            members[space.id] = Set(space.descendants)
            for id in space.descendants { parents[id] = space.id }
        }
        spaces = list
        arrange(rank)
    }

    private func arrange(_ ids: [String]) {
        rank = ids
        let index = Dictionary(ids.enumerated().map { ($1, $0) }, uniquingKeysWith: min)
        let sorted = spaces.filter { $0.level == 0 }.sorted { (index[$0.id] ?? .max) < (index[$1.id] ?? .max) }
        if topSpaces != sorted { topSpaces = sorted }
    }

    func parent(of roomId: String) -> String? {
        _ = spaces
        return parents[roomId]
    }

    /// Serialize changes affecting the same value. The latest tap is always
    /// visible, including while a previous request is being rolled back.
    private func enqueue(_ key: String, run: @escaping @MainActor (EngineClient) async throws -> Void,
                         complete: @escaping @MainActor (Bool) -> Void = { _ in }) {
        guard let engine = client else { complete(false); return }
        let previous = commands[key]?.1
        let ticket = UUID()
        let task = Task { [weak self] in
            await previous?.value
            guard !Task.isCancelled, self?.client === engine else { return }
            do {
                try await run(engine)
                if self?.client === engine { complete(true) }
            } catch {
                guard !Task.isCancelled, self?.client === engine else { return }
                complete(false)
                Toasts.shared.error(error)
            }
            if self?.commands[key]?.0 == ticket { self?.commands[key] = nil }
        }
        commands[key] = (ticket, task)
    }

    private func edit(_ room: String, _ method: String, _ params: [String: Any], change: @escaping Mailbox.Change) {
        guard let token = mailbox.begin(room, change: change) else { return }
        publish()
        var args = params
        args["roomId"] = room
        enqueue(room) { engine in
            try await engine.call(method, args)
        } complete: { [weak self] _ in
            self?.mailbox.finish(room, token: token)
            self?.publish()
        }
    }

    func setMode(_ id: String, _ mode: RoomSummary.Mode?) {
        let value = switch mode { case .all: "all"; case .mentions: "mentions"; case .mute: "mute"; case nil: "default" }
        edit(id, "setNotificationMode", ["mode": value]) { $0.mode = mode }
    }

    func markRead(_ id: String) {
        edit(id, "markRead", ["fully": true]) {
            $0.markedUnread = false
            $0.unreadMentions = 0
            $0.unreadMessages = 0
            $0.unreadNotifications = 0
        }
    }

    func markUnread(_ id: String) {
        edit(id, "setMarkedUnread", ["unread": true]) { $0.markedUnread = true }
    }

    func setFavourite(_ id: String, _ on: Bool) {
        edit(id, "setFavourite", ["favourite": on]) {
            $0.isFavourite = on
            if on { $0.isLowPriority = false }
        }
    }

    func setLowPriority(_ id: String, _ on: Bool) {
        edit(id, "setLowPriority", ["lowPriority": on]) {
            $0.isLowPriority = on
            if on { $0.isFavourite = false }
        }
    }

    func moveSpace(_ id: String, before: String?) {
        guard id != before else { return }
        var ids = topSpaces.map(\.id).filter { $0 != id }
        ids.insert(id, at: before.flatMap { ids.firstIndex(of: $0) } ?? ids.count)
        guard ids != topSpaces.map(\.id) else { return }
        let prior = rank
        arrange(ids)
        enqueue(Self.orderKey) { engine in
            try await engine.call("setAccountData", ["type": Self.orderKey, "content": ["order": ids]])
        } complete: { [weak self] ok in
            if !ok, self?.rank == ids { self?.arrange(prior) }
        }
    }

    func moveToSpace(_ id: String, _ space: String) { setSpace(id, space, adding: true) }
    func removeFromSpace(_ id: String, _ space: String) { setSpace(id, space, adding: false) }
    private func setSpace(_ id: String, _ space: String, adding: Bool) {
        let name = spaces.first { $0.id == space }?.name ?? "the space"
        enqueue(id) { engine in
            if adding { try await engine.call("addToSpace", ["roomId": id, "spaceId": space, "move": true]) }
            else { try await engine.call("removeFromSpace", ["roomId": id, "spaceId": space]) }
        } complete: { ok in
            if ok { Toasts.shared.show((adding ? "Moved to " : "Removed from ") + name) }
        }
    }

    func join(_ id: String) async throws { try await client?.call("joinRoom", ["idOrAlias": id]) }
    func leave(_ id: String) async throws {
        try await client?.call(summary(id)?.isInvite == true ? "rejectInvite" : "leaveRoom", id)
        Suggestions.forget(id)
    }
}
