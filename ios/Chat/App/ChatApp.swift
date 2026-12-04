import Intents
import MatrixRustSDK
import SwiftUI

@main
struct ChatApp: App {
    @UIApplicationDelegateAdaptor private var delegate: AppDelegate
    @State private var model = AppModel()
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            #if DEBUG
            if UserDefaults.standard.bool(forKey: "fieldPlayground") { dressed(FieldPlayground()) } else { app }
            #else
            app
            #endif
        }
        .onChange(of: phase) { _, now in
            model.presences.active = now == .active
            model.session.setForeground(now != .background)
            // In case the share sheet couldn't open the app itself.
            if now == .active { model.takeShared() }
        }
    }

    /// What every screen is shown with: the text size, the theme and the app's models.
    private func dressed(_ view: some View) -> some View {
        view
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
    }

    private var app: some View {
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
                .onOpenURL { if $0.scheme == SharedItems.url.scheme, $0.host() == SharedItems.url.host() { model.takeShared() } }
                .onContinueUserActivity("INSendMessageIntent") { activity in
                    if let room = (activity.interaction?.intent as? INSendMessageIntent)?.conversationIdentifier { model.open(room) }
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

    /// Photos and files in the message you're writing in each chat (and thread).
    var attachments: [String: [Attachment]] = [:]
    /// Text shared to a chat, for its composer to add to what's there.
    var sharedText: [String: String] = [:]
    /// Shared to Chat itself: waiting for you to pick which chat.
    var unaddressed: [Arrival] = []
    var pickingChat = false
    /// The space a room is being added to.
    var addingTo: String?
    struct Arrival { var text: String; var attachments: [Attachment] }

    @ObservationIgnored private var taking = false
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
        session.whenStarted { [weak self] _, _ in self?.takeShared() }
        session.whenStopped { Push.shared.stop() }
        session.whenStopped { [weak self] in
            self?.timelines.values.forEach { $0.close() }
            self?.timelines = [:]
            self?.path = []
            self?.drafts = [:]
            self?.attachments = [:]
            self?.sharedText = [:]
            self?.unaddressed = []
            self?.pickingChat = false
            SharedItems.discardAll()
            Suggestions.forgetAll()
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

    // MARK: The share sheet

    /// Puts what the share sheet left into the message you're writing in the chat picked there, or
    /// asks which chat. Signed out, it waits for you to sign in.
    func takeShared() {
        guard session.status == .ready, !taking else { return }
        taking = true
        Task {
            // More can arrive while these are read.
            while case let waiting = SharedItems.waiting(), !waiting.isEmpty {
                for (items, folder) in waiting {
                    var arrival = Arrival(text: items.text, attachments: [])
                    for name in items.files {
                        // Without the number it was kept under.
                        let shown = String(name.drop { $0 != "-" }.dropFirst())
                        if let a = await Attachment.file(folder.appending(path: name), filename: shown) { arrival.attachments.append(a) }
                        else { toast("Couldn’t read \(shown)", danger: true) }
                    }
                    try? FileManager.default.removeItem(at: folder)
                    guard session.status == .ready else { break }
                    if let room = items.room {
                        add(arrival, to: room)
                        open(room)
                    } else {
                        showSettings = false
                        showRecovery = false
                        path = []
                        unaddressed.append(arrival)
                        pickingChat = true
                    }
                }
            }
            taking = false
        }
    }

    func deliverShared(to room: String) {
        for a in unaddressed { add(a, to: room) }
        unaddressed = []
        pickingChat = false
        open(room)
    }

    private func add(_ arrival: Arrival, to room: String) {
        attachments[room, default: []] += arrival.attachments
        if !arrival.text.isEmpty { sharedText[room] = [sharedText[room], arrival.text].compactMap { $0 }.joined(separator: "\n") }
    }

    /// Shows a chat, over whatever was showing.
    /// A message a chat should go to when it opens (a search result's), by chat.
    var jumps: [String: String] = [:]

    func open(_ room: String, at event: String? = nil) {
        showSettings = false
        showRecovery = false
        if let event { jumps[room] = event }
        path = [.room(room)]
    }
}
