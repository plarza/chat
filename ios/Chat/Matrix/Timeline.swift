import Foundation
import MatrixRustSDK
import UIKit

/// The SDK's diffs, converted where they arrive.
nonisolated enum ItemOp: Sendable {
    case append([TItem]), clear, pushFront(TItem), pushBack(TItem), popFront, popBack
    case insert(Int, TItem), set(Int, TItem), remove(Int), truncate(Int), reset([TItem])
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
    @ObservationIgnored private let me: String

    init(room: Room, me: String, threadRoot: String? = nil) {
        self.room = room
        roomId = room.id()
        self.me = me
        self.threadRoot = threadRoot
    }

    func open() async {
        guard timeline == nil else { return }
        do {
            let focus: TimelineFocus = threadRoot.map { .thread(rootEventId: $0) } ?? .live(hideThreadedEvents: true)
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
            if threadRoot == nil {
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
                if let members = try? await room.members() {
                    while let chunk = members.nextChunk(chunkSize: 500) {
                        for m in chunk { if let n = m.displayName, !n.isEmpty { names[m.userId] = n } }
                    }
                }
                guard let self else { return }
                self.names = names
                items = items.map(named)
            }
            if items.filter({ $0.event != nil }).count < 20 { await paginate() }
        } catch {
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

    private func apply(_ ops: [ItemOp]) {
        var list = items
        for op in ops {
            switch op {
            case .append(let v): list.append(contentsOf: v)
            case .clear: list.removeAll()
            case .pushFront(let v): list.insert(v, at: 0)
            case .pushBack(let v): list.append(v)
            case .popFront: if !list.isEmpty { list.removeFirst() }
            case .popBack: if !list.isEmpty { list.removeLast() }
            case .insert(let i, let v): list.insert(v, at: min(i, list.count))
            case .set(let i, let v): if i < list.count { list[i] = v }
            case .remove(let i): if i < list.count { list.remove(at: i) }
            case .truncate(let n): if n < list.count { list.removeSubrange(n...) }
            case .reset(let v): list = v
            }
        }
        items = names.isEmpty ? list : list.map(named)
        ready = true
        // Replies only know what they quote once asked.
        for item in list {
            guard let e = item.event, let id = e.eventId, let q = e.replyTo, !q.ready, asked.insert(id).inserted else { continue }
            Task { try? await timeline?.fetchDetailsForEvent(eventId: id) }
        }
    }

    /// Members' display names by user ID.
    @ObservationIgnored private var names: [String: String] = [:]

    /// Quotes and thread summaries made before their sender's profile arrived carry the user ID as
    /// the name: the member's display name instead.
    private func named(_ item: TItem) -> TItem {
        guard var e = item.event else { return item }
        var changed = false
        if let id = e.replyTo?.senderName, let name = names[id] {
            e.replyTo?.senderName = name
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
        guard let timeline, !paginating, !atStart else { return }
        paginating = true
        defer { paginating = false }
        if let hit = try? await timeline.paginateBackwards(numEvents: 40) { atStart = hit }
    }

    private func ref(_ e: TEvent) -> EventOrTransactionId? {
        if let id = e.eventId { return .eventId(eventId: id) }
        if let id = e.txnId { return .transactionId(transactionId: id) }
        return nil
    }

    func send(_ text: String, replyTo: TEvent? = nil) {
        let body = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !body.isEmpty, let timeline else { return }
        let content = messageEventContentFromMarkdown(md: body)
        Task {
            if let id = replyTo?.eventId { _ = try? await timeline.sendReply(msg: content, eventId: id) }
            else { _ = try? await timeline.send(msg: content) }
        }
    }

    func edit(_ e: TEvent, to text: String) {
        guard let timeline, let ref = ref(e) else { return }
        let content = messageEventContentFromMarkdown(md: text)
        Task { try? await timeline.edit(eventOrTransactionId: ref, newContent: .roomMessage(content: content)) }
    }

    func react(_ e: TEvent, _ key: String) {
        guard let timeline, let ref = ref(e) else { return }
        Task { _ = try? await timeline.toggleReaction(itemId: ref, key: key) }
    }

    func delete(_ e: TEvent) {
        guard let timeline, let ref = ref(e) else { return }
        Task { try? await timeline.redactEvent(eventOrTransactionId: ref, reason: nil) }
    }

    func retry(_ e: TEvent) {
        guard let timeline, let ref = ref(e) else { return }
        Task { _ = try? await timeline.retrySend(itemId: ref, target: .event) }
    }

    func markRead() {
        guard let timeline else { return }
        Task { try? await timeline.markAsRead(receiptType: .read) }
    }

    func typing(_ on: Bool) {
        let room = room
        Task { try? await room.typingNotice(isTyping: on) }
    }

    func sendImage(_ data: Data, size: CGSize, mimetype: String, filename: String) {
        guard let timeline else { return }
        let params = UploadParameters(source: .data(bytes: data, filename: filename), caption: nil, formattedCaption: nil,
                                      mentions: nil, inReplyTo: nil, extraContentJson: nil)
        let info = ImageInfo(height: UInt64(size.height), width: UInt64(size.width), mimetype: mimetype, size: UInt64(data.count),
                             thumbnailInfo: nil, thumbnailSource: nil, blurhash: nil, isAnimated: nil)
        _ = try? timeline.sendImage(params: params, thumbnailSource: nil, imageInfo: info)
    }
}
