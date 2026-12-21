import PhotosUI
import SwiftUI
import UniformTypeIdentifiers

/// A room, or a thread in it: the header, the messages and the composer.
struct RoomScreen: View {
    let route: AppModel.Route
    let buffer: ChatDraft
    private var roomId: String { route.id }
    private var threadRoot: String? { route.threadID }

    init(route: AppModel.Route, cached: TimelineModel?, buffer: ChatDraft) {
        self.route = route
        self.buffer = buffer
        _timeline = State(initialValue: cached)
    }

    @Environment(\.scenePhase) private var phase
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(Prefs.self) private var prefs
    @Environment(Presences.self) private var presences
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var timeline: TimelineModel?
    @State private var showInfo = false
    @State private var searching = false
    @State private var showPinned = false
    @State private var viewing: Viewing?
    @State private var jump: String?
    /// A window of history around a message too far back to be loaded, shown in place of the chat
    /// until you go back to the present (as the web app does).
    @State private var around: TimelineModel?
    @Namespace private var media

    struct Viewing: Identifiable { let items: [MediaItem]; let start: String; var id: String { start } }

    private var draftKey: String { buffer.key }

    var body: some View {
        let room = rooms.summary(roomId)
        ZStack {
            if let timeline {
                let shown = around ?? timeline
                MessageList(timeline: shown, room: room, inThread: threadRoot != nil,
                            root: threadRoot.flatMap { id in
                                (model.openTimeline(room: roomId)?.items ?? []).lazy.compactMap(\.event).first { $0.eventId == id }
                                    ?? timeline.items.lazy.compactMap(\.event).first { $0.eventId == id }
                            },
                            readable: phase == .active && model.path.last == route && model.jumps[roomId] == nil
                                && !showInfo && !searching && !showPinned && viewing == nil,
                            media: media, jump: $jump,
                            buffer: buffer,
                            onFar: { await open(around: $0) }, onPresent: around == nil ? nil : { present() }) { item in
                    viewing = Viewing(items: shown.items.compactMap { i in i.event.flatMap { MediaItem.from($0, id: $0.eventId ?? $0.txnId ?? i.id) } }, start: item.id)
                }
                // A fresh list for the window, and again for the present: each opens on its own place.
                .id(around.map { "around:\($0.focus ?? "")" } ?? "live")
            } else {
                PatientSpinner().frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .safeAreaBar(edge: .top, spacing: 0) { header(room) }
        .safeAreaBar(edge: .bottom, spacing: 0) {
            if let timeline, room?.isInvite != true {
                Composer(timeline: timeline, route: route, buffer: buffer,
                         placeholder: threadRoot == nil ? "Message \(room?.name ?? "")" : "Reply in thread",
                         attachments: Binding(
                             get: { model.attachments[draftKey] ?? [] },
                             set: { model.attachments[draftKey] = $0.isEmpty ? nil : $0 }
                         ),
                         onSent: {
                             if let room = rooms.summary(roomId) { Suggestions.sent(to: room) }
                             // Sending while reading old history goes back to the present, to what you sent.
                             present()
                         }) { jump = $0 }
            }
        }
        .background(theme.main)
        .background(SwipeBack(anywhere: prefs.backFromAnywhere))
        // Under the header (its 44pt glass and 6pt below), not over the chat's name.
        .toasts(top: 50)
        .toolbar(.hidden, for: .navigationBar)
        .sheet(isPresented: $showInfo) { RoomInfoView(roomId: roomId).themedSheet() }
        .sheet(isPresented: $searching) { RoomSearch(roomId: roomId) { id in searching = false; jump = id }.themedSheet() }
        .sheet(isPresented: $showPinned) {
            PinnedView(roomId: roomId) { id in showPinned = false; jump = id }.themedSheet()
        }
        .fullScreenCover(item: $viewing) { v in
            MediaViewer(items: v.items, current: v.start)
                .navigationTransition(.zoom(sourceID: v.start, in: media))
        }
        .onAppear {
            takeSharedText()
            #if CHAT_BENCHMARK && targetEnvironment(simulator)
            TouchClock.shared.mark("room")
            #endif
        }
        .onChange(of: model.sharedText[draftKey]) { takeSharedText() }
        // A picture shared here is for a new message, not the one being edited.
        .onChange(of: model.attachments[draftKey]?.count ?? 0) { old, new in if new > old { stopEditing() } }
        // Opened by a notification, this can be up before the chats have loaded: again once this one has.
        .task(id: room != nil) {
            await model.session.awake()
            guard !Task.isCancelled else { return }
            let t = model.timeline(room: roomId, thread: threadRoot)
            timeline = t
            await t?.open()
            guard !Task.isCancelled else { return }
            // Returning from a thread or the media viewer also restores the search window.
            await around?.open()
            guard !Task.isCancelled else { return }
            // Opened at a message (a search result): go to it, however far back.
            if threadRoot == nil, let event = model.jumps.removeValue(forKey: roomId) { jump = event }
        }
        .onChange(of: model.jumps[roomId]) { _, event in
            guard threadRoot == nil, let event, timeline != nil else { return }
            model.jumps[roomId] = nil
            jump = event
        }
        .onChange(of: phase) { _, current in
            if current != .active { buffer.flush() }
        }
        .onDisappear {
            jump = nil
            around?.close()
            guard model.session.client != nil else { return }
            buffer.flush()
            timeline?.typing(false)
        }
    }

    /// Keep the current list until the requested message is ready. The new list takes
    /// over the same jump, so an older request can never replace a newer selection.
    private func open(around id: String) async {
        guard let client = model.session.client else { jump = nil; return }
        let t = TimelineModel(roomId: roomId, client: client, focus: id)
        await t.open()
        guard !Task.isCancelled, jump == id else { t.close(); return }
        guard !t.failed, t.items.contains(where: { $0.event?.eventId == id }) else {
            t.close()
            jump = nil
            toast("Couldn’t load that message", danger: true)
            return
        }
        around?.close()
        around = t
    }

    private func present() {
        jump = nil
        guard let t = around else { return }
        around = nil
        t.close()
    }

    private func stopEditing() {
        if buffer.editing != nil { buffer.cancel() }
    }

    private func takeSharedText() {
        guard let text = model.sharedText.removeValue(forKey: draftKey) else { return }
        stopEditing()
        buffer.text = buffer.text.isEmpty ? text : "\(buffer.text)\n\(text)"
    }

    private func header(_ room: RoomSummary?) -> some View {
        // Floating glass over the conversation, not a bar across it: the back button, the chat's
        // name and its pins each a piece of glass, merging as they move.
        GlassEffectContainer(spacing: 8) {
        HStack(spacing: 8) {
            Button { dismiss() } label: {
                Image(icon: "chevron-left").font(.system(size: 19, weight: .semibold)).frame(width: 44, height: 44).contentShape(.circle)
            }
            .buttonStyle(.plain)
            .glassEffect(.regular.interactive(), in: .circle)
            .accessibilityLabel("Back")
            Button { if threadRoot == nil { showInfo = true } } label: {
                // Its own width; a name too long for that runs to the margin, where it's cut. (Cut
                // text is only as wide as what's left of it, which left the pill short of the margin.)
                ViewThatFits(in: .horizontal) {
                    headerName(room).fixedSize(horizontal: true, vertical: false)
                    headerName(room).frame(maxWidth: .infinity, alignment: .leading)
                }
                .padding(.leading, 4).padding(.trailing, 16)
                .frame(minHeight: 44)
                .contentShape(.capsule)
            }
            .buttonStyle(.plain)
            .glassEffect(.regular.interactive(), in: .capsule)
            .accessibilityHint(threadRoot == nil ? "Shows the chat’s details" : "")
            .accessibilityIdentifier("room-info")
            // The free width is the pill's to grow into (a spacer beside it cost the row's 8pt gap).
            .frame(maxWidth: .infinity, alignment: .leading)
            if threadRoot == nil {
                Button { searching = true } label: {
                    Image(icon: "search").font(.system(size: 16, weight: .medium)).foregroundStyle(theme.muted)
                        .frame(width: 44, height: 44).contentShape(.circle)
                }
                .buttonStyle(.plain)
                .glassEffect(.regular.interactive(), in: .circle)
                .accessibilityLabel("Search")
            }
            if threadRoot == nil, let room, !room.pinned.isEmpty {
                Button { showPinned = true } label: {
                    Image(icon: "pin").font(.system(size: 16, weight: .medium)).foregroundStyle(theme.muted)
                        .frame(width: 44, height: 44).contentShape(.circle)
                }
                .buttonStyle(.plain)
                .glassEffect(.regular.interactive(), in: .circle)
                .accessibilityLabel(room.pinned.count > 1 ? "\(room.pinned.count) pinned messages" : "Pinned message")
                .transition(.scale(scale: 0.6).combined(with: .opacity))
            }
        }
        }
        .padding(.horizontal, Spacing.margin)
        .padding(.bottom, 6)
        // The conversation fades out under the status bar and the glass, in the theme's colour,
        // so they float over calm ground instead of over half a message.
        .background { Fade(color: theme.main, toward: .top).ignoresSafeArea(edges: .top).padding(.bottom, -Fade.tail) }
    }

    /// The chat's picture, name and what's happening in it, as the header's pill shows them.
    private func headerName(_ room: RoomSummary?) -> some View {
        HStack(spacing: 10) {
            if let room {
                Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 34, presenceOf: room.isDM && threadRoot == nil ? room.dmUserId : nil)
            }
            VStack(alignment: .leading, spacing: 1) {
                HStack(spacing: 4) {
                    Text(threadRoot == nil ? (room?.name ?? "") : "Thread")
                        .font(.ui(size: 16.5, weight: .semibold)).tracking(-0.2).lineLimit(1)
                    if room?.isEncrypted == true, threadRoot == nil {
                        Image(icon: "lock").font(.ui(size: 10)).foregroundStyle(theme.subtle)
                            .accessibilityLabel("Encrypted")
                    }
                }
                if let sub = subtitle(room) {
                    let typing = timeline?.typing.isEmpty == false
                    HStack(spacing: 5) {
                        if typing { TypingDots(color: theme.accent).transition(.opacity) }
                        Text(sub).font(.ui(size: 12.5)).foregroundStyle(typing ? theme.accent : theme.subtle).lineLimit(1)
                            .contentTransition(.opacity)
                    }
                    .animation(.easeOut(duration: 0.2), value: typing)
                }
            }
        }
    }

    private func subtitle(_ room: RoomSummary?) -> String? {
        if let t = timeline, !t.typing.isEmpty {
            let names = t.typing.prefix(2).map { id in MessageList.name(of: id, in: t) }
            return t.typing.count > 2 ? "Several people are typing…" : names.joined(separator: " and ") + (t.typing.count == 1 ? " is typing…" : " are typing…")
        }
        guard threadRoot == nil, let room else { return room?.name }
        if room.isDM {
            // In a conversation, whether they're around (the header's avatar keeps it fresh).
            switch room.dmUserId.flatMap({ presences.kind($0) }) {
            case .online: return "Online"
            case .away: return "Away"
            default: return nil
            }
        }
        return room.memberCount == 1 ? "1 member" : "\(room.memberCount) members"
    }
}

private struct TimelineCell<Message: View>: View {
    let row: TimelineRow
    let items: [TItem]
    let config: RowConfig
    @Binding var expanded: Bool
    @ViewBuilder let message: (TEvent) -> Message
    @Environment(\.theme) private var theme

