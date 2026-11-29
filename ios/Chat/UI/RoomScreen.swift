import PhotosUI
import SwiftUI

/// A room, or a thread in it: the header, the messages and the composer.
struct RoomScreen: View {
    let roomId: String
    var threadRoot: String?

    @Environment(AppModel.self) private var model
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var timeline: TimelineModel?
    @State private var replying: TEvent?
    @State private var editing: TEvent?
    @State private var draft = ""
    @State private var showInfo = false
    @State private var viewing: MediaRef?

    var body: some View {
        let room = rooms.summary(roomId)
        ZStack {
            if let timeline {
                MessageList(timeline: timeline, room: room, inThread: threadRoot != nil, replying: $replying, editing: $editing, draft: $draft, viewing: $viewing)
            } else {
                ProgressView().frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .safeAreaInset(edge: .top, spacing: 0) { header(room) }
        .safeAreaInset(edge: .bottom, spacing: 0) {
            if let timeline, room?.isInvite != true {
                Composer(timeline: timeline, roomName: threadRoot == nil ? room?.name : "thread", replying: $replying, editing: $editing, draft: $draft)
            }
        }
        .background(theme.main)
        .toolbar(.hidden, for: .navigationBar)
        .sheet(isPresented: $showInfo) { RoomInfoView(roomId: roomId).themedSheet() }
        .fullScreenCover(item: $viewing) { ImageViewer(media: $0) }
        .task {
            let t = model.timeline(room: roomId, thread: threadRoot)
            timeline = t
            await t?.open()
            t?.markRead()
        }
        .onDisappear {
            timeline?.markRead()
            timeline?.typing(false)
        }
    }

    private func header(_ room: RoomSummary?) -> some View {
        HStack(spacing: 4) {
            Button { dismiss() } label: {
                Image(systemName: "chevron.left").font(.system(size: 20, weight: .semibold)).frame(width: 40, height: 40)
            }
            .buttonStyle(.plain)
            Button { showInfo = true } label: {
                HStack(spacing: 10) {
                    if let room {
                        Avatar(url: room.avatarURL, name: room.name, id: room.dmUserId ?? room.id, size: 34)
                    }
                    VStack(alignment: .leading, spacing: 1) {
                        HStack(spacing: 4) {
                            Text(threadRoot == nil ? (room?.name ?? "") : "Thread")
                                .font(.system(size: 16.5, weight: .semibold)).tracking(-0.2).lineLimit(1)
                            if room?.isEncrypted == true, threadRoot == nil {
                                Image(systemName: "lock.fill").font(.system(size: 10)).foregroundStyle(theme.subtle)
                            }
                        }
                        if let sub = subtitle(room) {
                            Text(sub).font(.system(size: 12.5)).foregroundStyle(theme.subtle).lineLimit(1)
                                .contentTransition(.opacity)
                        }
                    }
                    Spacer(minLength: 0)
                }
                .contentShape(.rect)
            }
            .buttonStyle(.plain)
            .disabled(threadRoot != nil)
            if threadRoot == nil, let room, !room.pinned.isEmpty {
                Image(systemName: "pin").font(.system(size: 15)).foregroundStyle(theme.subtle).frame(width: 36, height: 40)
            }
        }
        .padding(.horizontal, 6)
        .padding(.bottom, 6)
        .background(.bar)
        .overlay(alignment: .bottom) { theme.line.frame(height: 0.5) }
    }

    private func subtitle(_ room: RoomSummary?) -> String? {
        if let t = timeline, !t.typing.isEmpty {
            let names = t.typing.prefix(2).map { id in t.items.lazy.compactMap(\.event).last { $0.senderId == id }?.displayName ?? id }
            return t.typing.count > 2 ? "Several people are typing…" : names.joined(separator: " and ") + (t.typing.count == 1 ? " is typing…" : " are typing…")
        }
        guard threadRoot == nil, let room else { return room?.name }
        if room.isDM { return nil }
        return room.memberCount == 1 ? "1 member" : "\(room.memberCount) members"
    }
}

/// The messages, newest at the bottom; older ones load as you scroll up.
struct MessageList: View {
    let timeline: TimelineModel
    let room: RoomSummary?
    let inThread: Bool
    @Binding var replying: TEvent?
    @Binding var editing: TEvent?
    @Binding var draft: String
    @Binding var viewing: MediaRef?

    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @State private var nearBottom = true
    @State private var position = ScrollPosition(edge: .bottom)

    var body: some View {
        let rows = Self.rows(timeline.items)
        ScrollView {
            LazyVStack(spacing: 0) {
                Color.clear.frame(height: 1)
                    .onAppear { Task { await timeline.paginate() } }
                if timeline.paginating { ProgressView().padding(.vertical, 12) }
                ForEach(rows) { row in
                    switch row.item.kind {
                    case .event(let e):
                        MessageRow(event: e, grouped: row.grouped, tail: row.tail, isDM: room?.isDM == true, inThread: inThread,
                                   onReact: { timeline.react(e, $0) },
                                   onReply: { replying = e; editing = nil },
                                   onEdit: { editing = e; replying = nil; if case .text(let body, _, _) = e.content { draft = body } },
                                   onDelete: { timeline.delete(e) },
                                   onRetry: { timeline.retry(e) },
                                   onThread: { if let id = e.eventId { model.path.append(.thread(room: timeline.roomId, root: id)) } },
                                   onView: { viewing = $0 })
                            .equatable()
                            .id(row.id)
                    case .day(let d):
                        Text(Format.day(d))
                            .font(.system(size: 12, weight: .semibold))
                            .foregroundStyle(theme.subtle)
                            .padding(.top, 18).padding(.bottom, 6)
                            .id(row.id)
                    case .readMarker:
                        HStack(spacing: 8) {
                            Rectangle().fill(theme.accent.opacity(0.5)).frame(height: 1)
                            Text("New").font(.system(size: 11, weight: .semibold)).foregroundStyle(theme.accent)
                        }
                        .padding(.horizontal, 16).padding(.vertical, 8)
                        .id(row.id)
                    case .start:
                        EmptyView().id(row.id)
                    }
                }
                if !timeline.ready { ProgressView().padding(.top, 60) }
            }
            .padding(.bottom, 8)
        }
        .scrollPosition($position)
        .defaultScrollAnchor(.bottom)
        .defaultScrollAnchor(.bottom, for: .sizeChanges)
        .scrollDismissesKeyboard(.interactively)
        .onScrollGeometryChange(for: Bool.self) { g in
            g.contentSize.height - g.contentOffset.y - g.containerSize.height < 120
        } action: { _, near in
            nearBottom = near
            if near { timeline.markRead() }
        }
        .overlay(alignment: .bottomTrailing) {
            if !nearBottom {
                Button { withAnimation(.snappy) { position.scrollTo(edge: .bottom) } } label: {
                    Image(systemName: "arrow.down").font(.system(size: 15, weight: .semibold))
                        .frame(width: 40, height: 40)
                        .background(theme.float, in: .circle)
                        .shadow(color: .black.opacity(0.15), radius: 12, y: 4)
                }
                .buttonStyle(.plain)
                .padding(16)
                .transition(.scale(scale: 0.6).combined(with: .opacity))
            }
        }
        .animation(.snappy(duration: 0.2), value: nearBottom)
    }

    struct Row: Identifiable {
        let item: TItem
        let grouped: Bool
        let tail: Bool
        var id: String { item.id }
    }

    /// Messages from one person within five minutes sit together; the last of a run gets the
    /// avatar and the bubble's tail.
    static func rows(_ items: [TItem]) -> [Row] {
        var out: [Row] = []
        out.reserveCapacity(items.count)
        for (i, item) in items.enumerated() {
            guard let e = item.event, !e.content.isEvent else { out.append(Row(item: item, grouped: false, tail: true)); continue }
            let prev = i > 0 ? items[i - 1].event : nil
            let next = i + 1 < items.count ? items[i + 1].event : nil
            let grouped = prev.map { $0.senderId == e.senderId && !$0.content.isEvent && e.date.timeIntervalSince($0.date) < 300 } ?? false
            let tail = !(next.map { $0.senderId == e.senderId && !$0.content.isEvent && $0.date.timeIntervalSince(e.date) < 300 } ?? false)
            out.append(Row(item: item, grouped: grouped, tail: tail))
        }
        return out
    }
}

/// Writing a message: a floating pill with photos on the left and send on the right.
struct Composer: View {
    let timeline: TimelineModel
    let roomName: String?
    @Binding var replying: TEvent?
    @Binding var editing: TEvent?
    @Binding var draft: String

    @Environment(\.theme) private var theme
    @FocusState private var focused: Bool
    @State private var photo: PhotosPickerItem?
    @State private var typingSent = Date.distantPast

    var body: some View {
        VStack(spacing: 6) {
            if let e = replying ?? editing {
                HStack(spacing: 8) {
                    Image(systemName: editing != nil ? "pencil" : "arrowshape.turn.up.left").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.accent)
                    Text(editing != nil ? "Editing" : "Replying to \(e.displayName)").font(.system(size: 13, weight: .semibold))
                    Text(Convert.preview(e.content)).font(.system(size: 13)).foregroundStyle(theme.subtle).lineLimit(1)
                    Spacer()
                    Button { replying = nil; if editing != nil { draft = "" }; editing = nil } label: {
                        Image(systemName: "xmark").font(.system(size: 12, weight: .bold)).foregroundStyle(theme.subtle).frame(width: 26, height: 26).background(theme.sunken, in: .circle)
                    }
                    .buttonStyle(.plain)
                }
                .padding(.horizontal, 16)
                .transition(.move(edge: .bottom).combined(with: .opacity))
            }
            HStack(alignment: .bottom, spacing: 6) {
                let (sunken, muted) = (theme.sunken, theme.muted)
                PhotosPicker(selection: $photo, matching: .images) {
                    Image(systemName: "plus").font(.system(size: 18, weight: .medium))
                        .frame(width: 36, height: 36)
                        .background(sunken, in: .circle)
                        .foregroundStyle(muted)
                }
                .padding(.bottom, 4)
                TextField(roomName.map { "Message \($0)" } ?? "Message", text: $draft, axis: .vertical)
                    .font(.system(size: 16.5))
                    .lineLimit(1...6)
                    .focused($focused)
                    .padding(.vertical, 11)
                    .onChange(of: draft) { _, text in
                        guard !text.isEmpty, Date.now.timeIntervalSince(typingSent) > 4 else { return }
                        typingSent = .now
                        timeline.typing(true)
                    }
                if !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                    Button(action: send) {
                        Image(systemName: editing != nil ? "checkmark" : "arrow.up")
                            .font(.system(size: 16, weight: .bold))
                            .frame(width: 36, height: 36)
                            .background(theme.accent, in: .circle)
                            .foregroundStyle(theme.accentFg)
                    }
                    .buttonStyle(.plain)
                    .padding(.bottom, 4)
                    .transition(.scale(scale: 0.5).combined(with: .opacity))
                }
            }
            .padding(.leading, 4)
            .padding(.trailing, 4)
            .background(theme.float, in: .rect(cornerRadius: 22, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: 22, style: .continuous).stroke(theme.line, lineWidth: 0.5))
            .shadow(color: .black.opacity(theme.dark ? 0.4 : 0.08), radius: 14, y: 4)
            .padding(.horizontal, 10)
        }
        .padding(.bottom, 6)
        .padding(.top, 4)
        .animation(.snappy(duration: 0.2), value: draft.isEmpty)
        .animation(.snappy(duration: 0.2), value: replying?.eventId)
        .onChange(of: editing?.eventId) { _, id in if id != nil { focused = true } }
        .onChange(of: replying?.eventId) { _, id in if id != nil { focused = true } }
        .onChange(of: photo) { _, item in
            guard let item else { return }
            photo = nil
            Task {
                guard let data = try? await item.loadTransferable(type: Data.self), let image = UIImage(data: data),
                      let jpeg = image.jpegData(compressionQuality: 0.85) else { return }
                timeline.sendImage(jpeg, size: image.size, mimetype: "image/jpeg", filename: "photo.jpg")
            }
        }
    }

    private func send() {
        let text = draft
        draft = ""
        if let e = editing { timeline.edit(e, to: text) } else { timeline.send(text, replyTo: replying) }
        editing = nil
        replying = nil
        timeline.typing(false)
        UIImpactFeedbackGenerator(style: .light).impactOccurred()
    }
}

nonisolated extension MediaRef: Identifiable { var id: String { json } }
