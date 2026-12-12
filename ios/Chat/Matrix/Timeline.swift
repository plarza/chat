import SwiftUI
import Foundation
import UIKit

/// One room's messages (or one thread's, its pinned messages, or a window around one message),
/// live: the engine's `timeline:` topic, a snapshot and then changes to it.
@Observable
final class TimelineModel {
    let roomId: String
    let threadRoot: String?
    private(set) var items: [TItem] = [] {
        didSet { layout = nil }
    }

    // Changes to scroll position, typing or selection can redraw a list with no new items.
    @ObservationIgnored private var layout: (deleted: Bool, updates: Bool, root: String?, rows: [TimelineRow])?

    func rows(deleted: Bool, updates: Bool, excluding root: String?) -> [TimelineRow] {
        let items = self.items
        if let layout, layout.deleted == deleted, layout.updates == updates, layout.root == root {
            return layout.rows
        }
        let rows = TimelineRow.make(items, deleted: deleted, updates: updates, excluding: root)
        layout = (deleted, updates, root, rows)
        return rows
    }

    private(set) var ready = false
    private(set) var paginating = false
    private(set) var atStart = false
    private(set) var typing: [String] = []

    @ObservationIgnored private let client: EngineClient
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored let me: String

    /// The room's pinned messages rather than its history.
    let pinned: Bool
    /// A window of history around this message rather than the room's latest (a jump to a message
    /// too far back to page to): it loads newer ones as you scroll down, and sends no receipts.
    let focus: String?
    /// The newest message is loaded (always, but for a window around one).
    private(set) var atEnd = true
    /// Couldn't open: the message to open around isn't there to load.
    private(set) var failed = false
    /// What others may see: read receipts and typing (Settings → Security → Privacy).
    @ObservationIgnored var privacy: () -> (receipts: Bool, typing: Bool) = { (true, true) }

    init(roomId: String, client: EngineClient, threadRoot: String? = nil, pinned: Bool = false, focus: String? = nil) {
        self.roomId = roomId
        self.client = client
        me = client.userId
        self.threadRoot = threadRoot
        self.pinned = pinned
        self.focus = focus
        atEnd = focus == nil
    }

    /// The view's key in the engine: the room, then a thread, `pinned` or `at:<event>`.
    private var view: String? { pinned ? "pinned" : focus.map { "at:\($0)" } ?? threadRoot }
    private var topic: String { "timeline:\(roomId)" + (view.map { "|\($0)" } ?? "") }

    func open() async {
        guard tasks.isEmpty else { return }
        let updates = client.decoded(client.watch(topic), as: Wire.TimelineEvent.self)
        tasks.append(Task { [weak self] in
            for await e in updates { self?.apply(e) }
        })
        if threadRoot == nil, !pinned, focus == nil {
            let typing = client.watch("typing:\(roomId)")
            tasks.append(Task { [weak self] in
                for await u in typing {
                    guard let ids = Wire.decode([String].self, u.data) else { continue }
                    self?.typing = ids.filter { $0 != self?.me }
                }
            })
        }
        // Who has read what, by name and picture: the member list has them.
        let client = client
        let roomId = roomId
        tasks.append(Task { [weak self] in
            guard let list = try? await client.call("members", roomId, as: [Wire.Member].self) else { return }
            var names: [String: String] = [:], avatars: [String: String] = [:]
            for m in list {
                if let n = m.displayName, !n.isEmpty { names[m.userId] = n }
                if let a = m.avatarUrl { avatars[m.userId] = a }
            }
            guard let self else { return }
            self.names = names
            self.avatars = avatars
            let named = self.items.map(self.named)
            if named != self.items { self.items = named }
        })
        if focus != nil, !ready {
            // A window waits for its first snapshot. A newer jump can cancel this
            // wait immediately, even if the server never answers.
            let timeout = Task { [weak self] in
                do { try await Task.sleep(for: .seconds(8)) } catch { return }
                guard let self, !self.ready else { return }
                self.failed = true
                self.finishOpening()
            }
            await withTaskCancellationHandler {
                await withCheckedContinuation { opening = $0 }
            } onCancel: {
                Task { @MainActor [weak self] in self?.finishOpening() }
            }
            timeout.cancel()
        }
    }