    var body: some View {
        if let indices = row.run {
            NoticeRun(run: indices.compactMap { items[$0].event }, expanded: $expanded, rows: config.layout == .rows)
        } else {
            switch items[row.index].kind {
            case .event(let event): message(event)
            case .start: Color.clear.frame(height: 0).accessibilityHidden(true)
            case .day(let date):
                Text(Format.day(date))
                    .font(.ui(size: 12, weight: .semibold)).foregroundStyle(theme.subtle)
                    .padding(.horizontal, 10).frame(minHeight: 24).background(theme.sunken, in: .capsule)
                    .padding(.top, 18).padding(.bottom, 6).accessibilityAddTraits(.isHeader)
            case .readMarker:
                HStack(spacing: 8) {
                    Rectangle().fill(theme.accent.opacity(0.5)).frame(height: 1)
                    Text("New").font(.ui(size: 11, weight: .semibold)).foregroundStyle(theme.accent)
                }
                .padding(.horizontal, Spacing.margin).padding(.vertical, 8)
            }
        }
    }
}

/// The messages, newest at the bottom; older ones load as you scroll up.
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
    let onView: (MediaItem) -> Void

    @Environment(AppModel.self) private var model
    @Environment(Appearance.self) private var appearance
    @Environment(Prefs.self) private var prefs
    @Environment(\.theme) private var theme
    @State private var nearBottom = true
    @State private var atEndOfContent = false
    @State private var returningToLatest = false
    private struct Destination: Equatable {
        let event: String
        let row: String
        let request = UUID()
    }
    @State private var position = ScrollPosition(idType: String.self)
    @State private var destination: Destination?
    @State private var revealed: String?
    @State private var landed: UUID?
    @State private var highlighted: String?
    // Keep the full set out of view invalidation. The body only depends
    // on the edge transitions, not the identities passing by on every fling.
    private final class VisibleRows { var ids: Set<String> = [] }
    @State private var visibleRows = VisibleRows()
    @State private var edges = HistoryEdges()
    @State private var dragging = false
    @State private var reacting: TEvent?
    @State private var deleting: TEvent?
    /// Messages that arrived while scrolled up.
    @State private var unseen = 0
    /// Runs of room changes opened out to show each one.
    @State private var expandedRuns: Set<String> = []
    @State private var canPin = false
    @Environment(Rooms.self) private var rooms
    @Environment(Reactions.self) private var reactions

