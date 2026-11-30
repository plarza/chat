import MatrixRustSDK
import SwiftUI

@main
struct ChatApp: App {
    @UIApplicationDelegateAdaptor private var delegate: AppDelegate
    @State private var model = AppModel()
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            RootView()
                .modifier(FollowsTextSize())
                .themed()
                .environment(model)
                .environment(model.session)
                .environment(model.rooms)
                .environment(model.appearance)
                .environment(model.prefs)
                .environment(model.verification)
                .environment(model.presences)
                .environment(model.nameColors)
                .environment(model.reactions)
                .task { await model.boot() }
                .onOpenURL { _ in }
        }
        .onChange(of: phase) { _, now in
            model.presences.active = now == .active
            if now == .active { Task { await model.session.resume() } }
            if now == .background { Task { await model.session.updatePresence(active: false) } }
        }
    }
}

/// Where you are: the chats or a space, the open room, and what's showing over it.
@Observable
final class AppModel {
    enum Route: Hashable { case room(String), thread(room: String, root: String) }

    let session = Session()
    let appearance = Appearance()
    let prefs = Prefs()
    let rooms: Rooms
    let verification: Verification
    let presences: Presences
    let nameColors: NameColors
    let reactions: Reactions

    /// nil: every chat; otherwise a space's ID.
    var place: String? { didSet { UserDefaults.standard.set(place, forKey: "place") } }
    var path: [Route] = []
    var showSettings = false
    var showRecovery = false
    /// What you'd started writing in each chat (and thread), kept until you send it.
    var drafts: [String: String] = UserDefaults.standard.dictionary(forKey: "drafts") as? [String: String] ?? [:] {
        didSet { UserDefaults.standard.set(drafts, forKey: "drafts") }
    }

    @ObservationIgnored private var timelines: [String: TimelineModel] = [:]

    init() {
        rooms = Rooms(session: session)
        verification = Verification(session: session)
        presences = Presences(session: session)
        nameColors = NameColors(session: session)
        reactions = Reactions(session: session)
        place = UserDefaults.standard.string(forKey: "place")
        Push.shared.open = { [weak self] id in self?.open(id) }
        Push.shared.onScreen = { [weak self] in
            switch self?.path.last { case .room(let r)?: r; case .thread(let r, _)?: r; default: nil }
        }
        session.whenStarted { client, _ in Push.shared.start(client) }
        session.whenStopped { Push.shared.stop() }
        session.whenStopped { [weak self] in
            self?.timelines.values.forEach { $0.close() }
            self?.timelines = [:]
            self?.path = []
            self?.drafts = [:]
        }
    }

    func boot() async {
        // The SDK's runtime, before any client: quiet logs.
        try? initPlatform(config: TracingConfiguration(logLevel: .warn, traceLogPacks: [], extraTargets: [], writeToStdoutOrSystem: true,
                                                       writeToFiles: nil, sentryConfig: nil), useLightweightTokioRuntime: false)
        appearance.applyWindowStyle()
        await session.boot()
    }

    /// The live timeline for a room (or a thread), kept while it's open and for the last two
    /// rooms left, so going back is instant.
    func timeline(room id: String, thread: String? = nil) -> TimelineModel? {
        let key = thread.map { "\(id)|\($0)" } ?? id
        if let t = timelines[key] { return t }
        guard let room = rooms.room(id), let me = session.userId else { return nil }
        let t = TimelineModel(room: room, me: me, threadRoot: thread)
        t.privacy = { [session] in (session.sendReceipts, session.sendTyping) }
        timelines[key] = t
        if thread == nil { rooms.subscribe(id) }
        trim(keeping: key)
        return t
    }

    /// A timeline already open, without opening one.
    func openTimeline(room id: String) -> TimelineModel? { timelines[id] }

    @ObservationIgnored private var recent: [String] = []
    private func trim(keeping key: String) {
        recent.removeAll { $0 == key }
        recent.append(key)
        let open = Set(path.map { switch $0 { case .room(let r): r; case .thread(let r, let t): "\(r)|\(t)" } })
        while recent.count > 4, let old = recent.first(where: { !open.contains($0) && $0 != key }) {
            recent.removeAll { $0 == old }
            timelines.removeValue(forKey: old)?.close()
        }
    }

    func open(_ room: String) {
        path = [.room(room)]
    }
}
