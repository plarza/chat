import AzaStoreRows
import Foundation

// How long Swift takes to have a chat's rows, from what the engine hands over. `data` is made by
// both engines' `payloads` test (README).
let data = URL(fileURLWithPath: CommandLine.arguments[1])

func read(_ name: String) -> Data { try! Data(contentsOf: data.appending(path: name)) }

func update(_ d: NSData) -> Update { Update(base: d.bytes, count: d.length, owner: d) }

func measure(_ name: String, _ runs: Int, _ work: () -> Int) {
    var times: [Double] = []
    var n = 0
    for _ in 0..<runs {
        let t = ContinuousClock.now
        n = work()
        times.append(Double((ContinuousClock.now - t).components.attoseconds) / 1e15)
    }
    times.sort()
    print("\(name.padding(toLength: 34, withPad: " ", startingAt: 0)) \(n) rows  p50 \(String(format: "%.3f", times[runs / 2])) ms  p95 \(String(format: "%.3f", times[runs * 95 / 100])) ms")
}

for (name, runs) in [("open", 512), ("deep", 64), ("one", 2048)] {
    let json = read("\(name).json"), rows = read("\(name).swift") as NSData
    print("\(name): \(json.count) bytes of JSON, \(rows.length) of rows")
    let decoder = JSONDecoder()
    measure("  JSON", runs) {
        let e = try! decoder.decode(Wire.TimelineEvent.self, from: json)
        return e.items.map { $0.map(\.app).count } ?? e.ops!.map { $0.map(\.app) }.count
    }
    measure("  rows", runs) { update(rows).changes[0].rows.map(TItem.init).count }
}
let json = read("rooms.json"), rows = read("rooms.swift") as NSData
print("rooms: \(json.count) bytes of JSON, \(rows.length) of rows")
measure("  JSON", 128) { try! JSONDecoder().decode(Wire.RoomsEvent.self, from: json).rooms.map(\.app).count }
measure("  rows", 128) { update(rows).changes[0].rows.map(RoomSummary.init).count }