    private var config: RowConfig {
        RowConfig(layout: appearance.layout, swipeToReply: prefs.swipeToReply, replyDirection: prefs.replyDirection,
                  doubleTap: prefs.doubleTapToReact, reactions: reactions.list,
                  linkPreviews: prefs.linkPreviews && (room?.isEncrypted != true || prefs.linkPreviewsEncrypted),
                  canPin: canPin)
    }

    private func message(_ event: TEvent, row: TimelineRow, config: RowConfig) -> some View {
        let pinned = event.eventId.map { room?.pinned.contains($0) == true } ?? false
        return MessageRow(event: event, grouped: row.grouped, tail: row.tail, isDM: room?.isDM == true,
                          inThread: inThread, highlighted: event.eventId != nil && highlighted == event.eventId,
                          pinned: pinned, config: config, media: media,
                          onReact: { timeline.react(event, $0) },
                          onReply: { buffer.reply(event) }, onEdit: { buffer.edit(event) },
                          onDelete: { deleting = event }, onRetry: { timeline.retry(event) },
                          onPin: { timeline.pin(event, !pinned) },
                          nameOf: { Self.name(of: $0, in: timeline) },
                          onThread: {
                              if let root = event.eventId { model.path.append(.thread(room: timeline.roomId, root: root)) }
                          },
                          onView: onView, onJump: { jump = $0 }, onMoreReactions: { reacting = event })
            .equatable()
    }

