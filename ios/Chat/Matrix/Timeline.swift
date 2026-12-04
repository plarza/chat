import SwiftUI
import Foundation
import MatrixRustSDK
import UIKit

/// The SDK's diffs, converted where they arrive.
nonisolated enum ItemOp: Sendable {
    case append([TItem]), clear, pushFront(TItem), pushBack(TItem), popFront, popBack
    case insert(Int, TItem), set(Int, TItem), remove(Int), truncate(Int), reset([TItem])
}

nonisolated extension Array where Element == TItem {
    mutating func apply(_ ops: [ItemOp]) {
        for op in ops {
            switch op {
            case .append(let v): append(contentsOf: v)
            case .clear: removeAll()
            case .pushFront(let v): insert(v, at: 0)
            case .pushBack(let v): append(v)
            case .popFront: if !isEmpty { removeFirst() }
            case .popBack: if !isEmpty { removeLast() }
            case .insert(let i, let v): insert(v, at: Swift.min(i, count))
            case .set(let i, let v): if i < count { self[i] = v }
            case .remove(let i): if i < count { remove(at: i) }
            case .truncate(let n): if n < count { removeSubrange(n...) }
            case .reset(let v): self = v
            }
        }
    }
}

nonisolated final class TimelineDiffs: TimelineListener, @unchecked Sendable {
    let out = Forward<[ItemOp]>()
    let me: String
    init(me: String) { self.me = me }

    func onUpdate(diff: [TimelineDiff]) {
        out.send(diff.map { d in
            switch d {
            case .append(let v): .append(v.map { Convert.item($0, me: me) })
            case .clear: .clear
            case .pushFront(let v): .pushFront(Convert.item(v, me: me))
            case .pushBack(let v): .pushBack(Convert.item(v, me: me))
            case .popFront: .popFront
            case .popBack: .popBack
            case .insert(let i, let v): .insert(Int(i), Convert.item(v, me: me))
            case .set(let i, let v): .set(Int(i), Convert.item(v, me: me))
            case .remove(let i): .remove(Int(i))
            case .truncate(let n): .truncate(Int(n))
            case .reset(let v): .reset(v.map { Convert.item($0, me: me) })
            }
        })
    }
}

nonisolated final class PaginationListener: PaginationStatusListener, @unchecked Sendable {
    let out = Forward<PaginationStatus>()
    func onUpdate(status: PaginationStatus) { out.send(status) }
}

nonisolated final class TypingListener: TypingNotificationsListener, @unchecked Sendable {
    let out = Forward<[String]>()
    func call(typingUserIds: [String]) { out.send(typingUserIds) }
}

/// One room's messages (or one thread's), live.
@Observable
final class TimelineModel {
    let roomId: String
    let threadRoot: String?
    private(set) var items: [TItem] = []
    private(set) var ready = false
    private(set) var paginating = false
    private(set) var atStart = false
    private(set) var typing: [String] = []

    @ObservationIgnored private var timeline: Timeline?
    @ObservationIgnored private let room: Room
    @ObservationIgnored private var handles: [TaskHandle] = []
    @ObservationIgnored private var tasks: [Task<Void, Never>] = []
    @ObservationIgnored private var listeners: [AnyObject] = []
    @ObservationIgnored private var asked = Set<String>()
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

    init(room: Room, me: String, threadRoot: String? = nil, pinned: Bool = false, focus: String? = nil) {
        self.room = room
        roomId = room.id()
        self.me = me
        self.threadRoot = threadRoot
        self.pinned = pinned
        self.focus = focus
        atEnd = focus == nil
    }