    @ObservationIgnored private var opening: CheckedContinuation<Void, Never>?

    private func finishOpening() {
        opening?.resume()
        opening = nil
    }

    func close() {
        for t in tasks { t.cancel() }
        tasks = []
        finishOpening()
    }

    /// Members' display names and pictures, by user ID.
    @ObservationIgnored private var names: [String: String] = [:]
    @ObservationIgnored private var avatars: [String: String] = [:]

    /// Readers by name and picture.
    private func named(_ item: TItem) -> TItem {
        guard var e = item.event, !e.readBy.isEmpty, !names.isEmpty || !avatars.isEmpty else { return item }
        var changed = false
        for i in e.readBy.indices {
            let id = e.readBy[i].userId
            guard e.readBy[i].name != names[id] || e.readBy[i].avatar != avatars[id] else { continue }
            e.readBy[i].name = names[id]
            e.readBy[i].avatar = avatars[id]
            changed = true
        }
        return changed ? TItem(id: item.id, kind: .event(e)) : item
    }

    private static func reactionChange(_ x: TItem, _ y: TItem) -> Bool {
        guard x.id == y.id, let e = x.event, var f = y.event, e.reactions != f.reactions else { return false }
        f.reactions = e.reactions
        return e == f
    }

    /// The same messages, some with different reactions.
    private static func onlyReactions(_ a: [TItem], _ b: [TItem]) -> Bool {
        guard a.count == b.count else { return false }
        var changed = false
        for (x, y) in zip(a, b) where x != y {
            guard reactionChange(x, y) else { return false }
            changed = true
        }
        return changed
    }

    /// Which version of the engine's list `items` is: a diff applies only to the version it was
    /// made from (`Wire.TimelineEvent`).
    @ObservationIgnored private var version: UInt64?
    /// Asked the engine for the whole list again: a diff didn't follow on from `items`.
    @ObservationIgnored private var resyncing = false

    /// The whole list again, from the engine: what's shown stays until it comes, never a list made
    /// by applying a change to one it wasn't made from.
    private func resync() {
        guard !resyncing else { return }
        resyncing = true
        let client = client, topic = topic
        Task { [weak self] in
            _ = try? await client.call("timelineSnapshot", ["topic": topic])
            self?.resyncing = false
        }
    }

    private func apply(_ e: Wire.TimelineEvent) {
        let next: [TItem]
        switch e.kind {
        case "snapshot":
            guard let v = e.v else { return }
            // One from before the list this shows: nothing to do.
            if let have = version, have > v { return }
            version = v
            next = (e.items ?? []).map { named($0.app) }
            if let p = e.pagination { pagination(p) }
        case "diff":
            guard let v = e.v, let base = e.base else { return }
            if let have = version, have >= v { return }
            guard version == base else { return resync() }
            // Progress, receipts, reactions and edits usually update exactly one
            // row. Only regroup the list if a layout input actually changed.
            if let ops = e.ops, ops.count == 1, case let .set(i, value) = ops[0] {
                guard items.indices.contains(i) else { return resync() }
                version = v
                let old = items[i], row = named(value.app)
                if old != row {
                    let keep = old.id == row.id && old.eventId == row.eventId && old.layout == row.layout
                    let saved = keep ? layout : nil
                    if ready, Self.reactionChange(old, row), !UIAccessibility.isReduceMotionEnabled {
                        withAnimation(.spring(duration: 0.34, bounce: 0.2)) { items[i] = row }
                    } else {
                        items[i] = row
                    }
                    layout = saved
                }
                failed = false
                ready = true
                finishOpening()
                return
            }
            version = v
            var list = items
            Wire.apply((e.ops ?? []).map { $0.map { self.named($0.app) } }, to: &list)
            next = list
        default:
            if let p = e.state ?? e.pagination { pagination(p) }
            return
        }
        // A reaction makes its message taller: the conversation makes room in one movement with the
        // chip, rather than jumping and then showing it.
        if ready, Self.onlyReactions(items, next), !UIAccessibility.isReduceMotionEnabled {
            withAnimation(.spring(duration: 0.34, bounce: 0.2)) { items = next }
        } else if items != next {
            items = next
        }
        failed = false
        ready = true
        finishOpening()
        // A short history: more of it straight away.
        if e.kind == "snapshot", !pinned, focus == nil, !atStart, next.lazy.filter({ $0.event != nil }).prefix(20).count < 20 {
            Task { await paginate() }
        }
    }

