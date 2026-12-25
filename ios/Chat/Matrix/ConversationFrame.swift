import AzaStoreRows
import Foundation

/// A timeline as it stands, kept up to date away from the main thread. Only whole states cross to
/// it: a newer one can take the place of one it hasn't shown yet.
nonisolated struct ConversationFrame: Sendable {
    var items: [TItem] = []
    /// Rises with every change to `items`.
    var revision: UInt64 = 0
    var pagination = "idle"
    /// The one row that differs from the revision before.
    var replacement: (UInt64, Int)?

    mutating func apply(_ u: TopicUpdate) {
        replacement = nil
        if u.first, !items.isEmpty {
            items = []
            revision += 1
        }
        for c in u.changes {
            guard c.view == 0 else {
                pagination = ["idle", "loading", "start"][c.rows.first?.int(0) ?? 0]
                continue
            }
            items.apply(c, TItem.init)
            if !u.first, c.edits.count == 1, case .update(let at, _) = c.edits[0] { replacement = (revision, at) }
            revision += 1
        }
    }

    static func frames(_ client: EngineClient, topic: String) -> AsyncStream<ConversationFrame> {
        let updates = client.updates(topic)
        let (stream, output) = AsyncStream<ConversationFrame>.makeStream(bufferingPolicy: .bufferingNewest(1))
        let reader = Task.detached(priority: .userInitiated) {
            defer { output.finish() }
            var frame = ConversationFrame()
            for await u in updates {
                frame.apply(u)
                if case .terminated = output.yield(frame) { return }
            }
        }
        output.onTermination = { _ in reader.cancel() }
        return stream
    }
}
