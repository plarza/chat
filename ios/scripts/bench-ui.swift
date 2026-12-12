// From ios/, run
// swiftc -O -whole-module-optimization Chat/Matrix/Convert.swift scripts/bench-ui.swift -o build/bench-ui
// /usr/bin/time -l build/bench-ui
import Foundation
func makeItems(_ count: Int) -> [TItem] {
    (0..<count).map { n in
        let date = Date(timeIntervalSince1970: Double(n) * 100)
        let id = String(n)
        if n.isMultiple(of: 80) { return TItem(id: id, kind: .day(date)) }
        if n.isMultiple(of: 111) { return TItem(id: id, kind: .readMarker) }
        let body: TContent
        switch n % 50 {
        case 0..<4: body = .notice("Joined", update: n % 2 == 0)
        case 10: body = .redacted
        case 11: body = .call("Call")
        case 20..<27: body = .notice("Joined")
        default: body = .text(body: "Message \(n)", html: nil, kind: .text)
        }
        return TItem(id: id, kind: .event(TEvent(eventId: id, senderId: "@user-\(n / 4):server.tld", isOwn: false,
            date: date, content: body, edited: false, editable: false, canReply: true, reactions: [], readBy: [],
            sending: false, failed: false, threadCount: n.isMultiple(of: 7) ? 1 : 0, jumbo: false)))
    }
}
@inline(never) func checksum<R>(_ rows: [R], _ sample: (R) -> String) -> Int {
    rows.count + sample(rows[rows.count / 2]).utf8.count
}
func measure(_ rounds: Int, _ body: () -> Int) {
    let start = ContinuousClock.now
    var sum = 0
    for _ in 0..<rounds { sum += body() }
    print("Time", start.duration(to: .now), "checksum", sum)
}

@main enum Benchmark {
    static func main() {
        let items = makeItems(2_000)
        let rows = TimelineRow.make(items, deleted: false, updates: false, excluding: nil)
        // Hidden changes between two notices, hidden deleted message, and a thread root.
        precondition(rows[0].id == "0" && rows[1].index == 1 && rows[2].index == 3)
        precondition(!rows.contains { $0.id == "10" })
        precondition(rows.contains { $0.id == "210" })
        precondition(rows.first { $0.id == "run:20" }?.run == Array(20...26))
        precondition(rows.first { $0.id == "4" }?.tail == false && rows.first { $0.id == "5" }?.grouped == true)
        let thread = TimelineRow.make(items, deleted: true, updates: true, excluding: "5")
        precondition(thread.contains { $0.id == "10" } && !thread.contains { $0.id == "5" })
        print("Input stride", MemoryLayout<TItem>.stride, "row stride", MemoryLayout<TimelineRow>.stride)
        print("Single-row replacements")
        var source = items
        var cursor = 0
        measure(400) {
            var next = source
            let i = 1600 + cursor % 390
            next[i] = items[cursor]
            cursor += 1
            let changed = next != source
            source = next
            return changed ? source.count : 0
        }
        print("Layout")
        measure(400) {
            checksum(TimelineRow.make(items, deleted: false, updates: false, excluding: nil), { $0.id })
        }
    }
}