    func open() async {
        guard timeline == nil else { return }
        do {
            // Around a message: as many on each side as the web app loads.
            let focus: TimelineFocus = pinned ? .pinnedEvents
                : self.focus.map { .event(eventId: $0, numContextEvents: 30, threadMode: .automatic(hideThreadedEvents: true)) }
                ?? threadRoot.map { .thread(rootEventId: $0) } ?? .live(hideThreadedEvents: true)
            let timeline = try await room.timelineWithConfiguration(configuration: TimelineConfiguration(
                focus: focus, filter: .all, internalIdPrefix: nil, dateDividerMode: .daily,
                trackReadReceipts: .allEvents, reportUtds: false))
            self.timeline = timeline
            let diffs = TimelineDiffs(me: me)
            listeners.append(diffs)
            tasks.append(Task { [weak self] in
                for await ops in diffs.out.stream { self?.apply(ops) }
            })
            handles.append(await timeline.addListener(listener: diffs))
            let pagination = PaginationListener()
            listeners.append(pagination)
            if let h = try? await timeline.subscribeToBackPaginationStatus(listener: pagination) { handles.append(h) }
            tasks.append(Task { [weak self] in
                for await s in pagination.out.stream {
                    switch s {
                    case .idle(let hit): self?.paginating = false; self?.atStart = hit
                    case .paginating: self?.paginating = true
                    }
                }
            })
            if threadRoot == nil, !pinned, self.focus == nil {
                let typing = TypingListener()
                listeners.append(typing)
                handles.append(room.subscribeToTypingNotifications(listener: typing))
                tasks.append(Task { [weak self] in
                    for await ids in typing.out.stream { self?.typing = ids.filter { $0 != self?.me } }
                })
            }
            ready = true
            // Names and avatars for senders come with the member list.
            Task { [weak self, room] in
                await timeline.fetchMembers()
                var names: [String: String] = [:]
                var avatars: [String: String] = [:]
                if let members = try? await room.members() {
                    while let chunk = members.nextChunk(chunkSize: 500) {
                        for m in chunk {
                            if let n = m.displayName, !n.isEmpty { names[m.userId] = n }
                            if let a = m.avatarUrl { avatars[m.userId] = a }
                        }
                    }
                }
                guard let self else { return }
                self.names = names
                self.avatars = avatars
                items = items.map(named)
                if threadRoot == nil, !pinned { await loadThreads() }
            }
            if !pinned, self.focus == nil, items.filter({ $0.event != nil }).count < 20 { await paginate() }
        } catch {
            failed = focus != nil
            ready = true
        }
    }

    func close() {
        for h in handles { h.cancel() }
        for t in tasks { t.cancel() }
        handles = []
        tasks = []
        listeners = []
        timeline = nil
    }

    /// The same messages, some with different reactions.
    private static func onlyReactions(_ a: [TItem], _ b: [TItem]) -> Bool {
        guard a.count == b.count else { return false }
        var changed = false
        for (x, y) in zip(a, b) where x != y {
            guard x.id == y.id, let e = x.event, var f = y.event, e.reactions != f.reactions else { return false }
            f.reactions = e.reactions
            guard e == f else { return false }
            changed = true
        }
        return changed
    }

    private func apply(_ ops: [ItemOp]) {
        var list = items
        list.apply(ops)
        let next = names.isEmpty && avatars.isEmpty && threads.isEmpty ? list : list.map(named)
        // A reaction makes its message taller: the conversation makes room in one movement with the
        // chip, rather than jumping and then showing it.
        if ready, Self.onlyReactions(items, next), !UIAccessibility.isReduceMotionEnabled {
            withAnimation(.spring(duration: 0.34, bounce: 0.2)) { items = next }
        } else {
            items = next
        }
        ready = true
        // Replies only know what they quote once asked.
        for item in list {
            guard let e = item.event, let id = e.eventId, let q = e.replyTo, !q.ready, asked.insert(id).inserted else { continue }
            Task { try? await timeline?.fetchDetailsForEvent(eventId: id) }
        }
    }

    /// Members' display names by user ID.
    @ObservationIgnored private var names: [String: String] = [:]
    /// Members' pictures by user ID.
    @ObservationIgnored private var avatars: [String: String] = [:]
    /// Thread roots' reply counts and latest replies, from the server: a timeline restored from
    /// the cache can come without the summaries.
    @ObservationIgnored private var threads: [String: (count: Int, latest: String?)] = [:]

    private func loadThreads() async {
        let path = "/_matrix/client/v1/rooms/\(API.path(roomId))/threads?limit=50"
        guard let r = try? await API.call(Media.shared.client, "GET", path) as? [String: Any], let chunk = r["chunk"] as? [[String: Any]] else { return }
        var out: [String: (Int, String?)] = [:]
        for e in chunk {
            guard let id = e["event_id"] as? String,
                  let t = ((e["unsigned"] as? [String: Any])?["m.relations"] as? [String: Any])?["m.thread"] as? [String: Any] else { continue }
            let latest = t["latest_event"] as? [String: Any]
            let sender = latest?["sender"] as? String
            let body = (latest?["content"] as? [String: Any])?["body"] as? String
            out[id] = ((t["count"] as? Int) ?? 0, body.map { "\(sender.flatMap { names[$0] } ?? sender ?? ""): \($0)" })
        }
        threads = out
        if !out.isEmpty { items = items.map(named) }
    }

