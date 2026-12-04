import Foundation
import MatrixRustSDK

/// A room as the list shows it: plain values, built off the main actor.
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

    static func from(_ info: RoomInfo, latest: LatestEventValue) -> RoomSummary {
        let dmHero = info.isDm && info.heroes.count == 1 ? info.heroes.first : nil
        return RoomSummary(
            id: info.id,
            name: info.displayName ?? info.rawName ?? info.canonicalAlias ?? info.id,
            avatarURL: info.avatarUrl ?? dmHero?.avatarUrl,
            topic: info.topic,
            isDM: info.isDm,
            isSpace: info.isSpace,
            isEncrypted: info.encryptionState == .encrypted,
            isFavourite: info.isFavourite,
            isLowPriority: info.isLowPriority,
            isInvite: info.membership == .invited,
            inviterName: info.inviter?.displayName ?? info.inviter?.userId,
            dmUserId: dmHero?.userId,
            memberCount: Int(info.joinedMembersCount),
            unreadMessages: Int(info.numUnreadMessages),
            // Counted here from the messages this phone has, which after a while away is only the
            // last few; the server's count sees them all (but not into encrypted ones): the higher.
            unreadNotifications: Int(max(info.numUnreadNotifications, info.notificationCount)),
            unreadMentions: Int(max(info.numUnreadMentions, info.highlightCount)),
            markedUnread: info.isMarkedUnread,
            mode: info.cachedUserDefinedNotificationMode.map { switch $0 { case .allMessages: .all; case .mentionsAndKeywordsOnly: .mentions; case .mute: .mute } },
            latest: Self.preview(latest),
            pinned: info.pinnedEventIds,
            hasCall: info.hasRoomCall
        )
    }

    private static func preview(_ value: LatestEventValue) -> Preview? {
        switch value {
        case .remote(let ts, let sender, let isOwn, let profile, let content):
            let c = Convert.content(content, sender: Convert.name(profile) ?? sender)
            return Preview(senderName: Convert.name(profile) ?? sender, isOwn: isOwn, text: Convert.preview(c), date: Convert.date(ts), sending: false, isUpdate: Convert.isUpdate(content), still: c.still)
        case .local(let ts, let sender, let profile, let content, _):
            let c = Convert.content(content, sender: Convert.name(profile) ?? sender)
            return Preview(senderName: Convert.name(profile) ?? sender, isOwn: true, text: Convert.preview(c), date: Convert.date(ts), sending: true, still: c.still)
        default:
            return nil
        }
    }
}

/// A joined space, with every room under it (all levels).
nonisolated struct SpaceSummary: Identifiable, Equatable, Sendable {
    var id: String
    var name: String
    var avatarURL: String?
    var level: Int
    var descendants: [String]
}

nonisolated final class RoomEntriesListener: RoomListEntriesListener, @unchecked Sendable {
    let out = Forward<[RoomListEntriesUpdate]>()
    func onUpdate(roomEntriesUpdate: [RoomListEntriesUpdate]) { out.send(roomEntriesUpdate) }
}

nonisolated final class LoadingListener: RoomListLoadingStateListener, @unchecked Sendable {
    let out = Forward<RoomListLoadingState>()
    func onUpdate(state: RoomListLoadingState) { out.send(state) }
}

nonisolated final class SpacesListener: SpaceServiceSpaceFiltersListener, @unchecked Sendable {
    let out = Forward<[SpaceFilterUpdate]>()
    func onUpdate(filterUpdates: [SpaceFilterUpdate]) { out.send(filterUpdates) }
}

/// Every room, in the SDK's order (latest activity first), and the spaces they're in.
@Observable
final class Rooms {
    private(set) var order: [String] = []
    private(set) var byId: [String: RoomSummary] = [:]
    private(set) var spaces: [SpaceSummary] = []
    private(set) var loaded = false

    @ObservationIgnored private var sdkRooms: [String: Room] = [:]
    @ObservationIgnored private var handles: [TaskHandle] = []
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored private var held: [AnyObject] = []
    @ObservationIgnored private weak var service: RoomListService?
    @ObservationIgnored private var spaceFilters: [SpaceFilter] = []
    @ObservationIgnored private(set) var spaceService: SpaceService?
    @ObservationIgnored private var client: Client?
    @ObservationIgnored private var me = ""

    private static let page: UInt32 = 500

    @ObservationIgnored private var awake: @MainActor () async -> Void = {}

    init(session: Session) {
        awake = { [weak session] in await session?.awake() }
        session.whenStarted { [weak self] client, roomList in await self?.start(client, roomList) }
        session.whenStopped { [weak self] in self?.stop() }
    }

