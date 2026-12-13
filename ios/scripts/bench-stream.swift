// swiftc -O -whole-module-optimization Chat/Matrix/{Convert,Mailbox,ConversationFrame,Wire}.swift scripts/bench-stream.swift -o build/bench-stream
import Foundation
import Observation

@main
struct StreamBench {
    static func decode<T: Decodable>(_ type: T.Type, _ json: String) throws -> T {
        try JSONDecoder().decode(T.self, from: Data(json.utf8))
    }

    static func row(_ i: Int, count: Int, sending: Bool = false) -> String {
        """
        {"id":"!\(i)","name":"Room \(i)","isDm":false,"isSpace":false,"isEncrypted":false,
        "isFavourite":false,"isLowPriority":false,"membership":"joined","heroes":[],"memberCount":5,
        "unread":{"marked":false,"messages":\(count),"notifications":\(count),"mentions":0},
        "latest":{"senderId":"@sender","text":"Hello \(i)","isOwn":false,"ts":100,"sending":\(sending)},
        "pinned":[],"call":{"active":false}}
        """
    }

    static func mailbox() throws {
        let box = Mailbox()
        let ids = (0..<2000).map { "\"!\($0)\"" }.joined(separator: ",")
        let rooms = (0..<2000).map { row($0, count: 1) }.joined(separator: ",")
        try box.apply(decode(Wire.RoomsEvent.self, """
        {"kind":"snapshot","loaded":true,"order":[\(ids)],"rooms":[\(rooms)]}
        """))
        precondition(box.ordered.count == 2000 && box.notifications == 2000)
        precondition(box.catalog.sections.map(\.id) == [.recent])
        precondition(box.catalog.scoped(to: []).chats.isEmpty)
        precondition(box.catalog.scoped(to: ["!3", "!1"]).chats.map(\.id) == ["!1", "!3"])
        let first = box.entry("!0")!
        let edit1 = box.begin("!0") { $0.mode = .mute }!
        let edit2 = box.begin("!0") { $0.isFavourite = true }!
        precondition(box.catalog.sections.map(\.id) == [.pinned, .recent])
        precondition(box.catalog.sections.first?.entries.first === first)
        precondition(box.notifications == 1999 && first.group == .pinned)
        try box.apply(decode(Wire.RoomsEvent.self, """
        {"kind":"delta","loaded":true,"ops":[],"rooms":[\(row(0, count: 7, sending: true))]}
        """))
        box.finish("!0", token: edit1)
        precondition(box.notifications == 2006 && box.sending == 1 && first.group == .pinned)
        box.finish("!0", token: edit2)
        precondition(box.catalog.sections.map(\.id) == [.recent])
        precondition(first.group == .recent && first.summary.unreadMessages == 7)
        try box.apply(decode(Wire.RoomsEvent.self, """
        {"kind":"delta","loaded":true,"ops":[{"op":"set","index":0,"value":"!2000"}],"rooms":[\(row(2000, count: 2))]}
        """))
        precondition(box.notifications == 2001 && box.sending == 0 && box.entry("!0") == nil)
        let data = try [1, 2].map { n in
            try decode(Wire.RoomsEvent.self, """
            {"kind":"delta","loaded":true,"ops":[],"rooms":[\(row(1, count: n))]}
            """)
        }
        let other = box.entry("!2")!
        let elapsed = ContinuousClock().measure {
            for i in 0..<10000 { box.apply(data[i & 1]) }
        }
        precondition(other === box.entry("!2") && box.notifications == 2002)
        print("2,000 rooms, 10,000 updates to one row \(elapsed)")
    }

    static func main() throws {
        try mailbox()
        var frame = ConversationFrame()
        func apply(_ input: String, _ outcome: ConversationFrame.Step) throws {
            let result = try frame.consume(decode(Wire.TimelineEvent.self, input))
            precondition(result == outcome)
        }
        try apply(#"{"kind":"snapshot","v":2,"items":[{"kind":"day","id":"a","ts":0}]}"#, .display)
        try apply(#"{"kind":"diff","base":3,"v":4,"ops":[]}"#, .repair)
        try apply(#"{"kind":"diff","base":2,"v":3,"ops":[{"op":"clear"},{"op":"popFront"}]}"#, .repair)
        precondition(frame.items.count == 1 && frame.revision == 2)
        try apply(#"{"kind":"diff","base":2,"v":3,"ops":[{"op":"set","index":0,"value":{"kind":"day","id":"b","ts":1}}]}"#, .display)
        precondition(frame.replacement?.1 == 0 && frame.items.first?.id == "b")
        try apply(#"{"kind":"snapshot","v":1,"items":[]}"#, .ignore)
        try apply(#"{"kind":"pagination","state":"loading"}"#, .display)
        precondition(frame.pagination == "loading" && frame.revision == 3)
        let start = ContinuousClock.now
        var rendered = frame
        for i in 3..<2003 {
            try apply("""
            {"kind":"diff","base":\(i),"v":\(i+1),"ops":[{"op":"pushBack","value":{"kind":"day","id":"\(i)","ts":\(i)}}]}
            """, .display)
            // The consumer displays the newest full frame once per 20 changes.
            if i % 20 == 0 { rendered = frame }
        }
        precondition(rendered.items.last?.id == "2000" && frame.revision == 2003 && frame.items.count == 2001)
        print("2,000 decoded consecutive diffs \(start.duration(to: .now))")
    }
}