    /// Quotes and thread summaries made before their sender's profile arrived carry the user ID as
    /// the name: the member's display name instead.
    private func named(_ item: TItem) -> TItem {
        guard var e = item.event else { return item }
        var changed = false
        if e.threadCount == 0, let id = e.eventId, let t = threads[id], t.count > 0 {
            e.threadCount = t.count
            e.threadLatest = t.latest
            changed = true
        }
        if let id = e.replyTo?.senderName, let name = names[id] {
            e.replyTo?.senderName = name
            changed = true
        }
        // Who has read it, by name and picture.
        for i in e.readBy.indices {
            let id = e.readBy[i].userId
            guard e.readBy[i].name != names[id] || e.readBy[i].avatar != avatars[id] else { continue }
            e.readBy[i].name = names[id]
            e.readBy[i].avatar = avatars[id]
            changed = true
        }
        if let t = e.threadLatest, let sep = t.range(of: ": "), let name = names[String(t[..<sep.lowerBound])] {
            e.threadLatest = name + t[sep.lowerBound...]
            changed = true
        }
        return changed ? TItem(id: item.id, kind: .event(e)) : item
    }

    // MARK: Actions

    func paginate() async {
        guard let timeline, !pinned, !paginating, !atStart else { return }
        paginating = true
        defer { paginating = false }
        if let hit = try? await timeline.paginateBackwards(numEvents: 40) { atStart = hit }
    }

    /// Newer messages, in a window around one, until the latest.
    func paginateForwards() async {
        guard let timeline, focus != nil, !atEnd, !paginatingForwards else { return }
        paginatingForwards = true
        defer { paginatingForwards = false }
        if let end = try? await timeline.paginateForwards(numEvents: 40) { atEnd = end }
    }
    @ObservationIgnored private var paginatingForwards = false

    private func ref(_ e: TEvent) -> EventOrTransactionId? {
        if let id = e.eventId { return .eventId(eventId: id) }
        if let id = e.txnId { return .transactionId(transactionId: id) }
        return nil
    }

    /// One message: the first photo or file carries the text (and the reply), any others follow it.
    /// Anything that can't be put on its way out is handed back.
    /// Whether a chat is bridged (WhatsApp, Discord and the like): a bridge says so in the room's state.
    private static var bridgedRooms: [String: Bool] = [:]
    static func bridged(_ roomId: String) async -> Bool {
        if let known = bridgedRooms[roomId] { return known }
        let state = (try? await API.call(Media.shared.client, "GET", "/_matrix/client/v3/rooms/\(API.path(roomId))/state")) as? [[String: Any]]
        let bridged = state?.contains { ["m.bridge", "uk.half-shot.bridge"].contains($0["type"] as? String ?? "") } ?? false
        if state != nil { bridgedRooms[roomId] = bridged }
        return bridged
    }

