import AzaStoreRows
import Foundation
import SwiftUI

/// All of a chat before its live end: the engine's pages of it (sdk/src/store/pages.rs), read from the store in the frame
/// that needs them. Nothing here is loaded, asked for or waited on; what's shown is what's on the device, which is everything.
final class ChatPages {
    /// What's known of a page without reading it.
    struct Page {
        var rows: Int?
        var time: Double?
        var shape: Shape?
        var height: Double?
        var look: String?
        /// Still on its way to this device, in its first minute.
        var coming = false
    }

    /// A page's rows, and the one before it and after it, to know how its first and last stand.
    nonisolated struct Content: Sendable {
        var before: TItem?
        var items: [TItem]
        var after: TItem?
    }

    /// How much room a page takes, whatever the width (`Shape` in pages.rs, which says what each is).
    nonisolated struct Shape: Sendable {
        var messages = 0.0, groups = 0.0, notices = 0.0, days = 0.0, texts = 0.0, quotes = 0.0, reactions = 0.0, pictures = 0.0, tall = 0.0, cards = 0.0
        var lines: [Double] = []
        static let ems: [Double] = [8, 12, 16, 24, 32, 48, 64, 96]

        init?(_ data: Data) {
            guard data.count == 36 else { return nil }
            let n = data.withUnsafeBytes { b in (0..<18).map { Double(UInt16(littleEndian: b.loadUnaligned(fromByteOffset: $0 * 2, as: UInt16.self))) } }
            (messages, groups, notices, days, texts, quotes, reactions, pictures, tall, cards) = (n[0], n[1], n[2], n[3], n[4], n[5], n[6], n[7], n[8] / 64, n[9])
            lines = Array(n[10...])
        }

        /// Lines the text takes where a line holds so many ems: between two that are known, by how much wider they are.
        func lines(_ ems: Double) -> Double {
            let e = Self.ems
            guard ems > e[0] else { return lines[0] * e[0] / max(ems, 1) }
            guard let k = e.firstIndex(where: { $0 >= ems }) else { return lines[7] }
            let t = (1 / ems - 1 / e[k]) / (1 / e[k - 1] - 1 / e[k])
            return lines[k] + (lines[k - 1] - lines[k]) * t
        }
    }

    let room: String
    private let client: EngineClient
    private(set) var order: [Int64] = []
    private(set) var pages: [Int64: Page] = [:]
    /// Those before the first that aren't here yet: the scroller counts them, and nothing can land on them.
    private(set) var coming: Set<Int64> = []
    /// The first page that's live: those before it are here.
    private(set) var live: Int64 = 0
    private var cache: [Int64: Content] = [:]
    private var used: [Int64] = []
    private var watching: Task<Void, Never>?
    private var fetching: Set<Int64> = []
    private var measured: [Int64: (Double, String)] = [:]
    /// Pages changed, came or went.
    var onChange: (([Int64], _ gone: [Int64]) -> Void)?

    init(room: String, client: EngineClient) {
        self.room = room; self.client = client
    }

    /// Reads which pages there are: one read, whatever the chat's length.
    func open(before live: Int64) {
        guard live != self.live || watching == nil else { return }
        self.live = live
        cache = [:]; used = []; order = []; pages = [:]; coming = []
        guard live > 0 else { return }
        for (id, page) in table(nil) { if page.coming { coming.insert(id) } else { order.append(id); pages[id] = page } }
        watch()
    }

    func close() {
        watching?.cancel(); watching = nil
        remember()
    }

    private func table(_ only: [Int64]?) -> [(Int64, Page)] {
        guard let update = client.now({ try $0.pageTable(room: self.room, below: self.live, only: only) })?.update, let rows = update.changes.first?.rows else { return [] }
        return rows.map { r in
            (Int64(r.int(0)), Page(rows: r.isNull(2) ? nil : r.int(2), time: r.isNull(3) ? nil : Double(r.int(3)) / 1000, shape: r.isNull(4) ? nil : Shape(r.data(4)),
                                   height: r.isNull(5) ? nil : r.double(5), look: r.isNull(6) ? nil : r.string(6), coming: r.int(1) == 2))
        }
    }

    private func watch() {
        watching?.cancel()
        let updates = client.updates("pages:\(room)")
        watching = Task { [weak self] in
            for await u in updates {
                guard let self, !Task.isCancelled else { return }
                changed(u.changes.flatMap { $0.rows.map { Int64($0.int(0)) } })
            }
        }
    }

    private func changed(_ ids: [Int64]) {
        if ids.contains(-1) { cache = [:]; used = [] }
        let ids = ids.filter { $0 >= 0 && $0 < live }
        for id in ids { cache[id] = nil; measured[id] = nil }
        // What's beside a page is part of it.
        for id in ids { if let i = place(id) { for k in [i - 1, i + 1] where order.indices.contains(k) { cache[order[k]] = nil } } }
        var here: [Int64] = []
        for (id, page) in table(ids) {
            if page.coming { coming.insert(id); continue }
            coming.remove(id); here.append(id)
            if pages[id] == nil { order.insert(id, at: place(id, or: true)!) }
            pages[id] = page
        }
        onChange?(ids.isEmpty ? order : here, [])
    }

