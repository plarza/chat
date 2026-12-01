import Foundation

/// What the share sheet hands to the app, through the app group's container: the share extension
/// leaves a folder there (the files, then share.json), and the app takes it into a message and
/// deletes it.
nonisolated struct SharedItems: Codable, Sendable {
    /// The chat picked in the share sheet; nil when it was Chat itself, and the app asks which.
    var room: String?
    var text: String
    /// The files' names in the folder, in order.
    var files: [String]
    var date: Date

    /// Opens the app on what was shared.
    static let url = URL(string: "network-aza-chat://share")!

    private static var root: URL? {
        FileManager.default.containerURL(forSecurityApplicationGroupIdentifier: "group.network.aza.chat")?
            .appending(path: "Library/Caches/Shared", directoryHint: .isDirectory)
    }

    static func newFolder() throws -> URL {
        guard let root else { throw CocoaError(.fileNoSuchFile) }
        let folder = root.appending(path: UUID().uuidString, directoryHint: .isDirectory)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return folder
    }

    /// Written last: a folder without it isn't finished.
    func finish(in folder: URL) throws {
        try JSONEncoder().encode(self).write(to: folder.appending(path: "share.json"), options: .atomic)
    }

    /// Everything waiting, oldest first. What was shared over an hour ago is dropped: turning up in
    /// a message that late would be a surprise.
    static func waiting() -> [(items: SharedItems, folder: URL)] {
        let fm = FileManager.default
        guard let root, let folders = try? fm.contentsOfDirectory(at: root, includingPropertiesForKeys: [.creationDateKey]) else { return [] }
        var out: [(SharedItems, URL)] = []
        for folder in folders {
            let made = (try? folder.resourceValues(forKeys: [.creationDateKey]))?.creationDate ?? .distantPast
            if Date.now.timeIntervalSince(made) > 3600 { try? fm.removeItem(at: folder); continue }
            guard let data = try? Data(contentsOf: folder.appending(path: "share.json")),
                  let items = try? JSONDecoder().decode(SharedItems.self, from: data) else { continue }
            out.append((items, folder))
        }
        return out.sorted { $0.0.date < $1.0.date }
    }

    static func discardAll() {
        if let root { try? FileManager.default.removeItem(at: root) }
    }
}