    func send(_ text: String, emotes: [String: String] = [:], attachments: [Attachment] = [], replyTo: TEvent? = nil, failed: @escaping @MainActor (String, [Attachment]) -> Void) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let timeline, !body.isEmpty || !attachments.isEmpty else { return }
        Task {
            var body = body
            var left = attachments
            do {
                if attachments.isEmpty {
                    let content = Self.content(body, emotes)
                    if let id = replyTo?.eventId { _ = try await timeline.sendReply(msg: content, eventId: id) }
                    else { _ = try await timeline.send(msg: content) }
                }
                let bridged = attachments.contains { $0.original != nil || $0.kind == .video } ? await Self.bridged(room.id()) : false
                for (i, picked) in attachments.enumerated() {
                    let a = await picked.ready(bridged: bridged).readyVideo(bridged: bridged)
                    // Each is queued before the next, so they arrive in order.
                    try await Self.queue(a, caption: body.isEmpty ? nil : body, formatted: Self.formatted(body, emotes), replyTo: i == 0 ? replyTo?.eventId : nil, on: timeline).join()
                    body = ""
                    left.removeFirst()
                }
            } catch {
                Toasts.shared.error(error)
                failed(body, left)
            }
        }
    }

    private static func queue(_ a: Attachment, caption: String?, formatted: FormattedBody?, replyTo: String?, on timeline: Timeline) throws -> SendAttachmentJoinHandle {
        // Without HTML of its own (custom emoji), the SDK makes the caption's from its Markdown.
        let params = UploadParameters(source: .data(bytes: a.data, filename: a.filename), caption: caption, formattedCaption: formatted,
                                      mentions: nil, inReplyTo: replyTo, extraContentJson: nil)
        let size = UInt64(a.data.count), width = a.size.map { UInt64($0.width) }, height = a.size.map { UInt64($0.height) }
        switch a.kind {
        case .image:
            return try timeline.sendImage(params: params, thumbnailSource: nil, imageInfo: ImageInfo(
                height: height, width: width, mimetype: a.mimetype, size: size, thumbnailInfo: nil, thumbnailSource: nil, blurhash: nil,
                isAnimated: a.mimetype == "image/gif" ? true : nil))
        case .video:
            let thumb = a.thumb.map { UploadSource.data(bytes: $0.data, filename: "thumbnail.jpg") }
            let info = a.thumb.map { ThumbnailInfo(height: UInt64($0.size.height), width: UInt64($0.size.width), mimetype: "image/jpeg", size: UInt64($0.data.count)) }
            return try timeline.sendVideo(params: params, thumbnailSource: thumb, videoInfo: VideoInfo(
                duration: a.duration, height: height, width: width, mimetype: a.mimetype, size: size, thumbnailInfo: info, thumbnailSource: nil, blurhash: nil))
        case .audio:
            return try timeline.sendAudio(params: params, audioInfo: AudioInfo(duration: a.duration, size: size, mimetype: a.mimetype))
        case .file:
            return try timeline.sendFile(params: params, fileInfo: FileInfo(mimetype: a.mimetype, size: size, thumbnailInfo: nil, thumbnailSource: nil))
        }
    }

    func edit(_ e: TEvent, to text: String, emotes: [String: String] = [:]) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let timeline, let ref = ref(e), !body.isEmpty else { return }
        let content: EditedContent = e.content.caption != nil
            ? createCaptionEdit(caption: body, formattedCaption: Self.formatted(body, emotes), mentions: nil)
            : .roomMessage(content: Self.content(body, emotes))
        Task { do { try await timeline.edit(eventOrTransactionId: ref, newContent: content) } catch { Toasts.shared.error(error) } }
    }

    private static func formatted(_ body: String, _ emotes: [String: String]) -> FormattedBody? {
        EmoteHTML.make(body, emotes).map { FormattedBody(format: .html, body: $0) }
    }

    private static func content(_ body: String, _ emotes: [String: String]) -> RoomMessageEventContentWithoutRelation {
        EmoteHTML.make(body, emotes).map { messageEventContentFromHtml(body: body, htmlBody: $0) } ?? messageEventContentFromMarkdown(md: body)
    }

    func sendSticker(_ s: Emotes.Emote) {
        guard let timeline else { return }
        let info = ImageInfo(height: s.height, width: s.width, mimetype: s.mimetype, size: s.size, thumbnailInfo: nil, thumbnailSource: nil, blurhash: nil, isAnimated: nil)
        Task { do { _ = try await timeline.sendSticker(body: s.body ?? s.shortcode, url: s.url, info: info) } catch { Toasts.shared.error(error) } }
    }

    func react(_ e: TEvent, _ key: String) {
        guard let timeline, let ref = ref(e) else { return }
        Task { _ = try? await timeline.toggleReaction(itemId: ref, key: key) }
    }

    func delete(_ e: TEvent) {
        guard let timeline, let ref = ref(e) else { return }
        Task { try? await timeline.redactEvent(eventOrTransactionId: ref, reason: nil) }
    }

    func pin(_ e: TEvent, _ on: Bool) {
        guard let timeline, let id = e.eventId else { return }
        Task {
            do {
                _ = on ? try await timeline.pinEvent(eventId: id) : try await timeline.unpinEvent(eventId: id)
                Haptics.success()
                toast(on ? "Pinned" : "Unpinned")
            } catch { Toasts.shared.error(error) }
        }
    }

    func retry(_ e: TEvent) {
        guard let timeline, let ref = ref(e) else { return }
        Task { _ = try? await timeline.retrySend(itemId: ref, target: .event) }
    }

    /// `whole`: the whole chat, threads too (opening it, leaving it). The conversation hides thread
    /// replies, so its own receipt is for the main thread only, and a server counts the replies in
    /// threads as unread after it: a chat with new replies in a thread stayed unread once you'd
    /// opened it and gone back. The room's receipt is unthreaded, on its newest event.
    func markRead(whole: Bool = false) {
        // Old history being read isn't the chat read.
        guard let timeline, !pinned, focus == nil else { return }
        let type: ReceiptType = privacy().receipts ? .read : .readPrivate
        let room = room
        let wholeRoom = whole && threadRoot == nil
        Task {
            // Both, for the whole chat: the conversation's own receipt is the one the SDK counts
            // this phone's unread from (it can't place the room's when that's on a thread reply),
            // and the room's is the one the server counts from.
            _ = try? await timeline.markAsRead(receiptType: type)
            if wholeRoom { try? await room.markAsRead(receiptType: type) }
        }
    }

    func typing(_ on: Bool) {
        guard !on || privacy().typing else { return }
        let room = room
        Task { try? await room.typingNotice(isTyping: on) }
    }
}
