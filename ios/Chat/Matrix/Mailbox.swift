import AzaStoreRows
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
        /// It couldn't be sent, and waits for you.
        var failed = false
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
    /// Who's writing there now, by name.
    var typing: [String] = []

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

/// The list observes only the information needed to position and search rows.
/// A visible row and an open room observe the full value independently.
@Observable
final class RoomEntry: Identifiable {
    nonisolated let id: String
    private(set) var summary: RoomSummary
    private(set) var name: String
    private(set) var group: Group
    private(set) var badge: Badge
    enum Group { case invite, space, pinned, recent, low }

    struct Badge: Equatable {
        let mentions: Int
        let unread: Bool
        init(_ value: RoomSummary) {
            let b = value.badge
            mentions = b.mention ? b.count : 0
            unread = b.count > 0 || b.dot
        }
    }

    static func section(_ value: RoomSummary) -> Group {
        if value.isInvite { return .invite }
        if value.isSpace { return .space }
        return value.isFavourite ? .pinned : value.isLowPriority ? .low : .recent
    }

    init(_ value: RoomSummary) {
        id = value.id
        summary = value
        name = value.name.lowercased()
        group = Self.section(value)
        badge = Badge(value)
    }

    func replace(_ value: RoomSummary) {
        guard summary != value else { return }
        if summary.name != value.name { name = value.name.lowercased() }
        let next = Self.section(value)
        if group != next { group = next }
        let counts = Badge(value)
        if badge != counts { badge = counts }
        summary = value
    }
}

/// A structural snapshot. A receipt, draft or new preview only invalidates its
/// own row. A reorder or a move between sections publishes a new snapshot.
struct RoomCatalog {
    struct Section: Identifiable {
        let id: RoomEntry.Group
        let title: String?
        let entries: [RoomEntry]
    }

    private(set) var chats = [RoomEntry]()
    private(set) var invites = [RoomEntry]()
    private(set) var sections = [Section]()

    init(_ ordered: [RoomEntry] = []) {
        var pinned = [RoomEntry](), recent = [RoomEntry](), low = [RoomEntry]()
        for entry in ordered {
            switch entry.group {
            case .space: continue
            case .invite: invites.append(entry); continue
            case .pinned: pinned.append(entry)
            case .recent: recent.append(entry)
            case .low: low.append(entry)
            }
            chats.append(entry)
        }
        if !invites.isEmpty { sections.append(Section(id: .invite, title: "Invites", entries: invites)) }
        if !pinned.isEmpty { sections.append(Section(id: .pinned, title: "Pinned", entries: pinned)) }
        if !recent.isEmpty {
            let title = pinned.isEmpty ? (invites.isEmpty ? nil : "Chats") : "Recent"
            sections.append(Section(id: .recent, title: title, entries: recent))
        }
        if !low.isEmpty { sections.append(Section(id: .low, title: "Low priority", entries: low)) }
    }

    func scoped(to members: Set<String>?) -> RoomCatalog {
        guard let members else { return self }
        return RoomCatalog(chats.filter { members.contains($0.id) })
    }
}

/// Stream order belongs to the engine. Content updates never copy the order.
/// Pending edits compose over the latest server row, including any new messages
/// that arrived during a menu action. Each completion removes just its own edit.
@Observable
final class Mailbox {
    typealias Change = (inout RoomSummary) -> Void
    private struct Edit {
        let id: UUID
        let change: Change
    }

    @ObservationIgnored private var entries: [String: RoomEntry] = [:]
    @ObservationIgnored private var overlays: [String: (source: RoomSummary, edits: [Edit])] = [:]
    @ObservationIgnored private var order: [String] = []
    @ObservationIgnored private(set) var notifications = 0
    @ObservationIgnored private(set) var sending = 0
    private(set) var catalog = RoomCatalog()
    @ObservationIgnored private var regroup = false
    private(set) var ordered: [RoomEntry] = []
    private(set) var loaded = false
    private var membership = 0

    func entry(_ id: String) -> RoomEntry? {
        _ = membership
        return entries[id]
    }

    private func account(_ value: RoomSummary, sign: Int) {
        if !value.isInvite && value.mode != .mute { notifications += sign * value.unreadNotifications }
        if value.latest?.sending == true { sending += sign }
    }

    private func display(_ value: RoomSummary) {
        var updated = value
        if let state = overlays[value.id] {
            for edit in state.edits { edit.change(&updated) }
        }
        if let row = entries[value.id] {
            if row.summary == updated { return }
            account(row.summary, sign: -1)
            if row.group != RoomEntry.section(updated) { regroup = true }
            row.replace(updated)
        } else {
            entries[value.id] = RoomEntry(updated)
        }
        account(updated, sign: 1)
    }

    private func publish() {
        guard regroup else { return }
        regroup = false
        catalog = RoomCatalog(ordered)
    }

    func apply(_ change: RoomsChange) {
        var ids = change.first ? [] : order
        for edit in change.edits {
            switch edit {
            case .reset(let rows): ids = change.rooms[rows].map(\.id)
            case .remove(let at, let count): ids.removeSubrange(at..<at + count)
            case .move(let from, let to): ids.insert(ids.remove(at: from), at: to)
            case .insert(let at, let rows): ids.insert(contentsOf: change.rooms[rows].map(\.id), at: at)
            case .update: break
            }
        }
        var changedMembers = false
        for room in change.rooms {
            if entries[room.id] == nil { changedMembers = true }
            overlays[room.id]?.source = room
            display(room)
        }
        if ids != order {
            let retained = Set(ids)
            for id in order where !retained.contains(id) {
                if let row = entries.removeValue(forKey: id) { account(row.summary, sign: -1); changedMembers = true }
                overlays[id] = nil
            }
            order = ids
            ordered = order.compactMap { entries[$0] }
            regroup = true
        }
        if changedMembers { membership &+= 1 }
        publish()
        if let now = change.loaded, loaded != now { loaded = now }
    }

    func begin(_ id: String, change: @escaping Change) -> UUID? {
        guard let row = entries[id] else { return nil }
        let edit = Edit(id: UUID(), change: change)
        if overlays[id] == nil { overlays[id] = (row.summary, []) }
        overlays[id]?.edits.append(edit)
        if let source = overlays[id]?.source { display(source) }
        publish()
        return edit.id
    }

    func finish(_ id: String, token: UUID) {
        guard var state = overlays[id], let i = state.edits.firstIndex(where: { $0.id == token }) else { return }
        state.edits.remove(at: i)
        overlays[id] = state.edits.isEmpty ? nil : state
        display(state.source)
        publish()
    }
}