    /// Rooms, not spaces, in order.
    var all: [RoomSummary] { order.compactMap { byId[$0] }.filter { !$0.isSpace } }
    /// Invites to rooms and to spaces: a space is joined from here before it's in the strip.
    var invites: [RoomSummary] { order.compactMap { byId[$0] }.filter(\.isInvite) }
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
        guard let client else { return }
        Task {
            guard let data = try? JSONSerialization.data(withJSONObject: ["order": ids]) else { return }
            do { try await client.setAccountData(eventType: Self.spaceOrderType, content: String(decoding: data, as: UTF8.self)) }
            catch { Toasts.shared.error(error) }
        }
    }

    func room(_ id: String) -> Room? { sdkRooms[id] }
    func summary(_ id: String) -> RoomSummary? { byId[id] }

    /// The rooms in a space (all levels), or every room.
    func rooms(in space: String?) -> [RoomSummary] {
        guard let space, let s = spaces.first(where: { $0.id == space }) else { return all }
        let set = Set(s.descendants)
        return all.filter { set.contains($0.id) }
    }

    func badge(space: String) -> (mentions: Int, unread: Bool) {
        var mentions = 0
        var unread = false
        for r in rooms(in: space) where !r.isInvite {
            let b = r.badge
            if b.mention { mentions += b.count }
            if b.count > 0 || b.dot { unread = true }
        }
        return (mentions, unread)
    }

    // MARK: Lifecycle

    private func start(_ client: Client, _ roomList: RoomListService) async {
        service = roomList
        self.client = client
        me = (try? client.userId()) ?? ""
        if let json = try? await client.accountData(eventType: Self.spaceOrderType),
           let obj = try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any],
           let order = obj["order"] as? [String] {
            spaceOrder = order
        }
        do {
            let list = try await roomList.allRooms()
            let loading = LoadingListener()
            let result = try list.loadingState(listener: loading)
            handles.append(result.stateStream)
            let entries = RoomEntriesListener()
            let adapters = list.entriesWithDynamicAdapters(pageSize: Self.page, listener: entries)
            handles.append(adapters.entriesStream())
            // The entries stream reads the list these keep alive.
            held = [list, adapters, loading, entries]
            let controller = adapters.controller()
            _ = controller.setFilter(kind: .all(filters: [.nonLeft, .deduplicateVersions]))
            var pages: UInt32 = 1
            let onLoading: @MainActor (RoomListLoadingState) -> Void = { [weak self] state in
                guard case .loaded(let max) = state else { return }
                // Every room: spaces filter here, not in the SDK.
                while let max, pages * Self.page < max { controller.addOnePage(); pages += 1 }
                // Loaded once the chats themselves are here, not just their count: otherwise the
                // list says "No chats yet" for a moment at launch.
                if (max ?? 0) == 0 { self?.loaded = true }
            }
            onLoading(result.state)
            tasks.append(Task { for await s in loading.out.stream { onLoading(s) } })
            tasks.append(Task { [weak self] in
                for await updates in entries.out.stream { await self?.apply(updates) }
            })
        } catch {
            loaded = true
        }

        let spaces = await client.spaceService()
        spaceService = spaces
        spaceFilters = await spaces.spaceFilters()
        publishSpaces()
        let listener = SpacesListener()
        handles.append(await spaces.subscribeToSpaceFilters(listener: listener))
        held.append(listener)
        tasks.append(Task { [weak self] in
            for await updates in listener.out.stream {
                guard let self else { return }
                spaceFilters = Self.applyDiffs(spaceFilters, updates.map(SpaceDiff.init))
                publishSpaces()
            }
        })
    }

    private func stop() {
        for h in handles { h.cancel() }
        for t in tasks { t.cancel() }
        handles = []
        tasks = []
        held = []
        sdkRooms = [:]
        order = []
        seen = []
        pending = []
        byId = [:]
        spaces = []
        editable = []
        spaceFilters = []
        spaceOrder = []
        client = nil
        lookedUp = []
        lookups = []
        loaded = false
    }

    /// The spaces you can put rooms in.
    private(set) var editable: Set<String> = []

    /// The space a room sits in directly: the deepest one holding it.
    func parent(of roomId: String) -> String? {
        spaces.filter { $0.descendants.contains(roomId) }.max { $0.level < $1.level }?.id
    }

    /// Puts a room in a space, out of the other spaces it was in.
    func moveToSpace(_ roomId: String, _ spaceId: String) {
        guard let spaceService else { return }
        let name = spaces.first { $0.id == spaceId }?.name ?? "the space"
        Task {
            do {
                for p in try await spaceService.joinedParentIdsOfChild(childId: roomId) where p != spaceId {
                    try await spaceService.removeChildFromSpace(childId: roomId, spaceId: p)
                }
                try await spaceService.addChildToSpace(childId: roomId, spaceId: spaceId)
                Toasts.shared.show("Moved to \(name)")
            } catch { Toasts.shared.error(error) }
        }
    }

    func removeFromSpace(_ roomId: String, _ spaceId: String) {
        guard let spaceService else { return }
        let name = spaces.first { $0.id == spaceId }?.name ?? "the space"
        Task {
            do {
                try await spaceService.removeChildFromSpace(childId: roomId, spaceId: spaceId)
                Toasts.shared.show("Removed from \(name)")
            } catch { Toasts.shared.error(error) }
        }
    }

    private func publishSpaces() {
        if let spaceService { Task { editable = Set(await spaceService.editableSpaces().map(\.roomId)) } }
        let filters = spaceFilters
        let direct = Dictionary(filters.map { ($0.spaceRoom.roomId, $0.descendants) }, uniquingKeysWith: { a, _ in a })
        func closure(_ id: String, _ seen: inout Set<String>) {
            guard seen.insert(id).inserted else { return }
            for d in direct[id] ?? [] { closure(d, &seen) }
        }
        spaces = filters.map { f in
            var all = Set<String>()
            closure(f.spaceRoom.roomId, &all)
            all.remove(f.spaceRoom.roomId)
            return SpaceSummary(id: f.spaceRoom.roomId, name: f.spaceRoom.displayName, avatarURL: f.spaceRoom.avatarUrl, level: Int(f.level), descendants: Array(all))
        }
    }

    // MARK: Entries

    private func apply(_ updates: [RoomListEntriesUpdate]) async {
        var changed: [Room] = []
        func track(_ room: Room) -> String {
            let id = room.id()
            sdkRooms[id] = room
            changed.append(room)
            return id
        }
        var list = order
        for u in updates {
            switch u {
            case .append(let values): list.append(contentsOf: values.map(track))
            case .clear: list.removeAll()
            case .pushFront(let v): list.insert(track(v), at: 0)
            case .pushBack(let v): list.append(track(v))
            case .popFront: if !list.isEmpty { list.removeFirst() }
            case .popBack: if !list.isEmpty { list.removeLast() }
            case .insert(let i, let v): list.insert(track(v), at: min(Int(i), list.count))
            case .set(let i, let v): if Int(i) < list.count { list[Int(i)] = track(v) }
            case .remove(let i): if Int(i) < list.count { list.remove(at: Int(i)) }
            case .truncate(let n): if Int(n) < list.count { list.removeSubrange(Int(n)...) }
            case .reset(let values): list = values.map(track)
            }
        }
        let summaries = await Self.summarize(changed)
        for s in summaries {
            // Keep the last message known when the SDK briefly has none.
            var s = s
            if s.latest == nil, let known = byId[s.id]?.latest { s.latest = known }
            withLastMessage(&s)
            if let m = chosenMode(s.id) { s.mode = m.mode }
            if byId[s.id] != s { byId[s.id] = s }
        }
        if order != list { order = list }
        if !loaded, !summaries.isEmpty { loaded = true }
    }

    nonisolated private static func summarize(_ rooms: [Room]) async -> [RoomSummary] {
        await withTaskGroup(of: RoomSummary?.self) { group in
            for room in rooms {
                group.addTask {
                    guard let info = try? await room.roomInfo() else { return nil }
                    let latest = await room.latestEvent()
                    var s = RoomSummary.from(info, latest: latest)
                    // The sender's profile can lag the message: their name from the room's members.
                    if case .remote(_, let sender, _, let profile, _) = latest, Convert.name(profile) == nil,
                       let name = try? await room.memberDisplayName(userId: sender) {
                        s.latest?.senderName = name
                    }
                    return s
                }
            }
            var out: [RoomSummary] = []
            for await s in group { if let s { out.append(s) } }
            return out
        }
    }

    /// Re-read one room (after changing its notifications or tags).
    func refresh(_ id: String) {
        guard let room = sdkRooms[id] else { return }
        Task {
            guard var s = await Self.summarize([room]).first else { return }
            if s.latest == nil { s.latest = byId[id]?.latest }
            withLastMessage(&s)
            if let m = chosenMode(id) { s.mode = m.mode }
            byId[id] = s
        }
    }

    // The SDK's latest event can be a chat update ("aiden accepted an invite"). For Show chat updates
    // off, a summary whose latest is one also carries the message before it: the one known already,
    // or one looked up in the room's history, a room at a time.
    @ObservationIgnored private var lookedUp = Set<String>()
    @ObservationIgnored private var lookups: [String] = []
    @ObservationIgnored private var lookingUp = false

    private func withLastMessage(_ s: inout RoomSummary) {
        // None at all, on a new device, when its newest events are reactions or a thread's replies
        // (which the SDK passes over): the last message is looked up the same way.
        let missing = s.latest == nil && !s.isSpace
        guard s.latest?.isUpdate == true || missing else { return }
        let before = byId[s.id]
        if !missing, let known = before?.latest.flatMap({ $0.isUpdate ? nil : $0 }) ?? before?.lastMessage {
            s.lastMessage = known
            return
        }
        guard !s.isInvite, lookedUp.insert(s.id).inserted else { return }
        lookups.append(s.id)
        guard !lookingUp else { return }
        lookingUp = true
        Task { [weak self] in
            while let self, !self.lookups.isEmpty {
                await self.awake()
                guard !self.lookups.isEmpty else { break }
                let id = self.lookups.removeFirst()
                guard let room = self.sdkRooms[id], let found = await Self.lastMessage(room, me: self.me) else { continue }
                guard var s = self.byId[id] else { continue }
                if s.latest == nil {
                    s.latest = found
                    self.byId[id] = s
                } else if s.latest?.isUpdate == true, s.lastMessage == nil {
                    s.lastMessage = found
                    self.byId[id] = s
                }
            }
            self?.lookingUp = false
        }
    }

    /// The latest message in a room that isn't a chat update: from what the room has cached, then
    /// up to three pages more.
    nonisolated private static func lastMessage(_ room: Room, me: String) async -> RoomSummary.Preview? {
        guard let timeline = try? await room.timelineWithConfiguration(configuration: TimelineConfiguration(
            focus: .live(hideThreadedEvents: true), filter: .all, internalIdPrefix: nil, dateDividerMode: .daily,
            trackReadReceipts: .allEvents, reportUtds: false)) else { return nil }
        let diffs = TimelineDiffs(me: me)
        let box = ItemsBox()
        let reader = Task { for await ops in diffs.out.stream { box.apply(ops) } }
        let handle = await timeline.addListener(listener: diffs)
        defer { handle.cancel(); reader.cancel() }
        func find() -> TEvent? {
            box.items.last { i in
                guard let e = i.event else { return false }
                if case .notice(_, update: true) = e.content { return false }
                return e.content != .unsupported
            }?.event
        }
        // An empty cache sends nothing: don't wait on it for long.
        for _ in 0..<15 where !box.arrived { try? await Task.sleep(for: .milliseconds(100)) }
        var page = 0
        while find() == nil, page < 3 {
            page += 1
            let start = (try? await timeline.paginateBackwards(numEvents: 20)) ?? true
            // The page's items can arrive just after it says it's done.
            try? await Task.sleep(for: .milliseconds(200))
            if start { break }
        }
        guard let e = find() else { return nil }
        return RoomSummary.Preview(senderName: e.senderName ?? e.senderId, isOwn: e.isOwn, text: Convert.preview(e.content), date: e.date, sending: false, still: e.content.still)
    }

    /// A notification mode just chosen here: the SDK's cached one catches up only after the
    /// push rules sync back, so the list shows this until then.
    @ObservationIgnored private var chosen: [String: (mode: RoomSummary.Mode?, at: Date)] = [:]
    private func chosenMode(_ id: String) -> (mode: RoomSummary.Mode?, at: Date)? {
        guard let c = chosen[id], Date.now.timeIntervalSince(c.at) < 20 else { return nil }
        return c
    }

    /// Opening a room subscribes it to a bigger sync window, as the web app does.
    func subscribe(_ id: String) { Task { try? await service?.setRoomSubscriptions(roomIds: [id]) } }

    @ObservationIgnored private var seen = Set<String>()
    @ObservationIgnored private var pending = Set<String>()
    @ObservationIgnored private var flush: Task<Void, Never>?

    /// Rows on screen subscribe their rooms too, in one batch: the list's sync sends only each room's
    /// newest event, and when that's a reaction or an edit the row has nothing to show until it gets more.
    func onScreen(_ id: String) {
        guard seen.insert(id).inserted else { return }
        pending.insert(id)
        flush?.cancel()
        flush = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(120))
            guard let self, !Task.isCancelled else { return }
            let ids = Array(pending)
            pending = []
            try? await service?.setRoomSubscriptions(roomIds: ids)
            // Some servers send a subscribed room's history only once it changes: page back the rows
            // still without a message, one at a time, and let the SDK pick the preview from that.
            for id in ids where byId[id]?.latest == nil && byId[id]?.isInvite == false {
                guard let room = sdkRooms[id], let timeline = try? await room.timeline() else { continue }
                _ = try? await timeline.paginateBackwards(numEvents: 10)
            }
        }
    }

    // MARK: Generic diffs

    nonisolated enum SpaceDiff {
        case append([SpaceFilter]), clear, pushFront(SpaceFilter), pushBack(SpaceFilter), popFront, popBack
        case insert(Int, SpaceFilter), set(Int, SpaceFilter), remove(Int), truncate(Int), reset([SpaceFilter])
        init(_ u: SpaceFilterUpdate) {
            switch u {
            case .append(let v): self = .append(v)
            case .clear: self = .clear
            case .pushFront(let v): self = .pushFront(v)
            case .pushBack(let v): self = .pushBack(v)
            case .popFront: self = .popFront
            case .popBack: self = .popBack
            case .insert(let i, let v): self = .insert(Int(i), v)
            case .set(let i, let v): self = .set(Int(i), v)
            case .remove(let i): self = .remove(Int(i))
            case .truncate(let n): self = .truncate(Int(n))
            case .reset(let v): self = .reset(v)
            }
        }
    }

    private static func applyDiffs(_ list: [SpaceFilter], _ diffs: [SpaceDiff]) -> [SpaceFilter] {
        var out = list
        for d in diffs {
            switch d {
            case .append(let v): out.append(contentsOf: v)
            case .clear: out.removeAll()
            case .pushFront(let v): out.insert(v, at: 0)
            case .pushBack(let v): out.append(v)
            case .popFront: if !out.isEmpty { out.removeFirst() }
            case .popBack: if !out.isEmpty { out.removeLast() }
            case .insert(let i, let v): out.insert(v, at: min(i, out.count))
            case .set(let i, let v): if i < out.count { out[i] = v }
            case .remove(let i): if i < out.count { out.remove(at: i) }
            case .truncate(let n): if n < out.count { out.removeSubrange(n...) }
            case .reset(let v): out = v
            }
        }
        return out
    }

    // MARK: Actions

    func setMode(_ id: String, _ mode: RoomSummary.Mode?, client: Client?) {
        guard let client else { return }
        chosen[id] = (mode, .now)
        byId[id]?.mode = mode
        Task {
            let settings = await client.getNotificationSettings()
            if let mode {
                let sdkMode: RoomNotificationMode = switch mode { case .all: .allMessages; case .mentions: .mentionsAndKeywordsOnly; case .mute: .mute }
                try? await settings.setRoomNotificationMode(roomId: id, mode: sdkMode)
            } else {
                try? await settings.restoreDefaultRoomNotificationMode(roomId: id)
            }
            refresh(id)
        }
    }

    func markRead(_ id: String) {
        guard let room = sdkRooms[id] else { return }
        Task {
            try? await room.markAsRead(receiptType: .read)
            if byId[id]?.markedUnread == true { try? await room.setUnreadFlag(newValue: false) }
            refresh(id)
        }
    }

    func markUnread(_ id: String) {
        guard let room = sdkRooms[id] else { return }
        byId[id]?.markedUnread = true
        Task { try? await room.setUnreadFlag(newValue: true); refresh(id) }
    }

    /// Pinned to the top of the list, on every device (the `m.favourite` tag).
    func setFavourite(_ id: String, _ on: Bool) {
        guard let room = sdkRooms[id] else { return }
        byId[id]?.isFavourite = on
        if on { byId[id]?.isLowPriority = false }
        Task { try? await room.setIsFavourite(isFavourite: on, tagOrder: nil); refresh(id) }
    }

    /// Kept at the bottom of the list (the `m.lowpriority` tag).
    func setLowPriority(_ id: String, _ on: Bool) {
        guard let room = sdkRooms[id] else { return }
        byId[id]?.isLowPriority = on
        if on { byId[id]?.isFavourite = false }
        Task { try? await room.setIsLowPriority(isLowPriority: on, tagOrder: nil); refresh(id) }
    }

    func join(_ id: String) async throws { try await sdkRooms[id]?.join() }
    func leave(_ id: String) async throws {
        try await sdkRooms[id]?.leave()
        Suggestions.forget(id)
    }
}

/// A timeline's items as they arrive, for a one-off look through it.
nonisolated final class ItemsBox: @unchecked Sendable {
    private let lock = NSLock()
    private var list: [TItem] = []
    private var got = false
    var items: [TItem] { lock.withLock { list } }
    var arrived: Bool { lock.withLock { got } }
    func apply(_ ops: [ItemOp]) { lock.withLock { list.apply(ops); got = true } }
}