    var body: some View {
        let items = timeline.items
        let rows = timeline.rows(deleted: prefs.showDeleted, updates: prefs.showUpdates, excluding: root?.eventId, reveal: jump ?? revealed)
        let config = config
        // Don't page from the provisional top of a new history window.
        // Once the jump lands, the visible IDs decide which edge needs data.
        let canPage = timeline.ready && jump == nil
        let canRead = readable && canPage && onPresent == nil && destination == nil
            && !dragging && !returningToLatest && nearBottom && atEndOfContent
        let receipt = canRead ? items.last?.id : nil
        let older = canPage && !timeline.atStart && (edges.older || rows.count <= 16)
        let newer = canPage && !timeline.atEnd && (edges.newer || rows.count <= 16)
        ScrollView {
            LazyVStack(spacing: 0) {
                if let root, let rootID = root.eventId {
                    threadRoot(root, config: config)
                        .id(rootID)
                        .background { landingProbe(rootID) }
                }
                ForEach(rows) { row in
                    // One lazy child per logical row. The row and item snapshots belong to
                    // the same frame even if the next sync arrives before this view mounts.
                    TimelineCell(row: row, items: items, config: config,
                                 expanded: Binding(get: { expandedRuns.contains(row.id) }, set: {
                                     if $0 { expandedRuns.insert(row.id) } else { expandedRuns.remove(row.id) }
                                 })) { event in
                        message(event, row: row, config: config)
                    }
                    .background {
                        landingProbe(row.id)
                        if returningToLatest, row.id == rows.last?.id {
                            Color.clear.onAppear {
                                guard returningToLatest else { return }
                                returningToLatest = false
                                position.scrollTo(edge: .bottom)
                            }
                        }
                    }
                }
            }
            .scrollTargetLayout()
            .padding(.bottom, 8)
        }
        // Loading spinners float over the conversation rather than being rows in it: a row that
        // comes and goes changes the content's height under your finger, and the list jumps.
        // Who's typing is said in the header, so nothing here moves when someone starts or stops.
        .overlay(alignment: .top) {
            if timeline.paginating {
                ProgressView().controlSize(.small).padding(10).glassEffect(.regular, in: .circle).padding(.top, 8)
                    .transition(.opacity)
            }
        }
        // Until there's something to show: an empty chat right after launch is still loading, not empty.
        .overlay { if !timeline.atStart && !timeline.items.contains(where: { $0.event != nil }) { PatientSpinner() } }
        .scrollPosition($position)
        // Tapping the conversation puts the keyboard away.
        .simultaneousGesture(TapGesture().onEnded { UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder), to: nil, from: nil, for: nil) })
        .defaultScrollAnchor(onPresent == nil ? .bottom : .center, for: .initialOffset)
        .defaultScrollAnchor(.bottom, for: .alignment)
        .defaultScrollAnchor(onPresent == nil && nearBottom && !dragging && destination == nil && jump == nil ? .bottom : nil, for: .sizeChanges)
        .scrollDismissesKeyboard(.interactively)
        #if CHAT_BENCHMARK && targetEnvironment(simulator)
        .onChange(of: rows.isEmpty, initial: true) { _, empty in
            if !empty { TouchClock.shared.mark("messages") }
        }
        #endif
        // Visibility callbacks can describe an earlier layout while a lazy
        // stack estimates the heights of newly inserted rows. Only a scroll
        // or an explicit jump should release the bottom anchor.
        .onScrollGeometryChange(for: Bool.self) { geometry in
            geometry.containerSize.height > 0 &&
                geometry.contentSize.height + geometry.contentInsets.bottom - geometry.visibleRect.maxY <= 8
        } action: { _, atEnd in
            atEndOfContent = atEnd
            if atEnd, jump == nil, destination == nil {
                nearBottom = true
                unseen = 0
            } else if dragging && !atEnd {
                nearBottom = false
            }
        }
        .task(id: receipt) {
            guard let receipt else { return }
            // Coalesce bursts and cancel a pending receipt on navigation,
            // backgrounding or a scroll back into history.
            do { try await Task.sleep(for: .milliseconds(256)) } catch { return }
            guard !Task.isCancelled, timeline.items.last?.id == receipt else { return }
            timeline.markRead(whole: true)
        }
        .onScrollPhaseChange { _, phase in
            dragging = phase == .interacting || phase == .decelerating
            if phase == .interacting {
                // A finger takes priority over an outstanding network response
                // or layout correction. Keep a revealed update in the list.
                returningToLatest = false
                destination = nil
                jump = nil
                highlighted = nil
            }
        }
        .onScrollTargetVisibilityChange(idType: String.self, threshold: 0.01) { visible in
            visibleRows.ids = Set(visible)
            checkEdges(rows)
        }
        .onChange(of: rows.count) { _, _ in
            // Prepending a page can leave the very same IDs on screen.
            checkEdges(rows)
            if let target = destination, !dragging {
                position.scrollTo(id: target.row, anchor: .center)
            }
        }
        .task(id: older ? timeline.olderRevision : nil) {
            if older { await timeline.page(forward: false) }
        }
        .task(id: newer ? timeline.newerRevision : nil) {
            if newer { await timeline.page(forward: true) }
        }
        .task(id: destination?.request) {
            guard let target = destination else { return }
            // Reissue an off-screen request only until a measured row appears.
            // Layout and pagination can supersede the first scroll command.
            for wait in [0, 80, 200, 500, 1000] {
                if wait > 0 { try? await Task.sleep(for: .milliseconds(wait)) }
                guard !Task.isCancelled, destination == target else { return }
                position.scrollTo(id: target.row, anchor: .center)
            }
            do { try await Task.sleep(for: .seconds(1)) } catch { return }
            if destination == target, jump == target.event {
                destination = nil
                jump = nil
                toast("Couldn’t load that message", danger: true)
            }
        }
        .task(id: landed) {
            guard landed != nil else { return }
            do { try await Task.sleep(for: .seconds(1.4)) } catch { return }
            highlighted = nil
        }
        .onChange(of: timeline.items.last?.id) { previous, _ in
            // Prepending history increases the count without adding unread
            // messages. Count only arrivals after the last displayed ID.
            guard timeline.ready, !nearBottom, jump == nil, onPresent == nil else { return }
            if let event = timeline.items.last?.event, event.isOwn, event.sending {
                latest()
            } else if let previous, let index = timeline.items.lastIndex(where: { $0.id == previous }) {
                let incoming = timeline.items[(index + 1)...].filter { $0.event.map { !$0.isOwn && !$0.content.isEvent } ?? false }
                unseen += incoming.count
            }
        }
        // A new selection, returning to the present or leaving the screen cancels
        // both the wait for the live list and any outstanding context request.
        .task(id: jump) { [jump] in
            guard let jump else { return }
            await Task.yield()
            await go(to: jump)
        }
        // Pin is offered only where you're allowed to pin.
        .task(id: timeline.roomId) { canPin = (try? await model.session.client?.call("permissions", timeline.roomId, as: Wire.Permissions.self))?.canPin ?? false }
        .confirmationDialog("Delete this message?", isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } }), titleVisibility: .visible) {
            Button("Delete for everyone", role: .destructive) {
                if let e = deleting { timeline.delete(e); Haptics.success() }
                deleting = nil
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("It’s removed for everyone in the chat. This can’t be undone.")
        }
        .sheet(isPresented: Binding(get: { reacting != nil }, set: { if !$0 { reacting = nil } })) {
            EmojiPicker(roomId: timeline.roomId) { emoji in if let e = reacting { timeline.react(e, emoji) } }.themedSheet()
        }
        .safeAreaInset(edge: .bottom, spacing: 0) {
            if let onPresent {
                // Reading old history: the way back to the chat as it is now.
                Button { onPresent(); Haptics.tap() } label: {
                    Label("Jump to present", icon: "arrow-down")
                        .font(.ui(size: 15, weight: .medium))
                        .padding(.leading, 14).padding(.trailing, 16)
                        .frame(height: 44)
                        .glassEffect(.regular.interactive(), in: .capsule)
                }
                .buttonStyle(.plain)
                .padding(.horizontal, Spacing.margin)
                .padding(.vertical, 6)
                .frame(maxWidth: .infinity, alignment: .trailing)
                .background { Fade(color: theme.main, toward: .bottom).padding(.vertical, -Fade.tail) }
            }
        }
        .overlay(alignment: .bottomTrailing) {
            if onPresent == nil, !nearBottom {
                Button { latest(); Haptics.tap() } label: {
                    Image(icon: "chevron-down").font(.system(size: 16, weight: .semibold))
                        .frame(width: 44, height: 44)
                        .glassEffect(.regular.interactive(), in: .circle)
                        .overlay(alignment: .top) {
                            if unseen > 0 {
                                Text(unseen > 99 ? "99+" : "\(unseen)").font(.ui(size: 11, weight: .bold).monospacedDigit())
                                    .contentTransition(.numericText(value: Double(unseen)))
                                    .padding(.horizontal, 5).frame(minWidth: 20, minHeight: 20)
                                    .background(theme.accent, in: .capsule).foregroundStyle(theme.accentFg)
                                    .offset(y: -8)
                                    .transition(.scale)
                            }
                        }
                }
                .buttonStyle(.plain)
                .padding(Spacing.margin)
                .accessibilityLabel(unseen == 1 ? "1 new message" : unseen > 0 ? "\(unseen) new messages" : "Jump to the latest")
                .transition(.scale(scale: 0.6).combined(with: .opacity))
            }
        }
    }

    private func threadRoot(_ e: TEvent, config: RowConfig) -> some View {
        VStack(spacing: 0) {
            MessageRow(event: e, grouped: false, tail: true, isDM: room?.isDM == true, inThread: true, highlighted: false,
                       config: config, media: media, onReact: { _ in }, onReply: {}, onEdit: {}, onDelete: {}, onRetry: {}, onThread: {},
                       onView: onView, onJump: { _ in }, onMoreReactions: {})
                .allowsHitTesting(false)
            HStack(spacing: 10) {
                Rectangle().fill(theme.line).frame(height: 1)
                Text(e.threadCount == 0 ? "No replies yet" : e.threadCount == 1 ? "1 reply" : "\(e.threadCount) replies").font(.ui(size: 12, weight: .semibold)).foregroundStyle(theme.subtle).fixedSize()
                Rectangle().fill(theme.line).frame(height: 1)
            }
            .padding(.horizontal, Spacing.margin).padding(.top, 14)
        }
    }

    /// Scroll to a loaded message, or open a window around it.
    private func go(to eventId: String) async {
        guard !Task.isCancelled, jump == eventId else { return }
        highlighted = nil
        returningToLatest = false
        destination = nil
        let found = await timeline.itemForJump(eventId, thread: inThread)
        guard !Task.isCancelled, jump == eventId else { return }
        guard let item = found else {
            if inThread || timeline.focus == eventId {
                jump = nil
                toast("Couldn’t load that message", danger: true)
            } else {
                await onFar(eventId)
            }
            return
        }
        revealed = eventId
        destination = Destination(event: eventId, row: root?.eventId == eventId ? eventId : item.id)
        nearBottom = false
    }

    private func checkEdges(_ rows: [TimelineRow]) {
        let next = HistoryEdges(rows: rows, visible: visibleRows.ids)
        if edges != next { edges = next }
    }

    private func latest() {
        destination = nil
        jump = nil
        highlighted = nil
        unseen = 0
        // Find the final row first. Once it's mounted, align the measured
        // content edge so estimated offscreen heights can't shorten the jump.
        nearBottom = true
        let rows = timeline.rows(deleted: prefs.showDeleted, updates: prefs.showUpdates, excluding: root?.eventId, reveal: revealed)
        returningToLatest = !rows.isEmpty
        if let last = rows.last { position.scrollTo(id: last.id, anchor: .bottom) }
        else { position.scrollTo(edge: .bottom) }
    }

    // Only the selected row reads geometry. Use the scroll container in
    // row-local coordinates, independent of heights estimated off screen.
    @ViewBuilder private func landingProbe(_ row: String) -> some View {
        if let target = destination, target.row == row {
            Color.clear
                .id(target.request)
                .onGeometryChange(for: Bool.self) { proxy in
                    guard let viewport = proxy.bounds(of: .scrollView), viewport.height > 0,
                          proxy.size.height > 0 else { return false }
                    return viewport.minY < proxy.size.height && viewport.maxY > 0
                } action: { visible in
                    guard visible, target == destination, !dragging else { return }
                    // The first and last rows can't always be centred. Retire the
                    // request before aligning once, so layout can't reissue it.
                    destination = nil
                    position.scrollTo(id: row, anchor: .center)
                    landed = target.request
                    highlighted = target.event
                    if jump == target.event { jump = nil }
                    if atEndOfContent && edges.latest { nearBottom = true }
                    Haptics.tap()
                }
        }
    }

    static func name(of id: String, in timeline: TimelineModel) -> String {
        if id == timeline.me { return "You" }
        return timeline.items.lazy.compactMap(\.event).last { $0.senderId == id }?.displayName ?? shortName(id)
    }
}

