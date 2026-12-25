import AzaList
import AzaMedia
import QuickLook
import SwiftUI
import UniformTypeIdentifiers

/// The messages, newest at the bottom; older ones load as you scroll up. AzaList draws them
/// (MessageLayout); this decides what they are, where the list stands and what a touch does.
struct MessageList: View {
    let timeline: TimelineModel
    let room: RoomSummary?
    let inThread: Bool
    /// In a thread, the message it's about.
    let root: TEvent?
    let readable: Bool
    let media: Namespace.ID
    @Binding var jump: String?
    let buffer: ChatDraft
    /// A message that isn't loaded: the screen opens the history around it.
    let onFar: (String) async -> Void
    /// Showing history around a message: back to the present.
    let onPresent: (() -> Void)?
    let onView: (ViewerItem) -> Void

    @Environment(AppModel.self) private var model
    @Environment(Appearance.self) private var appearance
    @Environment(Prefs.self) private var prefs
    @Environment(NameColors.self) private var nameColors
    @Environment(Rooms.self) private var rooms
    @Environment(Reactions.self) private var reactions
    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    @State private var list = ListModel<MessageLine>(anchor: .end, estimate: 56)
    @State private var handle = Handle()
    @State private var atEnd = true
    @State private var latestRow: String?
    @State private var opened = false
    @State private var highlighted: String?
    @State private var revealed: String?
    @State private var expanded: Set<String> = []
    @State private var links: [URL: LinkInfo] = [:]
    /// Messages that came while you were reading further up, those that name you first in line.
    @State private var below: [String] = []
    @State private var mentions: [String] = []
    @State private var held: Held?
    @State private var reacting: TEvent?
    @State private var deleting: TEvent?
    @State private var forwarding: TEvent?
    @State private var readers: Readers?
    @State private var reactors: Reactors?
    @State private var burst: Burst?
    @State private var canPin = false
    @State private var file: MediaFile?
    @State private var fileURL: URL?
    /// The photo being opened, where it lies: it grows out of there and goes back into it.
    @State private var opening: (id: String, frame: CGRect)?

    private struct Readers: Identifiable { let id: String; let who: [TReceipt] }
    private struct Reactors: Identifiable { let reaction: TReaction; var id: String { reaction.key } }
    fileprivate struct Burst: Identifiable { let id = UUID(); let emoji: String; let at: CGPoint }

    /// What outlives a redraw of this view without being drawn itself.
    @MainActor final class Handle {
        /// The row you left off after. Its line stays for this visit, though all of it is read by then.
        var left: String?
        /// Of a photo shown in a grid, the row it's in.
        var within: [String: String] = [:]
        var controller: ListController<MessageLine, MessageLook>?
        var press: HoldRecognizer?
        var ahead: Prefetcher?
    }

    // MARK: Lines