    private func place(_ id: Int64, or insert: Bool = false) -> Int? {
        var lo = 0, hi = order.count
        while lo < hi { let m = (lo + hi) / 2; if order[m] < id { lo = m + 1 } else { hi = m } }
        return insert || (lo < order.count && order[lo] == id) ? lo : nil
    }

    // MARK: Reading

    /// A page's rows, at once.
    func content(_ id: Int64) -> Content {
        used.removeAll { $0 == id }; used.append(id)
        if let c = cache[id] { return c }
        let read = Self.read(client, room, [id])[id] ?? Content(items: [])
        keep(id, read)
        return read
    }

    private func keep(_ id: Int64, _ c: Content) {
        cache[id] = c
        while cache.count > 64, !used.isEmpty { cache[used.removeFirst()] = nil }
    }

    /// Reads pages before they're needed, away from the main thread.
    func ready(_ ids: [Int64]) {
        let want = ids.filter { $0 < live && cache[$0] == nil && !fetching.contains($0) }
        guard !want.isEmpty else { return }
        fetching.formUnion(want)
        let client = client, room = room
        Task {
            let read = await Task.detached(priority: .userInitiated) { Self.read(client, room, want) }.value
            for (id, c) in read where cache[id] == nil { used.append(id); keep(id, c) }
            fetching.subtract(want)
        }
    }

    nonisolated private static func read(_ client: EngineClient, _ room: String, _ ids: [Int64]) -> [Int64: Content] {
        guard let update = client.now({ try $0.pages(room: room, at: ids) })?.update, let about = update.changes.last(where: { $0.view == 100 })?.rows else { return [:] }
        var out: [Int64: Content] = [:]
        for (c, a) in zip(update.changes, about) {
            var items = c.rows.map(TItem.init)
            let after = a.int(2) == 1 ? items.popLast() : nil, before = a.int(1) == 1 && !items.isEmpty ? items.removeFirst() : nil
            out[Int64(a.int(0))] = Content(before: before, items: items, after: after)
        }
        return out
    }

    /// The page a message is in, or a moment.
    func find(_ event: String) -> Int64? { client.now { try $0.findPage(room: self.room, event: event, ts: 0) }.flatMap { $0 }.flatMap { $0 < live ? $0 : nil } }
    func find(_ date: Date) -> Int64? { client.now { try $0.findPage(room: self.room, event: nil, ts: UInt64(max(0, date.timeIntervalSince1970 * 1000))) }.flatMap { $0 }.flatMap { $0 < live ? $0 : nil } }

    /// The last message before what's live.
    var last: TItem? {
        for id in order.reversed().prefix(4) { if let i = content(id).items.last { return i } }
        return nil
    }

    /// When a page begins; that of the nearest known, where it isn't made yet.
    func time(_ id: Int64) -> Date? {
        guard let i = place(id) else { return nil }
        for k in i..<min(i + 64, order.count) { if let t = pages[order[k]]?.time { return Date(timeIntervalSince1970: t) } }
        return nil
    }

    /// Everything on pages near one, for the photo viewer to go through.
    func near(_ id: Int64) -> [TItem] {
        guard let i = place(id) else { return [] }
        return order[max(0, i - 4)..<min(order.count, i + 5)].flatMap { content($0).items }
    }

    /// A page's rows for someone who isn't in a hurry, read away from the main thread.
    func quietly(_ id: Int64) async -> Content? {
        if let c = cache[id] { return c }
        let client = client, room = room
        return await Task.detached(priority: .utility) { Self.read(client, room, [id])[id] }.value
    }

    // MARK: Heights

    /// The next pages, newest first, of which it isn't known how tall they are in a look.
    func unmeasured(_ look: String, below: Int64?, most: Int) -> [Int64] {
        var out: [Int64] = [], i = below.flatMap { place($0, or: true) } ?? order.count
        while i > 0, out.count < most { i -= 1; if let p = pages[order[i]], p.height == nil || p.look != look { out.append(order[i]) } }
        return out
    }

    /// How tall a page turned out in a look, for this opening and the next.
    func measured(_ id: Int64, _ height: Double, look: String) {
        guard id < live, pages[id]?.height != height || pages[id]?.look != look else { return }
        pages[id]?.height = height; pages[id]?.look = look
        measured[id] = (height, look)
        if measured.count >= 32 { remember() }
    }

    private func remember() {
        guard !measured.isEmpty else { return }
        for (look, all) in Dictionary(grouping: measured, by: \.value.1) {
            let ids = all.map(\.key), heights = all.map(\.value.0), room = room
            _ = client.now { $0.measured(room: room, look: look, at: ids, heights: heights) }
        }
        measured = [:]
    }
}