    private func pagination(_ p: String) {
        paginating = p == "loading"
        atStart = p == "start"
    }

    // MARK: Actions

    /// The engine's id for a message: its event id, or its transaction while it's on its way.
    private func item(_ e: TEvent) -> String? { e.eventId ?? e.txnId.map { "txn:\($0)" } }

    private var thread: [String: Any] { threadRoot.map { ["threadRoot": $0] } ?? [:] }

    private func args(_ more: [String: Any]) -> [String: Any] {
        var a: [String: Any] = ["roomId": roomId]
        a.merge(thread) { x, _ in x }
        a.merge(more) { _, y in y }
        return a
    }

    private func act(_ method: String, _ arg: [String: Any], quietly: Bool = false) {
        let client = client
        Task {
            do { try await client.call(method, arg) } catch { if !quietly { Toasts.shared.error(error) } }
        }
    }

    func paginate() async {
        guard !paginating, !atStart, !pinned else { return }
        paginating = true
        defer { paginating = false }
        var a: [String: Any] = ["roomId": roomId, "count": 40]
        if let view { a["threadRoot"] = view }
        // It answers whether it reached the chat's start.
        if (try? await client.call("paginate", a)) as? Bool == true { atStart = true }
    }

    /// Newer messages, in a window around one, until the latest.
    func paginateForwards() async {
        guard let focus, !atEnd, !paginatingForwards else { return }
        paginatingForwards = true
        defer { paginatingForwards = false }
        // It answers whether it reached the newest.
        if (try? await client.call("paginateForward", ["roomId": roomId, "threadRoot": "at:\(focus)", "count": 40])) as? Bool == true { atEnd = true }
    }
    @ObservationIgnored private var paginatingForwards = false

    /// Whether a chat is bridged (WhatsApp, Discord and the like): a bridge says so in the room's state.
    private static var bridgedRooms: [String: Bool] = [:]
    static func bridged(_ roomId: String) async -> Bool {
        if let known = bridgedRooms[roomId] { return known }
        let state = (try? await API.call(Media.shared.client, "GET", "/_matrix/client/v3/rooms/\(API.path(roomId))/state")) as? [[String: Any]]
        let bridged = state?.contains { ["m.bridge", "uk.half-shot.bridge"].contains($0["type"] as? String ?? "") } ?? false
        if state != nil { bridgedRooms[roomId] = bridged }
        return bridged
    }

    @ObservationIgnored private var sending: Task<Void, Never>?
    @ObservationIgnored private var uploadLimit: Int?

    private func loadUploadLimit() async {
        guard uploadLimit == nil else { return }
        for path in ["/_matrix/client/v1/media/config", "/_matrix/media/v3/config"] {
            if let config = try? await client.api("GET", path) as? [String: Any],
               let size = config["m.upload.size"] as? Int, size > 0 {
                uploadLimit = size
                return
            }
        }
    }