    private func lines() -> [MessageLine] {
        let items = timeline.items, me = timeline.me
        let rows = timeline.rows(deleted: prefs.showDeleted, updates: prefs.showUpdates, excluding: root?.eventId, reveal: jump ?? revealed)
        let pinned = Set(room?.pinned ?? []), previews = prefs.linkPreviews && (room?.isEncrypted != true || prefs.linkPreviewsEncrypted)
        let latestOwn = onPresent == nil ? items.last { $0.event?.isOwn == true && $0.event?.content.isEvent == false }?.id : nil
        // Whoever read something later read yours too.
        let seen = items.lastIndex { $0.id == latestOwn }.map { at in Set(items[at...].flatMap { i in (i.event?.readBy.map(\.userId) ?? []) + (i.event.map { $0.isOwn ? [] : [$0.senderId] } ?? []) }).count } ?? 0
        // A thread's last voice is someone whose picture is usually here already.
        var faces: [String: String] = [:]
        for i in items { if let e = i.event, let a = e.senderAvatar { faces[e.senderId] = a } }
        func ink(_ id: String?) -> CGColor? { id.map { Color.name($0, chosen: nameColors.color($0, dark: theme.dark), dark: theme.dark) } }
        func message(_ e: TEvent, id: String, grouped: Bool, tail: Bool, root: Bool = false) -> MessageLine {
            var e = e
            // The thread's first message stands at its top: replies to it needn't say so.
            if inThread, let first = self.root?.eventId, e.replyTo?.eventId == first { e.replyTo = nil }
            if let f = e.threadFace { e.threadFace?.avatar = faces[f.id] }
            var l = MessageLine(id: id, kind: .message(e), grouped: grouped, tail: tail, isDM: room?.isDM == true, inThread: inThread)
            l.highlighted = e.eventId != nil && highlighted == e.eventId
            l.pinned = e.eventId.map(pinned.contains) ?? false
            l.forYou = !e.isOwn && e.mentions.contains(me)
            l.latestOwn = !root && id == latestOwn
            if l.latestOwn { l.seen = seen }
            if !e.isOwn { l.ink = ink(e.senderId) }
            l.quoteInk = ink(e.replyTo?.senderId)
            if previews, case .text(let body, _, .text) = e.content, let url = LinkPreviews.firstLink(body) { l.link = links[url] ?? (LinkPreviews.shared.cached(url) ?? nil) }
            return l
        }
        var out: [MessageLine] = []
        if let root, let id = root.eventId {
            out.append(message(root, id: id, grouped: false, tail: true, root: true))
            out.append(MessageLine(id: "replies", kind: .replies(root.threadCount)))
        }
        for row in rows {
            defer { if row.id == handle.left { out.append(MessageLine(id: "new", kind: .unread)) } }
            if let run = row.run {
                let each = run.compactMap { items[$0].event.map { Convert.preview($0.content) } }, open = expanded.contains(row.id)
                out.append(MessageLine(id: row.id, kind: .run(open ? "\(each.count) changes" : each.prefix(2).joined(separator: ", ") + " and \(each.count - 2) more", open ? each : nil)))
                continue
            }
            let item = items[row.index]
            switch item.kind {
            case .event(let e):
                if e.content.isEvent { out.append(MessageLine(id: row.id, kind: .notice(Convert.preview(e.content), call: { if case .call = e.content { true } else { false } }()))) }
                else {
                    let line = message(e, id: row.id, grouped: row.grouped, tail: row.tail)
                    if let last = out.indices.last, out[last].join(line) { handle.within[row.id] = out[last].id } else { out.append(line); handle.within[row.id] = nil }
                }
            case .day(let d): out.append(MessageLine(id: row.id, kind: .day(Format.day(d))))
            // What comes while you're here, at the end, is read as it comes: no line for it.
            case .readMarker: if handle.left == nil, !opened || !atEnd || !readable { out.append(MessageLine(id: "new", kind: .unread)) }
            case .start: break
            }
        }
        // What was new has been deleted since.
        if out.last?.kind == .unread { out.removeLast() }
        // Under the latest message, where their words will come.
        if !timeline.typing.isEmpty, onPresent == nil, !inThread, timeline.ready {
            out.append(MessageLine(id: "typing", kind: .typing(timeline.typing.map { TEvent.Face(id: $0, name: Self.name(of: $0, in: timeline), avatar: faces[$0]) })))
        }
        return out
    }

    /// Puts the conversation as it now is in the list; what's on screen stays where it is.
    private func refresh(_ now: [MessageLine]) {
        let last = latestRow, newest = now.last { $0.kind.isSaid }
        latestRow = newest?.id
        if handle.left == nil, let i = now.firstIndex(where: { $0.kind == .unread }), i > 0 { handle.left = now[i - 1].id }
        let sent = newest?.event.map { $0.isOwn && $0.sending } == true && newest?.id != last
        list.set(now, animated: opened && !reduceMotion && (atEnd || sent))
        guard !now.isEmpty else { return }
        if !opened, timeline.ready {
            opened = true
            // Where you left off, if what's new is more than a screenful; otherwise the latest.
            if onPresent == nil, jump == nil, let line = now.first(where: { $0.kind == .unread }) {
                list.scroll(to: line.id, .top, animated: false)
                atEnd = list.isAtEnd
                if !atEnd, let i = now.firstIndex(of: line) { arrived(now[(i + 1)...]) }
            }
        // At the end it follows by itself.
        } else if sent { if !atEnd { latest() } } else if !atEnd, let last, let i = now.lastIndex(where: { $0.id == last }) { arrived(now[(i + 1)...]) }
        page()
        settle()
    }