/// Three small dots breathing in a wave, beside "… is typing" in the header.
struct TypingDots: View {
    var color: Color
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    var body: some View {
        TimelineView(.animation(minimumInterval: 1 / 30, paused: reduceMotion)) { ctx in
            let t = ctx.date.timeIntervalSinceReferenceDate
            HStack(spacing: 2.5) {
                ForEach(0..<3) { i in
                    let wave = reduceMotion ? 0.6 : max(0, sin((t * 5) - Double(i) * 0.8))
                    Circle().fill(color).frame(width: 4, height: 4).opacity(0.35 + 0.65 * wave)
                }
            }
        }
        .accessibilityHidden(true)
    }
}

/// Writing a message: a floating pill with photos on the left, and emoji and send on the right.
struct Composer: View {
    /// The card's two columns: the + (and the bar beside what you're replying to) centred on the
    /// first, words starting on the second.
    static let iconColumn: CGFloat = 22
    static let textColumn: CGFloat = 44 + 4
    let timeline: TimelineModel
    let route: AppModel.Route
    @Bindable var buffer: ChatDraft
    let placeholder: String
    @Environment(AppModel.self) private var model
    private var editing: TEvent? { buffer.editing }
    private var replying: TEvent? { buffer.replying }
    private var draft: String { buffer.text }
    @Binding var attachments: [Attachment]
    /// A message went out (not an edit).
    var onSent: () -> Void
    let onJump: (String) -> Void

    @Environment(\.theme) private var theme
    @State private var focused = false
    @State private var field = MessageField.Proxy()
    @State private var photos: [PhotosPickerItem] = []
    @State private var pickingPhotos = false
    @State private var pickingFiles = false
    @State private var pickingEmoji = false
    @Environment(Session.self) private var session
    @Environment(Rooms.self) private var rooms
    @State private var typingSent = Date.distantPast
    /// Photos and files still being read: sending waits for them.
    @State private var loading = 0
    /// The attachment opened to see what it is and how it goes (AttachmentInfo).
    @State private var inspecting: UUID?

    private var canSend: Bool {
        let written = !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        return editing != nil ? written : loading == 0 && (written || !attachments.isEmpty)
    }

