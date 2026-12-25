import Intents
import SwiftUI

@main
struct ChatApp: App {
    @UIApplicationDelegateAdaptor private var delegate: AppDelegate
    @State private var model = AppModel()
    @Environment(\.scenePhase) private var phase

    var body: some Scene {
        WindowGroup {
            #if DEBUG
            if UserDefaults.standard.bool(forKey: "fieldPlayground") { FieldPlayground().modifier(Dressed(model: model)) } else { app }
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

    private var app: some View {
        RootView().modifier(Dressed(model: model))
                .task { await model.boot() }
                .onOpenURL { if $0.scheme == SharedItems.url.scheme, $0.host() == SharedItems.url.host() { model.takeShared() } }
                .onContinueUserActivity("INSendMessageIntent") { activity in
                    if let room = (activity.interaction?.intent as? INSendMessageIntent)?.conversationIdentifier { model.open(room) }
                }
    }
}

/// What every screen is shown with: the text size, the theme and the app's models.
struct Dressed: ViewModifier {
    let model: AppModel
    func body(content: Content) -> some View {
        content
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
}

/// Where you are: the chats or a space, the open room, and what's showing over it.
@Observable
final class AppModel {
    enum Route: Hashable {
        case room(String), thread(room: String, root: String)
        var id: String {
            switch self { case .room(let room), .thread(let room, _): room }
        }
        var threadID: String? {
            if case .thread(_, let root) = self { root } else { nil }
        }
    }

    let session = Session()
    let appearance = Looks()
    let prefs = Prefs()
    let rooms: Rooms
    let verification: Verification
    let presences: Presences
    let nameColors: NameColors
    let reactions: Reactions

    /// nil: every chat; otherwise a space's ID.
    var place: String? { didSet { UserDefaults.standard.set(place, forKey: "place") } }
    var path: [Route] = [] {
        didSet { if oldValue != path { navigate() } }
    }
    var showSettings = false
    var showRecovery = false
    /// What you'd started writing in each chat (and thread), kept until you send it.
    var drafts: [String: String] = UserDefaults.standard.dictionary(forKey: "drafts") as? [String: String] ?? [:] {
        didSet { UserDefaults.standard.set(drafts, forKey: "drafts") }
    }

    @ObservationIgnored private var buffers = [Route: ChatDraft]()

    func draft(for route: Route) -> ChatDraft {
        if let existing = buffers[route] { return existing }
        let key = route.threadID.map { "\(route.id)|\($0)" } ?? route.id
        let buffer = ChatDraft(key: key, saved: drafts[key]) { [weak self] draft in
            self?.save(draft, for: route)
        }
        buffers[route] = buffer
        return buffer
    }

    private func save(_ draft: ChatDraft, for route: Route) {
        guard buffers[route] === draft, session.client != nil else { return }
        let body = draft.original
        let saved = body.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? nil : body
        if drafts[draft.key] != saved { drafts[draft.key] = saved }
        if !path.contains(route), saved == nil, draft.replying == nil, draft.editing == nil {
            buffers[route] = nil
        }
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
    @ObservationIgnored private var timelines: [Route: TimelineModel] = [:]
    @ObservationIgnored private var recent: [Route] = []
    @ObservationIgnored private var cleanup: Task<Void, Never>?
    @ObservationIgnored private var preloading: Task<Void, Never>?
    @ObservationIgnored private var shareTask: Task<Void, Never>?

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
        session.whenStarted { client in Push.shared.start(client) }
        session.whenStarted { [weak self] _ in self?.takeShared() }
        session.whenStopped { Push.shared.stop() }
        session.whenStopped { [weak self] in
            self?.preloading?.cancel()
            self?.cleanup?.cancel()
            self?.shareTask?.cancel()
            self?.shareTask = nil
            self?.taking = false
            self?.recent = []
            self?.jumps = [:]
            self?.place = nil
            self?.showSettings = false
            self?.showRecovery = false
            self?.addingTo = nil
            self?.timelines.values.forEach { $0.close() }
            self?.timelines = [:]
            self?.path = []
            self?.buffers = [:]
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
        Stills.start()
        #if DEBUG || CHAT_PROOF
        Proof.start(self)
        #endif
        appearance.applyWindowStyle()
        await session.boot()
    }

    /// Subscribe as soon as the route is selected. The navigation animation
    /// and the initial engine read run together. RoomScreen joins this read.
    private func navigate() {
        preloading?.cancel()
        cleanup?.cancel()
        if let route = path.last, let engine = session.client, rooms.summary(route.id)?.isInvite == false,
           let destination = timeline(room: route.id, thread: route.threadID) {
            preloading = Task { [weak self] in
                guard let self, !Task.isCancelled, session.client === engine, path.last == route else { return }
                await destination.open()
            }
        }
        guard !timelines.isEmpty else { return }
        cleanup = Task { [weak self] in
            // Let a back swipe finish before dropping the old scroll anchor.
            do { try await Task.sleep(for: .milliseconds(400)) } catch { return }
            self?.releaseInactive()
        }
    }

    /// Reads the end of the chats at the top of the list, so the first one opened slides in with its
    /// messages. One at a time, and never one that's on screen.
    func warm() async {
        guard rooms.loaded else { return }
        let top = rooms.catalog(in: nil).sections.filter { $0.id != .invite }.flatMap(\.entries).prefix(8).map(\.id)
        for room in top where timelines[.room(room)] == nil {
            guard path.isEmpty, !Task.isCancelled, let t = timeline(room: room) else { return }
            recent.removeAll { $0 == .room(room) }
            recent.insert(.room(room), at: 0)
            await t.open()
            for _ in 0..<32 where !t.ready { try? await Task.sleep(for: .milliseconds(32)) }
            if path.last != .room(room) { t.park() }
        }
    }

    private func releaseInactive() {
        let visible = Set(path)
        var retained = 0
        for route in recent.reversed() where !visible.contains(route) {
            if retained < 8 {
                timelines[route]?.park()
                retained += 1
            } else {
                timelines.removeValue(forKey: route)?.close()
            }
        }
        recent.removeAll { timelines[$0] == nil }
    }

    func timeline(room id: String, thread: String? = nil) -> TimelineModel? {
        guard let engine = session.client else { return nil }
        let route = thread.map { Route.thread(room: id, root: $0) } ?? .room(id)
        recent.removeAll { $0 == route }
        recent.append(route)
        if let current = timelines[route] { return current }
        let model = TimelineModel(roomId: id, client: engine, threadRoot: thread)
        model.session = session
        model.privacy = { [session] in (session.sendReceipts, session.sendTyping) }
        timelines[route] = model
        return model
    }

    func cachedTimeline(_ route: Route) -> TimelineModel? { timelines[route] }

    func openTimeline(room id: String) -> TimelineModel? { timelines[.room(id)] }

    // MARK: The share sheet

    /// Puts what the share sheet left into the message you're writing in the chat picked there, or
    /// asks which chat. Signed out, it waits for you to sign in.
    func takeShared() {
        guard session.status == .ready, let owner = session.client, !taking else { return }
        taking = true
        shareTask = Task {
            defer { if session.client === owner { taking = false; shareTask = nil } }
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
                    guard !Task.isCancelled, session.client === owner else { return }
                    do { try FileManager.default.removeItem(at: folder) }
                    catch { Toasts.shared.error(error); return }
                    guard session.status == .ready else { return }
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
        jumps = event.map { [room: $0] } ?? [:]
        path = [.room(room)]
    }
}
