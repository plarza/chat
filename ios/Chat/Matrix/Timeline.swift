import SwiftUI
import Foundation
import UIKit

nonisolated extension ConversationFrame {
    static func frames(_ client: EngineClient, topic: String) -> AsyncStream<ConversationFrame> {
        let incoming = client.watch(topic)
        let (stream, output) = AsyncStream<ConversationFrame>.makeStream(bufferingPolicy: .bufferingNewest(1))
        let reader = Task.detached(priority: .userInitiated) {
            defer { output.finish() }
            let decoder = JSONDecoder()
            var frame = ConversationFrame()
            var repairing = false
            for await update in incoming {
                if Task.isCancelled { break }
                let decoded = try? decoder.decode(Wire.TimelineEvent.self, from: update.data)
                let result = decoded.map { frame.consume($0) } ?? .repair
                switch result {
                case .ignore: continue
                case .display:
                    if frame.initial { repairing = false }
                    if case .terminated = output.yield(frame) { return }
                case .repair:
                    guard !repairing else { continue }
                    repairing = true
                    do { try await client.call("timelineSnapshot", ["topic": topic]) }
                    catch { repairing = false }
                }
            }
        }
        output.onTermination = { _ in reader.cancel() }
        return stream
    }
}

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
    @ObservationIgnored private var layout: (deleted: Bool, updates: Bool, root: String?, reveal: String?, rows: [TimelineRow])?

    func rows(deleted: Bool, updates: Bool, excluding root: String?, reveal: String? = nil) -> [TimelineRow] {
        let items = self.items
        if let layout, layout.deleted == deleted, layout.updates == updates, layout.root == root, layout.reveal == reveal {
            return layout.rows
        }
        let rows = TimelineRow.make(items, deleted: deleted, updates: updates, excluding: root, reveal: reveal)
        layout = (deleted, updates, root, reveal, rows)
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

    @ObservationIgnored private var visit = 0
    @ObservationIgnored private var version: UInt64?
    @ObservationIgnored private var opening: CheckedContinuation<Void, Never>?
    @ObservationIgnored private var receiptProfiles: [String: Wire.Member] = [:]
    @ObservationIgnored private var loadingProfiles = false
    @ObservationIgnored private var local: [TItem] = []

    // Search and notification jumps resume on the frame containing their
    // target. A complete room snapshot can also tell us to fetch context.
    @ObservationIgnored private var arrivals: [UUID: AsyncStream<Void>.Continuation] = [:]

    func itemForJump(_ event: String, thread: Bool) async -> TItem? {
        func find() -> TItem? { items.first { $0.event?.eventId == event } }
        if let row = find() { return row }
        guard !Task.isCancelled, !ready || thread else { return nil }
        let id = UUID()
        let changes = AsyncStream<Void>.makeStream(bufferingPolicy: .bufferingNewest(1))
        arrivals[id] = changes.continuation
        let timeout = Task {
            do { try await Task.sleep(for: .seconds(2)) } catch { return }
            changes.continuation.finish()
        }
        defer {
            timeout.cancel()
            arrivals[id] = nil
            changes.continuation.finish()
        }
        for await _ in changes.stream {
            guard !Task.isCancelled else { return nil }
            if let row = find() { return row }
            if ready && !thread { break }
        }
        return nil
    }

    func open() async {
        guard tasks.isEmpty else { return }
        visit += 1
        let token = visit
        let stream = ConversationFrame.frames(client, topic: topic)
        tasks.append(Task { [weak self] in
            for await frame in stream {
                guard let self, !Task.isCancelled, visit == token else { break }
                show(frame)
            }
        })
        if view == nil {
            let updates = client.decoded(client.watch("typing:\(roomId)"), as: [String].self)
            tasks.append(Task { [weak self] in
                for await users in updates {
                    guard let self, visit == token, !Task.isCancelled else { break }
                    let incoming = users.filter { $0 != me }
                    if typing != incoming { typing = incoming }
                }
            })
        }
        guard focus != nil && !ready else { return }
        let timeout = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(8)) } catch { return }
            guard let self, visit == token, !ready else { return }
            failed = true
            finishOpening()
        }
        defer { timeout.cancel() }
        await withTaskCancellationHandler {
            await withCheckedContinuation { c in
                if Task.isCancelled || ready || visit != token { c.resume() }
                else { opening = c }
            }
        } onCancel: {
            Task { @MainActor [weak self] in
                if self?.visit == token { self?.finishOpening() }
            }
        }
    }

    private func finishOpening() {
        let pending = opening
        opening = nil
        pending?.resume()
    }

    func close() {
        visit += 1
        fetching.removeAll()
        for task in tasks { task.cancel() }
        tasks.removeAll()
        for waiter in arrivals.values { waiter.finish() }
        arrivals.removeAll()
        loadingProfiles = false
        version = nil
        finishOpening()
    }

    /// Keep a bounded, paintable tail. Reopening it starts a new subscription
    /// before it can send receipts or request pages.
    func park() {
        guard !tasks.isEmpty || items.count > 24 else { return }
        close()
        receiptProfiles = [:]
        if items.count > 24 { items = Array(items.suffix(24)) }
        typing = []
        paginating = false
        atStart = false
        ready = false
        displayed = nil
        layout = nil
    }

    private func identifyReaders() {
        guard !loadingProfiles, receiptProfiles.isEmpty, items.contains(where: { $0.event?.readBy.isEmpty == false }) else { return }
        loadingProfiles = true
        let token = visit, client = client, room = roomId
        tasks.append(Task { [weak self] in
            let result = try? await client.call("members", room, as: [Wire.Member].self)
            guard let self, !Task.isCancelled, visit == token else { return }
            guard let result else { loadingProfiles = false; return }
            receiptProfiles = Dictionary(result.map { ($0.userId, $0) }, uniquingKeysWith: { _, last in last })
            let enriched = items.map(named)
            if enriched != items {
                let saved = layout
                items = enriched
                layout = saved
            }
        })
    }

    private func named(_ item: TItem) -> TItem {
        guard !receiptProfiles.isEmpty, var row = item.event, !row.readBy.isEmpty else { return item }
        var needsUpdate = false
        for i in row.readBy.indices {
            guard let profile = receiptProfiles[row.readBy[i].userId] else { continue }
            let name = profile.displayName.flatMap { $0.isEmpty ? nil : $0 }
            if row.readBy[i].name != name || row.readBy[i].avatar != profile.avatarUrl {
                row.readBy[i].name = name
                row.readBy[i].avatar = profile.avatarUrl
                needsUpdate = true
            }
        }
        return needsUpdate ? TItem(id: item.id, kind: .event(row)) : item
    }

    private func show(_ frame: ConversationFrame) {
        let busy = frame.pagination == "loading", start = frame.pagination == "start"
        if busy != paginating { paginating = busy }
        if start != atStart { atStart = start }
        guard frame.revision != version else { return }
        version = frame.revision
        if !local.isEmpty {
            let confirmed = Set(frame.items.compactMap { $0.event?.txnId })
            local.removeAll { row in
                if let id = row.event?.txnId, confirmed.contains(id) { return true }
                return frame.items.contains { $0.id == row.id }
            }
        }
        if let (base, index) = frame.replacement, base == displayed, local.isEmpty,
           items.count == frame.items.count, items.indices.contains(index) {
            let old = items[index], row = named(frame.items[index])
            if old != row {
                let saved = old.id == row.id && old.eventId == row.eventId && old.layout == row.layout ? layout : nil
                if Self.reactionChange(old, row) && !UIAccessibility.isReduceMotionEnabled {
                    withAnimation(.spring(duration: 0.34, bounce: 0.2)) { items[index] = row }
                } else { items[index] = row }
                layout = saved
            }
        } else {
            var rows = receiptProfiles.isEmpty ? frame.items : frame.items.map(named)
            rows.append(contentsOf: local)
            if ready && Self.onlyReactions(items, rows) && !UIAccessibility.isReduceMotionEnabled {
                withAnimation(.spring(duration: 0.34, bounce: 0.2)) { items = rows }
            } else if items != rows { items = rows }
        }
        displayed = version
        if failed { failed = false }
        if !ready { ready = true }
        finishOpening()
        for waiter in arrivals.values { waiter.yield() }
        identifyReaders()
    }

    @ObservationIgnored private var displayed: UInt64?

    private func preview(_ body: String, id: String) {
        let event = TEvent(txnId: id, senderId: me, isOwn: true, date: Date(), content: .text(body: body, html: nil, kind: .text),
                           edited: false, editable: false, canReply: false, reactions: [], readBy: [],
                           sending: true, failed: false, threadCount: 0, jumbo: false)
        let row = TItem(id: "txn:" + id, kind: .event(event))
        local.append(row)
        items.append(row)
    }

    private func discardPreview(_ id: String) {
        let name = "txn:" + id
        guard local.contains(where: { $0.id == name }) else { return }
        local.removeAll { $0.id == name }
        items.removeAll { $0.id == name }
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

    // One request per direction, even while the engine is reporting a
    // pagination status from another frame. Only the owning visit can commit.
    private(set) var olderRevision = 0
    private(set) var newerRevision = 0
    @ObservationIgnored private var fetching: Set<Bool> = []

    func page(forward: Bool) async {
        guard !Task.isCancelled, ready, !pinned, forward ? !atEnd : !atStart,
              fetching.insert(forward).inserted else { return }
        let token = visit
        defer {
            if token == visit {
                fetching.remove(forward)
                if forward { newerRevision += 1 } else { olderRevision += 1; paginating = false }
            }
        }
        if !forward { paginating = true }
        var args: [String: Any] = ["roomId": roomId, "count": 48]
        if let view { args["threadRoot"] = view }
        do {
            let result = try await client.call(forward ? "paginateForward" : "paginate", args)
            guard token == visit else { return }
            if (result as? Bool) == true {
                if forward { atEnd = true } else { atStart = true }
            } else {
                // Allow the published frame to update edge visibility before
                // rechecking. A fully filtered page still advances revision.
                try? await Task.sleep(for: .milliseconds(50))
            }
        } catch {
            try? await Task.sleep(for: .seconds(2))
        }
    }

    /// Whether a chat is bridged (WhatsApp, Discord and the like): a bridge says so in the room's state.
    private func bridged() async -> Bool {
        (try? await client.call("isBridged", roomId) as? Bool) ?? false
    }

    @ObservationIgnored weak var session: Session?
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

    private func checkSize(_ count: Int, filename: String) throws {
        guard let uploadLimit, count > uploadLimit else { return }
        let limit = ByteCountFormatter.string(fromByteCount: Int64(uploadLimit), countStyle: .binary)
        throw ChatError("\(filename) exceeds the server’s \(limit) upload limit.")
    }

    /// One message: the first photo or file carries the text (and the reply), any others follow it.
    /// Anything that can't be put on its way out is handed back.
    func send(_ text: String, emotes: [String: String] = [:], attachments: [Attachment] = [], replyTo: TEvent? = nil, failed: @escaping @MainActor (String, [Attachment]) -> Void) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !body.isEmpty || !attachments.isEmpty else { return }
        let client = client
        let base = args([:])
        let transaction = UUID().uuidString
        if attachments.isEmpty { preview(body, id: transaction) }
        // Photos and videos take a moment to make ready: the app finishes them in the background.
        let outgoing = session?.outgoing
        outgoing?.begin()
        // Keep later messages behind a video being prepared for the same timeline.
        let previous = sending
        sending = Task {
            defer { outgoing?.end() }
            await previous?.value
            var body = body
            var left = attachments
            do {
                if attachments.isEmpty {
                    var a = base
                    a["transactionId"] = transaction
                    a["body"] = body
                    a["emotes"] = emotes
                    a["mentions"] = NSNull()
                    if let id = replyTo?.eventId { a["replyTo"] = id }
                    try await client.call("send", a)
                }
                if !attachments.isEmpty { await loadUploadLimit() }
                let bridged = attachments.contains { $0.original != nil || $0.kind == .video } ? await self.bridged() : false
                for (i, picked) in attachments.enumerated() {
                    let a = await picked.ready(bridged: bridged, uploadLimit: uploadLimit)
                    try checkSize(a.data.count, filename: a.filename)
                    var args = base
                    args["localId"] = a.id.uuidString
                    args["filename"] = a.filename
                    args["mimetype"] = a.mimetype
                    args["kind"] = switch a.kind { case .image: "image"; case .video: "video"; case .audio: "audio"; case .file: "file" }
                    if let s = a.size, let w = Int(exactly: s.width.rounded()), let h = Int(exactly: s.height.rounded()), w > 0, h > 0 {
                        args["width"] = w
                        args["height"] = h
                    }
                    if let d = a.duration, let ms = Int(exactly: (d * 1000).rounded()), ms >= 0 { args["durationMs"] = ms }
                    if let t = a.thumb { args["thumbnail"] = ["mimetype": "image/jpeg", "width": Int(t.size.width), "height": Int(t.size.height)] }
                    if !body.isEmpty { args["caption"] = body; args["emotes"] = emotes; args["mentions"] = NSNull() }
                    if i == 0, let id = replyTo?.eventId { args["replyTo"] = id }
                    // Each is queued before the next, so they arrive in order.
                    try await client.sendAttachment(args, data: a.data, thumbnail: a.thumb?.data)
                    body = ""
                    left.removeFirst()
                }
            } catch {
                discardPreview(transaction)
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

    enum Pick {
        case sticker(Emotes.Emote)
        case gif(Gifs.Gif)
    }

    func sendPick(_ pick: Pick, replyTo: TEvent? = nil, failed: @escaping @MainActor () -> Void) {
        let client = client
        let base = args([:])
        let outgoing = session?.outgoing
        outgoing?.begin()
        let previous = sending
        sending = Task {
            defer { outgoing?.end() }
            await previous?.value
            do {
                var a = base
                if let id = replyTo?.eventId { a["replyTo"] = id }
                switch pick {
                case .sticker(let s):
                    var info: [String: Any] = [:]
                    if let w = s.width { info["w"] = w }
                    if let h = s.height { info["h"] = h }
                    if let m = s.mimetype { info["mimetype"] = m }
                    if let size = s.size { info["size"] = size }
                    a["url"] = s.url
                    a["body"] = s.body ?? s.shortcode
                    a["info"] = info
                    try await client.call("sendSticker", a)
                case .gif(let g):
                    let data = try await Gifs.data(g.webp)
                    await loadUploadLimit()
                    try checkSize(data.count, filename: g.filename)
                    a["localId"] = UUID().uuidString
                    a["filename"] = g.filename
                    a["mimetype"] = "image/webp"
                    a["kind"] = "image"
                    a["width"] = g.width
                    a["height"] = g.height
                    a["animated"] = true
                    try await client.sendAttachment(a, data: data, thumbnail: nil)
                }
            } catch {
                Toasts.shared.error(error)
                failed()
            }
        }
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
        guard ready, !pinned, focus == nil else { return }
        act("markRead", args(["fully": whole]), quietly: true)
    }

    func typing(_ on: Bool) {
        guard !on || privacy().typing else { return }
        act("typing", ["roomId": roomId, "typing": on], quietly: true)
    }
}