    private func arrived(_ new: ArraySlice<MessageLine>) {
        guard onPresent == nil else { return }
        let theirs = new.filter { $0.event.map { !$0.isOwn } ?? false }
        below += theirs.map(\.id)
        mentions += theirs.filter(\.forYou).map(\.id)
    }

    private func latest() {
        jump = nil
        highlighted = nil
        below = []; mentions = []
        list.scroll(to: .end, animated: !reduceMotion)
    }

    /// Down to what names you first, then to the latest.
    private func down() {
        if let first = mentions.first {
            mentions.removeFirst()
            list.scroll(to: first, .center)
            if let id = list.row(first)?.event?.eventId { flash(id) }
        } else { latest() }
        Haptics.tap()
    }

    // MARK: More history

    private func page() {
        guard timeline.ready, jump == nil || timeline.focus != nil else { return }
        let near = list.visible
        if !timeline.atStart, near.lowerBound < 24 { Task { await timeline.page(forward: false) } }
        if !timeline.atEnd, near.upperBound > list.count - 24 { Task { await timeline.page(forward: true) } }
    }

    // MARK: Going to a message

    private func flash(_ id: String) {
        highlighted = id
        Task {
            try? await Task.sleep(for: .seconds(1.5))
            if highlighted == id { highlighted = nil }
        }
    }

    private func go(to id: String) async {
        guard let item = await timeline.itemForJump(id, thread: inThread) else {
            guard !Task.isCancelled, jump == id else { return }
            if inThread || timeline.focus == id { jump = nil; toast("Couldn’t load that message", danger: true) } else { await onFar(id) }
            return
        }
        guard !Task.isCancelled, jump == id else { return }
        revealed = id
        list.set(lines())
        let row = root?.eventId == id ? id : handle.within[item.id] ?? item.id
        list.scroll(to: row, .center, animated: opened && !reduceMotion && list.index(of: row).map { abs($0 - list.visible.lowerBound) < 64 } == true)
        jump = nil
        flash(id)
        Haptics.tap()
    }

    /// The messages below that you've now seen.
    private func settle() {
        guard !below.isEmpty else { return }
        let seen = list.visible.upperBound
        below.removeAll { id in (list.index(of: id) ?? 0) < seen }
        mentions.removeAll { id in (list.index(of: id) ?? 0) < seen }
    }

    // MARK: Drawing