    /// One message: the first photo or file carries the text (and the reply), any others follow it.
    /// Anything that can't be put on its way out is handed back.
    func send(_ text: String, emotes: [String: String] = [:], attachments: [Attachment] = [], replyTo: TEvent? = nil, failed: @escaping @MainActor (String, [Attachment]) -> Void) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !body.isEmpty || !attachments.isEmpty else { return }
        let client = client
        let base = args([:])
        // Photos and videos take a moment to make ready: the app finishes them in the background.
        if !attachments.isEmpty { Session.preparing += 1 }
        // Keep later messages behind a video being prepared for the same timeline.
        let previous = sending
        sending = Task {
            defer { if !attachments.isEmpty { Session.preparing -= 1 } }
            await previous?.value
            var body = body
            var left = attachments
            do {
                if attachments.isEmpty {
                    var a = base
                    a["body"] = body
                    a["emotes"] = emotes
                    a["mentions"] = NSNull()
                    if let id = replyTo?.eventId { a["replyTo"] = id }
                    try await client.call("send", a)
                }
                if !attachments.isEmpty { await loadUploadLimit() }
                let bridged = attachments.contains { $0.original != nil || $0.kind == .video } ? await Self.bridged(roomId) : false
                for (i, picked) in attachments.enumerated() {
                    let a = await picked.ready(bridged: bridged, uploadLimit: uploadLimit)
                    if let uploadLimit, a.data.count > uploadLimit {
                        let limit = ByteCountFormatter.string(fromByteCount: Int64(uploadLimit), countStyle: .binary)
                        throw ChatError("\(a.filename) exceeds the server’s \(limit) upload limit.")
                    }
                    var args = base
                    args["localId"] = a.id.uuidString
                    args["filename"] = a.filename
                    args["mimetype"] = a.mimetype
                    args["kind"] = switch a.kind { case .image: "image"; case .video: "video"; case .audio: "audio"; case .file: "file" }
                    if let s = a.size { args["width"] = Int(s.width); args["height"] = Int(s.height) }
                    if let d = a.duration { args["durationMs"] = Int(d * 1000) }
                    if let t = a.thumb { args["thumbnail"] = ["mimetype": "image/jpeg", "width": Int(t.size.width), "height": Int(t.size.height)] }
                    if !body.isEmpty { args["caption"] = body; args["emotes"] = emotes; args["mentions"] = NSNull() }
                    if i == 0, let id = replyTo?.eventId { args["replyTo"] = id }
                    // Each is queued before the next, so they arrive in order.
                    try await client.sendAttachment(args, data: a.data, thumbnail: a.thumb?.data)
                    body = ""
                    left.removeFirst()
                }
            } catch {
                Toasts.shared.error(error)
                failed(body, left)
            }
        }
    }

    func edit(_ e: TEvent, to text: String, emotes: [String: String] = [:]) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let id = item(e), !body.isEmpty else { return }
        act("edit", args(["itemId": id, "body": body, "emotes": emotes, "caption": e.content.caption != nil]))
    }

    func sendSticker(_ s: Emotes.Emote) {
        var info: [String: Any] = [:]
        if let w = s.width { info["w"] = w }
        if let h = s.height { info["h"] = h }
        if let m = s.mimetype { info["mimetype"] = m }
        if let size = s.size { info["size"] = size }
        act("sendSticker", args(["url": s.url, "body": s.body ?? s.shortcode, "info": info]))
    }

    func react(_ e: TEvent, _ key: String) {
        guard let id = item(e) else { return }
        act("react", args(["itemId": id, "key": key]), quietly: true)
    }

    func delete(_ e: TEvent) {
        guard let id = item(e) else { return }
        act("redact", args(["itemId": id]))
    }

    func pin(_ e: TEvent, _ on: Bool) {
        guard let id = e.eventId else { return }
        let client = client
        let roomId = roomId
        Task {
            do {
                try await client.call("pin", ["roomId": roomId, "eventId": id, "pinned": on])
                Haptics.success()
                toast(on ? "Pinned" : "Unpinned")
            } catch { Toasts.shared.error(error) }
        }
    }

    func retry(_ e: TEvent) {
        guard let id = item(e) else { return }
        act("retrySend", args(["itemId": id]), quietly: true)
    }

    /// `whole`: the whole chat, threads too (opening it, leaving it).
    func markRead(whole: Bool = false) {
        // Old history being read isn't the chat read.
        guard !pinned, focus == nil else { return }
        act("markRead", args(["fully": whole]), quietly: true)
    }

    func typing(_ on: Bool) {
        guard !on || privacy().typing else { return }
        act("typing", ["roomId": roomId, "typing": on], quietly: true)
    }
}