    var body: some View {
        // One card: what you're replying to or editing on top, then the field.
        VStack(spacing: 0) {
            if let e = replying ?? editing {
                HStack(spacing: Self.textColumn - Self.iconColumn - 1.5) {
                    Capsule().fill(theme.accent).frame(width: 3, height: 30)
                    Button { if let id = e.eventId { onJump(id) } } label: {
                        VStack(alignment: .leading, spacing: 1) {
                            Text(editing != nil ? "Editing" : e.isOwn ? "Replying to yourself" : "Replying to \(e.displayName)").font(.ui(size: 13, weight: .semibold)).foregroundStyle(theme.accent)
                            Text(Convert.preview(e.content)).font(.ui(size: 13)).foregroundStyle(theme.subtle).lineLimit(1)
                        }
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    // The photo, video or sticker you're replying to, as well as its caption.
                    if editing == nil, let still = e.content.still { StillThumb(still: still, size: 34, corner: 7) }
                    Button { cancel() } label: {
                        Image(icon: "x").font(.system(size: 12, weight: .bold)).foregroundStyle(theme.subtle)
                            .frame(width: 28, height: 28).background(theme.sunken, in: .circle)
                            .frame(width: 44, height: 44).contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(editing != nil ? "Stop editing" : "Cancel reply")
                }
                .padding(.leading, Self.iconColumn - 1.5).padding(.top, 2)
                // As the system's separators: from the words to the edge.
                .overlay(alignment: .bottom) { theme.line.frame(height: 0.5).padding(.leading, Self.textColumn) }
                // Slides up out of the field, as if the message behind it were lifted in.
                .transition(.move(edge: .bottom).combined(with: .opacity))
            }
            if editing == nil, !attachments.isEmpty || loading > 0 { tray.transition(.move(edge: .bottom).combined(with: .opacity)) }
            HStack(alignment: .bottom, spacing: Self.textColumn - 44) {
                let muted = theme.muted
                Menu {
                    Group {
                        Button("Photos", icon: "images") { pickingPhotos = true }
                        Button("Files", icon: "folder") { pickingFiles = true }
                    }
                    .tint(theme.fg)
                } label: {
                    Image(icon: "plus").font(.system(size: 18, weight: .medium))
                        .frame(width: 36, height: 36)
                        .foregroundStyle(muted)
                        .frame(width: 44, height: 44)
                        .contentShape(.rect)
                }
                .menuOrder(.fixed)
                .accessibilityLabel("Attach")
                MessageField(placeholder: placeholder, text: $buffer.text, focused: $focused, emotes: emotes, proxy: field)
                    .accessibilityIdentifier("composer")
                    .padding(.vertical, 11)
                    .onChange(of: draft) { _, text in
                        guard !text.isEmpty, Date.now.timeIntervalSince(typingSent) > 4 else { return }
                        typingSent = .now
                        timeline.typing(true)
                    }
                Button {
                    pickingEmoji = true
                } label: {
                    Image(icon: "smile").font(.system(size: 18.5)).foregroundStyle(muted)
                        .frame(width: 44, height: 44)
                        .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .accessibilityLabel("Emoji")
                if canSend {
                    Button(action: send) {
                        Image(icon: editing != nil ? "check" : "arrow-up")
                            .font(.system(size: 16, weight: .bold))
                            .contentTransition(.symbolEffect(.replace))
                            .frame(width: 36, height: 36)
                            .foregroundStyle(theme.accentFg)
                            .glassEffect(.regular.tint(theme.accent).interactive(), in: .circle)
                            .frame(width: 44, height: 44)
                            .contentShape(.rect)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(editing != nil ? "Save" : "Send")
                    .transition(.scale(scale: 0.5).combined(with: .opacity))
                }
            }
        }
        .clipShape(.rect(cornerRadius: 22, style: .continuous))
        // Glass the conversation scrolls beneath; it gives a little under your finger.
        .glassEffect(.regular.interactive(), in: .rect(cornerRadius: 22, style: .continuous))
        .padding(.horizontal, Spacing.margin)
        // Room to breathe above the keyboard.
        .padding(.bottom, 8)
        .background { Fade(color: theme.main, toward: .bottom).ignoresSafeArea(edges: .bottom).padding(.top, -Fade.tail) }
        .padding(.top, 4)
        .animation(.snappy(duration: 0.2), value: canSend)
        .animation(.snappy(duration: 0.2), value: replying?.eventId)
        .animation(.snappy(duration: 0.2), value: attachments.map(\.id))
        .animation(.snappy(duration: 0.2), value: loading)
        .animation(.snappy(duration: 0.2), value: editing?.eventId)
        .onChange(of: editing?.eventId) { _, id in if id != nil { focused = true } }
        .onChange(of: replying?.eventId) { _, id in if id != nil { focused = true; Haptics.tap() } }
        .task(id: timeline.roomId) { await Emotes.shared.load(session.client, room: timeline.roomId) }
        .sheet(isPresented: $pickingEmoji, onDismiss: { focused = true }) {
            EmojiPicker(roomId: timeline.roomId,
                        // A message being edited can't become a sticker.
                        onSticker: editing == nil ? { sendPick(.sticker($0)) } : nil,
                        onGif: editing == nil ? { sendPick(.gif($0)) } : nil,
                        onCustom: { buffer.emoji[$0.shortcode] = $0.url; field.insert(":\($0.shortcode):", emote: $0.url) },
                        onPick: { field.insert($0) })
                .themedSheet()
        }
        .photosPicker(isPresented: $pickingPhotos, selection: $photos, maxSelectionCount: 10, matching: .any(of: [.images, .videos]))
        .fileImporter(isPresented: $pickingFiles, allowedContentTypes: [.item], allowsMultipleSelection: true) { result in
            guard case .success(let urls) = result else { return }
            loading += urls.count
            focused = true
            Task {
                for url in urls {
                    let scoped = url.startAccessingSecurityScopedResource()
                    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                    if let a = await Attachment.file(url) { attachments.append(a) }
                    else { toast("Couldn’t read \(url.lastPathComponent)", danger: true) }
                    loading -= 1
                }
            }
        }
        .onChange(of: photos) { _, items in
            guard !items.isEmpty else { return }
            photos = []
            loading += items.count
            focused = true
            Task {
                for item in items {
                    if item.supportedContentTypes.contains(where: { $0.conforms(to: .movie) }) {
                        if let movie = try? await item.loadTransferable(type: Movie.self), let a = await Attachment.file(movie.url, movie: movie) { attachments.append(a) }
                        else { toast("Couldn’t read that video", danger: true) }
                    } else if let data = try? await item.loadTransferable(type: Data.self), let a = await Attachment.image(data) { attachments.append(a) }
                    else { toast("Couldn’t read that photo", danger: true) }
                    loading -= 1
                }
            }
        }
    }

    /// The photos and files that go with the message.
    private var tray: some View {
        trayRow
            .sheet(isPresented: Binding(get: { inspecting != nil }, set: { if !$0 { inspecting = nil } })) {
                if let i = attachments.firstIndex(where: { $0.id == inspecting }) {
                    AttachmentInfo(attachment: $attachments[i]).themedSheet().presentationDragIndicator(.visible)
                }
            }
    }

    private var trayRow: some View {
        ScrollView(.horizontal) {
            HStack(spacing: 8) {
                ForEach(attachments) { a in tile(a) }
                ForEach(0..<loading, id: \.self) { _ in
                    ProgressView().controlSize(.small).frame(width: 72, height: 72)
                        .background(theme.sunken, in: .rect(cornerRadius: 14, style: .continuous))
                }
            }
            // Concentric with the card: its corners (22) less the tiles' (14).
            .padding(.horizontal, 8).padding(.top, 8).padding(.bottom, 2)
        }
        .scrollIndicators(.hidden)
        .scrollBounceBehavior(.basedOnSize, axes: .horizontal)
    }

    private func tile(_ a: Attachment) -> some View {
        Group {
            if let preview = a.preview {
                Image(uiImage: preview).resizable().aspectRatio(contentMode: .fill)
                    .frame(width: 72, height: 72)
                    .overlay { if a.kind == .video { PlayMark(size: 30) } }
            } else {
                HStack(spacing: 8) {
                    Image(icon: MessageRow.fileIcon(a.filename)).font(.system(size: 17)).foregroundStyle(theme.muted)
                    VStack(alignment: .leading, spacing: 1) {
                        Text(a.filename).font(.ui(size: 13, weight: .medium)).lineLimit(1).truncationMode(.middle)
                        Text(ByteCountFormatter.string(fromByteCount: Int64(a.data.count), countStyle: .file)).font(.ui(size: 12)).foregroundStyle(theme.subtle)
                    }
                }
                .padding(.leading, 12).padding(.trailing, 32)
                .frame(maxWidth: 220).frame(height: 72)
                .background(theme.sunken)
            }
        }
        .clipShape(.rect(cornerRadius: 14, style: .continuous))
        // Sent as it was picked: said on it, as the web's tile does.
        .overlay(alignment: .bottomLeading) {
            if a.sendOriginal, a.original != nil {
                Text("Original").font(.ui(size: 10.5, weight: .semibold)).foregroundStyle(.white)
                    .padding(.horizontal, 6).frame(height: 16).background(.black.opacity(0.6), in: .capsule).padding(4)
            }
        }
        .contentShape(.rect)
        .onTapGesture { inspecting = a.id }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(a.kind == .image ? "Photo" : a.kind == .video ? "Video" : a.filename)
        .accessibilityAddTraits(.isButton)
        .accessibilityHint("Shows what it is and how it’s sent")
        .accessibilityAction { inspecting = a.id }
        .overlay(alignment: .topTrailing) {
            // Its 44pt reaches out past the tile's corner, not over its middle: inside, it covered
            // the centre, and a tap meant to open the photo took it away.
            Button { attachments.removeAll { $0.id == a.id }; Haptics.tap() } label: {
                Image(icon: "x").font(.system(size: 10, weight: .bold)).foregroundStyle(theme.main)
                    .frame(width: 22, height: 22).background(theme.fg, in: .circle)
                    .padding(.top, 5 + 8).padding(.trailing, 5 + 12)
                    .frame(width: 44, height: 44, alignment: .topTrailing)
                    .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .offset(x: 12, y: -8)
            .accessibilityLabel("Remove \(a.filename)")
        }
        .transition(.scale(scale: 0.8).combined(with: .opacity))
    }

    private var emotes: [String: String] {
        Emotes.shared.named(in: draft, room: timeline.roomId)
            .merging(buffer.emoji.filter { draft.contains(":\($0.key):") }) { _, mine in mine }
    }

    private func cancel() {
        buffer.cancel()
        Haptics.tap()
    }

    /// A sticker or GIF goes at once, as the reply if one is open; a failure puts the reply back.
    private func sendPick(_ pick: TimelineModel.Pick) {
        let reply = buffer.replying
        if reply != nil { buffer.cancel() }
        timeline.sendPick(pick, replyTo: reply) { [buffer] in
            if let reply, buffer.replying == nil, buffer.editing == nil { buffer.reply(reply) }
        }
        onSent()
    }

    private func send() {
        guard canSend else { return }
        let text = buffer.text, named = emotes
        if let event = buffer.editing {
            timeline.edit(event, to: text, emotes: named)
            buffer.cancel()
        } else {
            let files = attachments, reply = buffer.replying
            let owner = session.client
            buffer.clearSent()
            attachments = []
            buffer.flush()
            timeline.send(text, emotes: named, attachments: files, replyTo: reply) { [weak model, weak owner, route] text, left in
                guard let owner, let model, model.session.client === owner else { return }
                let destination = model.draft(for: route)
                destination.restore(text, emoji: named, reply: left.count == files.count ? reply : nil)
                if !left.isEmpty { model.attachments[destination.key, default: []].insert(contentsOf: left, at: 0) }
                destination.flush()
            }
            onSent()
        }
        timeline.typing(false)
        Haptics.tap()
    }
}

/// A room's pinned messages, newest first; tapping one shows it in the chat.
struct PinnedView: View {
    let roomId: String
    let onPick: (String) -> Void
    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @State private var timeline: TimelineModel?

    var body: some View {
        let events = (timeline?.items ?? []).compactMap(\.event).reversed()
        NavigationStack {
            ScrollView {
                LazyVStack(spacing: 8) {
                    ForEach(Array(events), id: \.eventId) { e in
                        Button { if let id = e.eventId { onPick(id) } } label: {
                            HStack(alignment: .top, spacing: 12) {
                                Avatar(url: e.senderAvatar, name: e.displayName, id: e.senderId, size: 34)
                                VStack(alignment: .leading, spacing: 3) {
                                    HStack(alignment: .firstTextBaseline) {
                                        Text(e.displayName).font(.ui(size: 15, weight: .semibold)).lineLimit(1)
                                        Spacer(minLength: 8)
                                        Text(Format.listTime(e.date)).font(.ui(size: 12, weight: .medium).monospacedDigit()).foregroundStyle(theme.subtle)
                                    }
                                    PinnedContent(event: e)
                                }
                            }
                            .padding(14)
                            .background(theme.sunken, in: .rect(cornerRadius: Spacing.corner, style: .continuous))
                            .contentShape(.rect)
                        }
                        .buttonStyle(PressScale())
                        .contentShape(.contextMenuPreview, .rect(cornerRadius: Spacing.corner, style: .continuous))
                        .contextMenu {
                            Group {
                                Button("Show in chat", icon: "message-square-text") { if let id = e.eventId { onPick(id) } }
                                Button("Unpin", icon: "pin-off") { timeline?.pin(e, false) }
                            }
                            .tint(theme.fg)
                        }
                        .accessibilityHint("Shows it in the chat")
                    }
                    if timeline?.ready != true { PatientSpinner().padding(.top, 40) }
                    else if events.isEmpty { EmptyState(icon: "pin", title: "Nothing pinned") }
                }
                .padding(.horizontal, Spacing.margin)
                .padding(.bottom, 24)
            }
            .background(theme.main)
            .navigationTitle(events.count > 1 ? "\(events.count) pinned messages" : "Pinned")
            .navigationBarTitleDisplayMode(.inline)
        }
        .toasts()
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
        .task {
            guard let client = model.session.client else { return }
            let t = TimelineModel(roomId: roomId, client: client, pinned: true)
            timeline = t
            await t.open()
        }
        .onDisappear { timeline?.close() }
    }
}

/// A pinned message as itself, in its card: the words styled as in the chat, a photo or video
/// as a picture across the card, a sticker, or a file, voice message, place or poll with its icon.
private struct PinnedContent: View {
    let event: TEvent
    @Environment(\.theme) private var theme

    var body: some View {
        switch event.content {
        case .text(let body, let html, let kind):
            words(body: body, html: html, emote: kind == .emote)
        case .image(let media, let thumb, let caption, _), .video(let media, let thumb, let caption, _):
            VStack(alignment: .leading, spacing: 8) {
                picture(media: media, thumb: thumb)
                if let caption { words(body: caption.body, html: caption.html, lines: 3) }
            }
            .padding(.top, 4)
        case .sticker(let media, let body):
            RemoteImage(json: media.json, size: 120, fit: true) { theme.raised.clipShape(.rect(cornerRadius: 14, style: .continuous)) }
                .frame(width: 120, height: 120)
                .padding(.top, 4)
                .accessibilityLabel("Sticker: \(body)")
        case .file(_, let filename, let size, let caption):
            attachment(icon: MessageRow.fileIcon(filename), name: filename, detail: size.map { ByteCountFormatter.string(fromByteCount: Int64($0), countStyle: .file) }, caption: caption)
        case .audio(_, let filename, let voice, let caption):
            attachment(icon: "audio-lines", name: voice ? "Voice message" : filename, detail: nil, caption: caption)
        case .location(let body):
            Label(body.isEmpty ? "Location" : body, icon: "map-pin").font(.ui(size: 15)).foregroundStyle(theme.muted)
        case .poll(let question, let answers):
            VStack(alignment: .leading, spacing: 2) {
                Label(question, icon: "chart-bar").font(.ui(size: 15, weight: .medium)).foregroundStyle(theme.fg)
                Text(answers.count == 1 ? "1 answer" : "\(answers.count) answers").font(.ui(size: 13)).foregroundStyle(theme.subtle)
            }
        default:
            Text(Convert.preview(event.content)).font(.ui(size: 15).italic()).foregroundStyle(theme.subtle)
        }
    }

    /// Styled as in the chat (links, mentions, custom emoji), a few lines of it.
    private func words(body: String, html: String?, emote: Bool = false, lines: Int = 6) -> some View {
        let styled = RichText.attributed(body: body, html: html, style: "\(theme.id).\(theme.dark).pinned", mention: theme.mention, code: theme.fg.opacity(0.12), quote: theme.subtle)
        return MessageText(text: styled, italic: emote, prefix: emote ? "* \(event.displayName) " : "")
            .font(.ui(size: 15))
            .foregroundStyle(theme.muted)
            .tint(theme.accent)
            .lineLimit(lines)
            .multilineTextAlignment(.leading)
    }

    /// Across the card at the picture's own shape, but never taller than 3:2: a list of pins is for
    /// scanning, and a portrait photo would fill the screen.
    private func picture(media: MediaRef, thumb: MediaRef?) -> some View {
        let video = if case .video = event.content { true } else { false }
        let w = Double(media.width ?? thumb?.width ?? 4), h = Double(media.height ?? thumb?.height ?? 3)
        let ratio = min(2.2, max(1.5, w / max(h, 1)))
        let source = video ? thumb : thumb ?? media
        return Color.clear
            .aspectRatio(ratio, contentMode: .fit)
            .frame(maxWidth: .infinity)
            .overlay {
                if let source {
                    RemoteImage(json: source.json, size: 320) { theme.raised }
                } else {
                    // A video with no still: its icon on the card's own surface.
                    theme.raised.overlay { Image(icon: "film").font(.system(size: 22)).foregroundStyle(theme.subtle) }
                }
            }
            .overlay {
                if video { PlayMark(size: 44) }
            }
            .clipShape(.rect(cornerRadius: 12, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous).stroke(theme.line, lineWidth: 0.5))
            .accessibilityLabel(video ? "Video" : "Photo")
    }

    private func attachment(icon: String, name: String, detail: String?, caption: Caption?) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 10) {
                Image(icon: icon).font(.system(size: 16)).foregroundStyle(theme.muted)
                    .frame(width: 36, height: 36).background(theme.main, in: .circle)
                VStack(alignment: .leading, spacing: 1) {
                    Text(name).font(.ui(size: 14.5, weight: .medium)).foregroundStyle(theme.fg).lineLimit(1).truncationMode(.middle)
                    if let detail { Text(detail).font(.ui(size: 12.5).monospacedDigit()).foregroundStyle(theme.subtle) }
                }
            }
            if let caption { words(body: caption.body, html: caption.html, lines: 3) }
        }
        .padding(.top, 4)
    }
}

nonisolated extension MediaRef: Identifiable { var id: String { json } }

/// Room changes in a row, as one line: the first two and how many more. Tapping it lists them all.
struct NoticeRun: View {
    let run: [TEvent]
    @Binding var expanded: Bool
    /// In rows the line starts where the messages' text does, rather than centred.
    var rows = false
    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private var summary: String {
        run.prefix(2).map { Convert.preview($0.content) }.joined(separator: ", ") + " and \(run.count - 2) more"
    }

    var body: some View {
        VStack(spacing: 0) {
            Button {
                withAnimation(reduceMotion ? nil : .snappy(duration: 0.25)) { expanded.toggle() }
                Haptics.selection()
            } label: {
                HStack(spacing: 5) {
                    Text(expanded ? "\(run.count) changes" : summary).lineLimit(2).multilineTextAlignment(rows ? .leading : .center)
                        // Too long, the names give way and "and 2 more" stays whole.
                        .truncationMode(.middle)
                    Image(icon: "chevron-right").font(.ui(size: 9, weight: .bold))
                        .rotationEffect(.degrees(expanded ? 90 : 0))
                }
                .font(.ui(size: 12.5))
                .foregroundStyle(theme.subtle)
                .padding(.leading, rows ? MessageRow.rowsText : 40).padding(.trailing, rows ? Spacing.margin : 40)
                .frame(maxWidth: .infinity, minHeight: 32, alignment: rows ? .leading : .center)
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityLabel(expanded ? "\(run.count) changes" : summary)
            .accessibilityValue(expanded ? "Expanded" : "Collapsed")
            .accessibilityHint(expanded ? "Hides them" : "Lists each one")
            if expanded {
                VStack(alignment: rows ? .leading : .center, spacing: 6) {
                    ForEach(Array(run.enumerated()), id: \.offset) { _, e in
                        Text(Convert.preview(e.content))
                    }
                }
                .font(.ui(size: 12.5))
                .foregroundStyle(theme.subtle)
                .multilineTextAlignment(rows ? .leading : .center)
                .frame(maxWidth: .infinity, alignment: rows ? .leading : .center)
                .padding(.leading, rows ? MessageRow.rowsText : 40).padding(.trailing, rows ? Spacing.margin : 40)
                .padding(.bottom, 8)
                .transition(.opacity)
            }
        }
        .padding(.vertical, 2)
    }
}

/// The theme's background behind a bar of glass, solid all the way down it so nothing reads through
/// the glass half-hidden, then fading out over `tail` past its edge.
private struct Fade: View {
    let color: Color
    let toward: VerticalEdge
    static let tail: CGFloat = 24

    var body: some View {
        let edge = LinearGradient(colors: [color, color.opacity(0)], startPoint: toward == .top ? .top : .bottom, endPoint: toward == .top ? .bottom : .top)
            .frame(height: Self.tail)
        VStack(spacing: 0) {
            if toward == .bottom { edge }
            color
            if toward == .top { edge }
        }
        .allowsHitTesting(false)
    }
}