    var body: some View {
        let now = lines()
        let receipt = readable && timeline.ready && onPresent == nil && jump == nil && atEnd && opened ? timeline.items.last?.id : nil
        ListView(list, look: MessageLook(theme, rows: appearance.layout == .rows)) { MessageLayout.make($0, $1, $2) }
            .style(chrome)
            .images(Pictures.list)
            .onHit(hit)
            .onOpen { _ in UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil) }
            .onDoubleTap(prefs.doubleTapToReact ? { react($0) } : nil)
            .swipe(swipes)
            // The held message has a menu of its own; VoiceOver gets the same as actions.
            .menu { line, _ in UIAccessibility.isVoiceOverRunning ? spokenMenu(line) : [] }
            .swiftUI { line, name in island(line, name) }
            .controller(attach)
            .overlay(alignment: .topLeading) { source }
            .overlay { bursts }
            .overlay(alignment: .top) {
                if timeline.paginating, opened {
                    ProgressView().controlSize(.small).padding(10).glassEffect(.regular, in: .circle).padding(.top, 8).transition(.opacity)
                }
            }
            .overlay { if !timeline.atStart && !now.contains(where: { $0.event != nil }) { PatientSpinner() } }
            .overlay(alignment: .bottomTrailing) { returning }
            .onChange(of: now, initial: true) { _, now in refresh(now) }
            .onAppear(perform: listen)
            .onDisappear { handle.ahead?.stop() }
            .task(id: receipt) {
                guard let receipt else { return }
                // A burst counts once, and leaving or scrolling back takes it back.
                do { try await Task.sleep(for: .milliseconds(256)) } catch { return }
                if timeline.items.last?.id == receipt { timeline.markRead(whole: true) }
            }
            .task(id: jump) { [jump] in
                guard let jump else { return }
                await Task.yield()
                await go(to: jump)
            }
            .task(id: timeline.olderRevision &+ timeline.newerRevision) { page() }
            .task(id: missingLinks(now)) { await fetchLinks(now) }
            .task(id: timeline.roomId) { canPin = (try? await model.session.client?.call("permissions", timeline.roomId, as: Wire.Permissions.self))?.canPin ?? false }
            .fullScreenCover(item: $held) { h in
                HeldMessage(held: h, quick: reactions.list, actions: actions(h.line), look: MessageLook(theme, rows: appearance.layout == .rows)) { choice in
                    held = nil
                    perform(choice, h.line)
                }
                .presentationBackground(.clear)
            }
            .confirmationDialog("Delete this message?", isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } }), titleVisibility: .visible) {
                Button("Delete for everyone", role: .destructive) { if let e = deleting { timeline.delete(e); Haptics.success() }; deleting = nil }
                Button("Cancel", role: .cancel) {}
            } message: { Text("It’s removed for everyone in the chat. This can’t be undone.") }
            .sheet(isPresented: Binding(get: { reacting != nil }, set: { if !$0 { reacting = nil } })) {
                EmojiPicker(roomId: timeline.roomId) { emoji in if let e = reacting { timeline.react(e, emoji) } }.themedSheet()
            }
            .sheet(isPresented: Binding(get: { forwarding != nil }, set: { if !$0 { forwarding = nil } })) {
                if let e = forwarding { ForwardPicker(from: timeline.roomId, event: e).themedSheet() }
            }
            .sheet(item: $readers) { r in ReadList(readers: r.who).themedSheet().presentationDetents([.medium, .large]).presentationDragIndicator(.visible) }
            .sheet(item: $reactors) { r in
                ReactorList(reaction: r.reaction, name: { Self.name(of: $0, in: timeline) }).themedSheet().presentationDetents([.medium]).presentationDragIndicator(.visible)
            }
            .quickLookPreview($fileURL)
            .onChange(of: fileURL) { _, url in if url == nil { file = nil } }
    }

    private var chrome: ListChrome {
        var c = ListChrome()
        c.ground = UIColor(theme.main).cgColor
        c.top = 8; c.bottom = 8
        return c
    }

    @ViewBuilder private var returning: some View {
        if let onPresent {
            // Reading old history: the way back to the chat as it is now.
            Button { onPresent(); Haptics.tap() } label: {
                Label("Jump to present", icon: "arrow-down").font(.ui(size: 15, weight: .medium)).padding(.leading, 14).padding(.trailing, 16).frame(height: 44)
                    .glassEffect(.regular.interactive(), in: .capsule)
            }
            .buttonStyle(.plain).padding(Spacing.margin)
        } else if !atEnd, readable {
            Button(action: down) {
                Image(icon: "chevron-down").font(.system(size: 16, weight: .semibold)).frame(width: 44, height: 44)
                    .glassEffect(.regular.interactive(), in: .circle)
                    .overlay(alignment: .top) {
                        if !below.isEmpty {
                            Text(mentions.isEmpty ? (below.count > 99 ? "99+" : "\(below.count)") : "@ \(mentions.count)").font(.ui(size: 11, weight: .bold).monospacedDigit())
                                .contentTransition(.numericText(value: Double(below.count)))
                                .padding(.horizontal, 5).frame(minWidth: 20, minHeight: 20)
                                .background(theme.accent, in: .capsule).foregroundStyle(theme.accentFg)
                                .offset(y: -8).transition(.scale)
                        }
                    }
            }
            .buttonStyle(.plain).padding(Spacing.margin)
            .accessibilityLabel(!mentions.isEmpty ? "Go to where you’re mentioned" : below.count == 1 ? "1 new message" : below.isEmpty ? "Jump to the latest" : "\(below.count) new messages")
            .transition(.scale(scale: 0.6).combined(with: .opacity))
        }
    }

    /// Lies over the photo being opened, for the viewer to grow out of.
    @ViewBuilder private var source: some View {
        if let opening {
            GeometryReader { g in
                let at = g.frame(in: .global).origin
                Color.clear.frame(width: opening.frame.width, height: opening.frame.height)
                    .matchedTransitionSource(id: opening.id, in: media)
                    .offset(x: opening.frame.minX - at.x, y: opening.frame.minY - at.y)
            }
            .allowsHitTesting(false)
        }
    }

    @ViewBuilder private var bursts: some View {
        if let burst {
            GeometryReader { g in
                let at = g.frame(in: .global).origin
                EmojiBurst(emoji: burst.emoji).id(burst.id).position(x: burst.at.x - at.x, y: burst.at.y - at.y)
            }
            .allowsHitTesting(false)
        }
    }

    @ViewBuilder private func island(_ line: MessageLine, _ name: String) -> some View {
        // In a grid it says which of the photos.
        let part = name.split(separator: ":"), of = part.count > 1 ? Int(part[1]) : nil
        switch String(part[0]) {
        case MessageLayout.Name.video: PlayMark(size: of == nil ? 52 : 40).allowsHitTesting(false)
        case MessageLayout.Name.moving:
            if case .image(let media, _, _, _) = line.event?.content { AnimatedMedia(json: media.json).clipShape(.rect(cornerRadius: 19)).allowsHitTesting(false) }
            else if case .sticker(let media, _) = line.event?.content { AnimatedMedia(json: media.json).allowsHitTesting(false) }
        case MessageLayout.Name.upload:
            ProgressView(value: (of.flatMap { line.photos.indices.contains($0) ? line.photos[$0] : nil } ?? line.event)?.progress ?? 0).progressViewStyle(.circular).tint(.white).padding(8).background(.black.opacity(0.45), in: .circle).allowsHitTesting(false)
        default: EmptyView()
        }
    }

    // MARK: Listening to the list

    private func listen() {
        list.onEnd = { now in
            withAnimation(.snappy(duration: 0.2)) { atEnd = now }
            if now { below = []; mentions = [] }
        }
        list.onVisible = { _ in settle() }
        list.onReach = { _ in page() }
        list.onAhead = { rows in
            guard let pipeline = Pictures.pipeline else { return }
            if handle.ahead == nil { handle.ahead = pipeline.prefetcher() }
            let scale = UIScreen.main.scale
            handle.ahead?.want(rows.flatMap { line -> [(AzaMedia.MediaItem, Target)] in
                zip(line.photos, MessageLayout.cells(max(line.photos.count, 1), width: 280)).compactMap { e, cell in
                    guard let still = e.content.still, let item = Pictures.item("media:\(still.media.json)", CGSize(width: cell.width * scale, height: cell.height * scale)) else { return nil }
                    return (item, Target(cell.size, scale: scale, .fill))
                }
            } + rows.compactMap { line in
                guard line.photos.isEmpty, let e = line.event, let still = e.content.still, case let size = MessageLayout.mediaSize(still.media, nil, width: 280),
                      let item = Pictures.item("media:\(still.media.json)", CGSize(width: size.width * scale, height: size.height * scale)) else { return nil }
                return (item, Target(size, scale: scale, .fill))
            })
        }
    }

    private func attach(_ c: ListController<MessageLine, MessageLook>) {
        handle.controller = c
        guard handle.press == nil else { handle.press?.began = hold; return }
        let press = HoldRecognizer()
        press.began = hold
        handle.press = press
        c.view.addGestureRecognizer(press)
    }

    /// Where a row's part is on the screen.
    private func onScreen(_ r: CGRect, of line: MessageLine) -> CGRect? {
        guard let view = handle.controller?.view, let f = list.frame(of: line.id) else { return nil }
        return view.convert(r.offsetBy(dx: f.minX, dy: f.minY + view.bounds.minY), to: nil)
    }

    private func layout(_ line: MessageLine) -> RowLayout? {
        guard let view = handle.controller?.view, let f = list.frame(of: line.id) else { return nil }
        return MessageLayout.make(line, MessageLook(theme, rows: appearance.layout == .rows), RowTraits(width: f.width, scale: view.traitCollection.displayScale, rightToLeft: view.effectiveUserInterfaceLayoutDirection == .rightToLeft))
    }

    private func hold(_ press: HoldRecognizer) -> Bool {
        guard let view = handle.controller?.view else { return false }
        let p = press.location(in: view)
        for i in list.visible {
            let line = list[i]
            guard let e = line.event, let f = list.frame(of: line.id), case let row = f.offsetBy(dx: 0, dy: view.bounds.minY), row.contains(p), let layout = layout(line), let lift = layout.lift,
                  lift.rect.insetBy(dx: -8, dy: -4).contains(CGPoint(x: p.x - row.minX, y: p.y - row.minY)) || press.anywhere, let frame = onScreen(lift.rect, of: line) else { continue }
            // A pill, held, says who reacted.
            for case .button(let name, let r, _) in layout.parts where name.hasPrefix(MessageLayout.Name.reaction) && r.contains(CGPoint(x: p.x - row.minX, y: p.y - row.minY)) {
                if let reaction = e.reactions.first(where: { MessageLayout.Name.reaction + $0.key == name }) { reactors = .init(reaction: reaction); Haptics.snap(); return false }
            }
            Haptics.snap()
            var quiet = Transaction(); quiet.disablesAnimations = true
            // One photo of several: the one under the finger.
            let inside = CGPoint(x: p.x - row.minX, y: p.y - row.minY)
            if !line.photos.isEmpty, let (i, r) = Self.photo(in: layout, at: inside), line.photos.indices.contains(i), let f = onScreen(r, of: line) {
                withTransaction(quiet) { held = Held(line: line.only(i), layout: layout, lift: r, corners: .init(line.event?.content.caption == nil ? 19 : 16), frame: f, press: press) }
                return true
            }
            withTransaction(quiet) { held = Held(line: line, layout: layout, lift: lift.rect, corners: lift.corners, frame: frame, press: press) }
            return true
        }
        return false
    }

    private static func photo(in layout: RowLayout, at p: CGPoint) -> (Int, CGRect)? {
        for case .button(let name, let r, _) in layout.parts where name.hasPrefix(MessageLayout.Name.media + ":") && r.contains(p) { return Int(name.dropFirst(MessageLayout.Name.media.count + 1)).map { ($0, r) } }
        return nil
    }

    // MARK: Doing things

    private func swipes(_ line: MessageLine, _ side: ListSide) -> [SwipeAction] {
        guard prefs.swipeToReply, let e = line.event, e.canReply, side == (prefs.replyDirection == .left ? .trailing : .leading) else { return [] }
        let icon = UIImage(systemName: "arrowshape.turn.up.left.fill", withConfiguration: UIImage.SymbolConfiguration(pointSize: 40, weight: .semibold))?.withTintColor(UIColor(theme.accentFg), renderingMode: .alwaysOriginal)
        let drawn = icon.map { i in UIGraphicsImageRenderer(size: i.size).image { _ in i.draw(at: .zero) } }?.cgImage
        return [SwipeAction("Reply", icon: drawn, fill: UIColor(theme.accent).cgColor, ink: UIColor(theme.accentFg).cgColor, pulls: true) { buffer.reply(e) }]
    }

    private func react(_ line: MessageLine) {
        guard let e = line.event, e.eventId != nil else { return }
        // Double-tapping a photo would open it too: words only.
        switch e.content { case .image, .video, .sticker: return; default: break }
        let quick = reactions.first, has = e.reactions.contains { $0.key == quick && $0.mine }
        timeline.react(e, quick)
        Haptics.snap()
        guard !has, !reduceMotion, !quick.hasPrefix("mxc://"), let lift = layout(line)?.lift, let f = onScreen(lift.rect, of: line) else { return }
        burst = Burst(emoji: quick, at: CGPoint(x: e.isOwn ? f.minX : f.maxX, y: f.minY))
    }

    private func hit(_ line: MessageLine, _ hit: ListHit) {
        switch hit {
        case .link(let url): UIApplication.shared.open(url)
        case .mention: break
        case .button(MessageLayout.Name.run):
            if !expanded.insert(line.id).inserted { expanded.remove(line.id) }
            Haptics.selection()
        case .button(let name):
            guard let e = line.event else { return }
            if let i = Int(name.dropFirst(MessageLayout.Name.media.count + 1)), name.hasPrefix(MessageLayout.Name.media + ":"), line.photos.indices.contains(i) { return view(line.photos[i], line, name) }
            switch name {
            case MessageLayout.Name.quote: if let id = e.replyTo?.eventId { jump = id }
            case MessageLayout.Name.media: view(e, line)
            case MessageLayout.Name.link: if let url = line.link?.url { UIApplication.shared.open(url) }
            case MessageLayout.Name.thread: if let id = e.eventId { model.path.append(.thread(room: timeline.roomId, root: id)) }
            case MessageLayout.Name.retry: timeline.retry(e); Haptics.tap()
            case MessageLayout.Name.readers: readers = .init(id: line.id, who: line.latestOwn ? seenBy(line.id) : e.readBy)
            case MessageLayout.Name.file: open(e)
            default:
                guard name.hasPrefix(MessageLayout.Name.reaction) else { return }
                let key = String(name.dropFirst(MessageLayout.Name.reaction.count))
                // Of photos sent together, the one that has it.
                timeline.react(line.photos.first { $0.reactions.contains { $0.key == key && $0.mine } } ?? line.photos.first { $0.reactions.contains { $0.key == key } } ?? e, key); Haptics.tap()
            }
        case .row, .image: break
        }
    }

    /// Everyone who has read this message or one after it, with when, latest first.
    private func seenBy(_ id: String) -> [TReceipt] {
        guard let at = timeline.items.lastIndex(where: { $0.id == id }) else { return [] }
        var out: [String: TReceipt] = [:]
        for i in timeline.items[at...] {
            guard let e = i.event else { continue }
            for r in e.readBy { out[r.userId] = r }
            if !e.isOwn, out[e.senderId] == nil { out[e.senderId] = TReceipt(userId: e.senderId, date: e.date, name: e.senderName, avatar: e.senderAvatar) }
        }
        return out.values.sorted { ($0.date ?? .distantPast) > ($1.date ?? .distantPast) }
    }

    private func view(_ e: TEvent, _ line: MessageLine, _ part: String = MessageLayout.Name.media) {
        guard let item = ViewerItem.from(e, id: e.eventId ?? e.txnId ?? line.id) else { return }
        if let place = layout(line)?.parts.lazy.compactMap({ p in if case .button(let name, let r, _) = p, name == part { r } else { nil } }).first, let f = onScreen(place, of: line) { opening = (item.id, f) }
        // The place it grows from is laid out first.
        Task { onView(item) }
    }

    /// Fetches (and decrypts) a file, then shows it in Quick Look.
    private func open(_ e: TEvent) {
        let (media, name): (MediaRef, String)
        switch e.content {
        case .file(let m, let n, _, _): (media, name) = (m, n)
        case .audio(let m, let n, _, _): (media, name) = (m, n)
        default: return
        }
        let mimetype = UTType(filenameExtension: (name as NSString).pathExtension)?.preferredMIMEType ?? "application/octet-stream"
        Task {
            guard let f = await Media.shared.file(json: media.json, filename: name, mimetype: mimetype) else { toast("Couldn’t open \(name)", danger: true); return }
            file = f
            fileURL = f.url
        }
    }

    // MARK: What a held message offers

    private func actions(_ line: MessageLine) -> [HeldAction] {
        guard let e = line.event else { return [] }
        let sent = e.eventId != nil, words = e.content.words, gone = e.content == .redacted
        var out: [HeldAction] = []
        if e.canReply { out.append(.reply) }
        if !inThread, sent, !gone { out.append(.thread) }
        if words != nil { out.append(.copy) }
        if sent, !gone, e.content.canForward { out.append(.forward) }
        if e.editable, words != nil { out.append(.edit) }
        if words != nil { out.append(.select) }
        switch e.content {
        case .image: out += [.copyPhoto, .save]
        case .video: out.append(.save)
        default: break
        }
        if canPin, sent, !inThread, !gone { out.append(line.pinned ? .unpin : .pin) }
        if sent, !gone { out.append(.link) }
        if e.failed { out.append(.retry) }
        if e.isOwn, !gone { out.append(.delete) }
        return out
    }

    private func spokenMenu(_ line: MessageLine) -> [ListMenuItem] {
        guard line.event?.eventId != nil else { return actions(line).map { a in ListMenuItem(a.title) { perform(.action(a), line) } } }
        return reactions.list.filter { !$0.hasPrefix("mxc://") }.map { e in ListMenuItem("React \(e)") { perform(.react(e), line) } }
            + [ListMenuItem("More reactions") { perform(.more, line) }] + actions(line).map { a in ListMenuItem(a.title, destructive: a == .delete) { perform(.action(a), line) } }
    }

    private func perform(_ choice: HeldMessage.Choice, _ line: MessageLine) {
        // As it now is: it may have been edited, or gone out, while it was held.
        guard let e = list.row(line.id)?.event ?? line.event else { return }
        switch choice {
        case .none: break
        case .react(let key): timeline.react(e, key); Haptics.tap()
        case .more: reacting = e
        case .action(let a):
            switch a {
            case .reply: buffer.reply(e)
            case .thread: if let id = e.eventId { model.path.append(.thread(room: timeline.roomId, root: id)) }
            case .copy: UIPasteboard.general.string = e.content.words; Haptics.tap(); toast("Copied")
            case .select: handle.controller?.selectText(in: line.id)
            case .forward: forwarding = e
            case .edit: buffer.edit(e)
            case .copyPhoto: if case .image(let m, _, _, _) = e.content { Task { await PhotoLibrary.copy(json: m.json) } }
            case .save:
                switch e.content {
                case .image(let m, _, _, _): Task { await PhotoLibrary.save(json: m.json) }
                case .video(let m, _, _, let name): Task { await PhotoLibrary.saveVideo(json: m.json, filename: name) }
                default: break
                }
            case .pin: timeline.pin(e, true)
            case .unpin: timeline.pin(e, false)
            case .link:
                guard let id = e.eventId else { return }
                UIPasteboard.general.string = "https://matrix.to/#/\(timeline.roomId)/\(id)"; Haptics.tap(); toast("Link copied")
            case .retry: timeline.retry(e)
            case .delete: deleting = e
            }
        }
    }

    // MARK: Links

    private func missingLinks(_ now: [MessageLine]) -> [URL] {
        guard prefs.linkPreviews, room?.isEncrypted != true || prefs.linkPreviewsEncrypted else { return [] }
        return now.suffix(64).compactMap { l in
            guard l.link == nil, case .text(let body, _, .text) = l.event?.content, let url = LinkPreviews.firstLink(body), LinkPreviews.shared.cached(url) == nil else { return nil }
            return url
        }
    }

    private func fetchLinks(_ now: [MessageLine]) async {
        for url in missingLinks(now) {
            guard !Task.isCancelled else { return }
            if let info = await LinkPreviews.shared.fetch(url) { links[url] = info }
        }
    }

    static func name(of id: String, in timeline: TimelineModel) -> String {
        if id == timeline.me { return "You" }
        return timeline.items.lazy.compactMap(\.event).last { $0.senderId == id }?.displayName ?? shortName(id)
    }
}

/// The quick reaction leaping from a double-tapped message.
private struct EmojiBurst: View {
    let emoji: String
    @State private var go = false
    private struct Frame { var scale: CGFloat = 0.3; var y: CGFloat = 0; var opacity: Double = 0 }

    var body: some View {
        Text(emoji).font(.ui(size: 34))
            .keyframeAnimator(initialValue: Frame(), trigger: go) { view, f in view.scaleEffect(f.scale).offset(y: f.y).opacity(f.opacity) } keyframes: { _ in
                KeyframeTrack(\.scale) { SpringKeyframe(1.35, duration: 0.22, spring: .snappy); SpringKeyframe(1, duration: 0.18); LinearKeyframe(0.6, duration: 0.25) }
                KeyframeTrack(\.y) { SpringKeyframe(-30, duration: 0.3, spring: .snappy); LinearKeyframe(-46, duration: 0.35) }
                KeyframeTrack(\.opacity) { LinearKeyframe(1, duration: 0.05); LinearKeyframe(1, duration: 0.4); LinearKeyframe(0, duration: 0.2) }
            }
            .onAppear { go = true }
            .accessibilityHidden(true)
    }
}
