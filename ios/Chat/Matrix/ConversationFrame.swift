import Foundation

/// Reduce every version in order on a background executor. Only complete
/// renderable states cross to the main actor. A burst may replace a pending
/// frame, never a diff on which a later version depends.
nonisolated struct ConversationFrame: Sendable {
    var items: [TItem] = []
    var revision: UInt64?
    var pagination = "idle"
    var initial = false
    var replacement: (UInt64, Int)?

    enum Step { case display, ignore, repair }

    mutating func consume(_ change: Wire.TimelineEvent) -> Step {
        initial = false
        replacement = nil
        switch change.kind {
        case "snapshot":
            guard let v = change.v else { return .repair }
            if let revision, v < revision { return .ignore }
            items = change.items?.map(\.app) ?? []
            revision = v
            pagination = change.pagination ?? "idle"
            initial = true
        case "diff":
            guard let v = change.v, let from = change.base else { return .repair }
            if let revision, revision >= v { return .ignore }
            guard revision == from else { return .repair }
            let ops = change.ops ?? []
            var count = items.count
            for op in ops {
                switch op {
                case .append(let rows): count += rows.count
                case .reset(let rows): count = rows.count
                case .clear: count = 0
                case .popFront, .popBack:
                    guard count > 0 else { return .repair }
                    count -= 1
                case .pushFront, .pushBack: count += 1
                case .insert(let i, _):
                    guard (0...count).contains(i) else { return .repair }
                    count += 1
                case .set(let i, _):
                    guard (0..<count).contains(i) else { return .repair }
                case .remove(let i):
                    guard (0..<count).contains(i) else { return .repair }
                    count -= 1
                case .truncate(let n):
                    guard (0...count).contains(n) else { return .repair }
                    count = n
                }
            }
            if ops.count == 1, case let .set(i, item) = ops[0] {
                items[i] = item.app
                replacement = (from, i)
            } else {
                Wire.apply(ops.map { $0.map(\.app) }, to: &items)
            }
            revision = v
        case "pagination":
            guard revision != nil, let status = change.state ?? change.pagination else { return .ignore }
            pagination = status
        default: return .ignore
        }
        return .display
    }
}
