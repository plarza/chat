import QuickLook
import SwiftUI
import UniformTypeIdentifiers

/// How messages behave and look, from settings: part of each row's equality, so a change
/// redraws every row and nothing else does.
nonisolated struct RowConfig: Equatable {
    var layout: Appearance.Layout = .bubbles
    var swipeToReply = true
    var replyDirection: Prefs.ReplyDirection = .left
    var doubleTap = true
    /// Your four reactions (Reactions), in order: the first is what a double tap adds.
    var reactions = Reactions.defaults
    var quickReaction: String { reactions[0] }
    var linkPreviews = true
    /// Whether your power level lets you pin and unpin here.
    var canPin = false
}

/// One message, in bubbles as phones show them (yours on the right in your colour, everyone
/// else's on the left with the avatar at the end of a run) or in rows as the desktop does.
/// Swipe it to reply, double-tap it to react, long-press it for everything else.
struct MessageRow: View, Equatable {
    let event: TEvent
    let grouped: Bool
    let tail: Bool
    let isDM: Bool
    let inThread: Bool
    let highlighted: Bool
    var pinned = false
    let config: RowConfig
    let media: Namespace.ID
    var onReact: (String) -> Void
    var onReply: () -> Void
    var onEdit: () -> Void
    var onDelete: () -> Void
    var onRetry: () -> Void
    var onPin: () -> Void = {}
    /// Someone's name, from their user ID (for who reacted).
    var nameOf: (String) -> String = { $0 }
    var onThread: () -> Void
    var onView: (MediaItem) -> Void
    var onJump: (String) -> Void
    var onMoreReactions: () -> Void

    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(NameColors.self) private var nameColors
    @State private var swipe: CGFloat = 0
    @State private var armed = false
    @State private var burst = 0
    /// A file being fetched to open, then shown in Quick Look (kept while it shows: the SDK
    /// deletes the temporary file with it).
    @State private var fetching = false
    @State private var file: MediaFile?
    @State private var fileURL: URL?

    nonisolated static func == (a: MessageRow, b: MessageRow) -> Bool {
        a.event == b.event && a.grouped == b.grouped && a.tail == b.tail && a.isDM == b.isDM && a.inThread == b.inThread
            && a.highlighted == b.highlighted && a.pinned == b.pinned && a.config == b.config
    }

    private static let threshold: CGFloat = 64
    private var rows: Bool { config.layout == .rows }
    private var mine: Bool { event.isOwn && !rows }

    var body: some View {
        if event.content.isEvent {
            notice
        } else {
            let sign: CGFloat = config.replyDirection == .left ? -1 : 1
            Group { if rows { rowLayout } else { bubbleLayout } }
                .offset(x: swipe * sign)
                .background(alignment: config.replyDirection == .left ? .trailing : .leading) { if swipe > 0 { replyArrow } }
                .background(highlighted ? theme.accent.opacity(0.14) : .clear)
                .animation(.easeOut(duration: 0.6), value: highlighted)
                .contentShape(.rect)
                .gesture(HorizontalSwipe(sign: sign, enabled: config.swipeToReply && event.canReply, changed: dragged, ended: released))
                .accessibilityAction(named: "Reply") { onReply() }
                .accessibilityAction(named: "React \(config.quickReaction)") { onReact(config.quickReaction) }
                .accessibilityAction(named: "More reactions") { onMoreReactions() }
                .modifier(Arrival(on: event.isOwn && event.sending && !reduceMotion && Date.now.timeIntervalSince(event.date) < 3,
                                  anchor: mine ? .bottomTrailing : .bottomLeading))
                // Sent: the faded echo comes up to full strength, not in a snap.
                .animation(.easeOut(duration: 0.3), value: event.sending)
        }
    }

    // MARK: Swipe to reply

    private var replyArrow: some View {
        let p = min(swipe / Self.threshold, 1)
        return Image(icon: armed ? "reply" : "reply")
            .font(.system(size: 15, weight: .semibold))
            .foregroundStyle(armed ? theme.accentFg : theme.muted)
            .frame(width: 34, height: 34)
            .glassEffect(armed ? .regular.tint(theme.accent) : .regular, in: .circle)
            .scaleEffect(0.4 + 0.6 * p)
            .opacity(Double(p))
            .padding(.horizontal, 16)
            .animation(.snappy(duration: 0.18), value: armed)
            .accessibilityHidden(true)
    }

    private func dragged(_ t: CGFloat) {
        // Follows the finger, then resists past the point where letting go replies.
        swipe = t < Self.threshold ? t : Self.threshold + (t - Self.threshold) * 0.25
        let now = t >= Self.threshold
        if now != armed {
            armed = now
            if now { Haptics.snap() }
        }
    }

    private func released(_ t: CGFloat, _ velocity: CGFloat) {
        if armed || (t > Self.threshold * 0.6 && velocity > 600) { onReply() }
        armed = false
        withAnimation(.spring(duration: 0.35, bounce: 0.25)) { swipe = 0 }
    }

    // MARK: Layouts

    private var notice: some View {
        HStack(spacing: 6) {
            if case .call = event.content { Image(icon: "phone").font(.ui(size: 11)) }
            Text(Convert.preview(event.content))
        }
        .font(.ui(size: 12.5))
        .foregroundStyle(theme.subtle)
        // In rows a room change starts where the messages' text does, like the typing dots.
        .multilineTextAlignment(rows ? .leading : .center)
        .frame(maxWidth: .infinity, alignment: rows ? .leading : .center)
        .padding(.leading, rows ? Self.rowsText : 40).padding(.trailing, rows ? Spacing.margin : 40)
        .padding(.vertical, 6)
    }

    private var link: URL? {
        guard config.linkPreviews, case .text(let body, _, .text) = event.content else { return nil }
        return LinkPreviews.firstLink(body)
    }

    /// Double-tapping a photo would open it too: text only.
    private var canDoubleTap: Bool {
        guard config.doubleTap, event.eventId != nil else { return false }
        switch event.content { case .image, .video, .sticker: return false; default: return true }
    }

    private var bubbleLayout: some View {
        HStack(alignment: .bubbleBottom, spacing: 8) {
            if event.isOwn { Spacer(minLength: 56) }
            if !event.isOwn, !isDM {
                Group {
                    if tail { Avatar(url: event.senderAvatar, name: event.displayName, id: event.senderId, size: 30) }
                    else { Color.clear }
                }
                .frame(width: 30, height: 30)
                .alignmentGuide(.bubbleBottom) { $0[.bottom] }
            }
            VStack(alignment: event.isOwn ? .trailing : .leading, spacing: 3) {
                if !event.isOwn, !isDM, !grouped {
                    Text(event.displayName)
                        .font(.ui(size: 12.5, weight: .medium))
                        .foregroundStyle(nameColors.color(event.senderId, dark: theme.dark) ?? theme.subtle)
                        .padding(.horizontal, 12)
                        .accessibilityHidden(true)
                }
                bubble
                    .overlay(alignment: event.isOwn ? .topLeading : .topTrailing) { burstView }
                    .alignmentGuide(.bubbleBottom) { $0[.bottom] }
                    // The lifted preview keeps the bubble's own corners.
                    .contentShape(.contextMenuPreview, Self.corners(mine: event.isOwn, grouped: grouped, tail: tail))
                    .contextMenu { menu.tint(theme.fg) }
                    .gesture(DoubleTap(enabled: canDoubleTap, action: quickReact))
                if !event.reactions.isEmpty { reactions.transition(.scale(scale: 0.6, anchor: event.isOwn && !rows ? .topTrailing : .topLeading).combined(with: .opacity)) }
                if event.threadCount > 0, !inThread { threadLink }
                if event.failed { retry }
                else if tail || pinned || !event.readBy.isEmpty { footer }
            }
            if !event.isOwn { Spacer(minLength: 40) }
        }
        .padding(.horizontal, Spacing.margin)
        .padding(.top, grouped ? 2 : 10)
    }

    private var footerHeight: CGFloat { 18 }

    /// Where a message's text starts in rows: past the margin, the picture and the gap after it.
    static let rowsText: CGFloat = Spacing.margin + 38 + 12

    private var rowLayout: some View {
        HStack(alignment: .top, spacing: 12) {
            Group {
                if !grouped { Avatar(url: event.senderAvatar, name: event.displayName, id: event.senderId, size: 38) }
                else { Color.clear }
            }
            .frame(width: 38, height: grouped ? 1 : 38)
            VStack(alignment: .leading, spacing: 3) {
                if !grouped {
                    HStack(alignment: .firstTextBaseline, spacing: 8) {
                        Text(event.displayName).font(.ui(size: 15.5, weight: .semibold)).lineLimit(1)
                            .foregroundStyle(nameColors.color(event.senderId, dark: theme.dark) ?? theme.fg)
                        Text(Format.time(event.date)).font(.ui(size: 12, weight: .medium).monospacedDigit()).foregroundStyle(theme.subtle)
                        if pinned { Image(icon: "pin").font(.ui(size: 9.5, weight: .semibold)).rotationEffect(.degrees(45)).foregroundStyle(theme.subtle) }
                    }
                    .accessibilityHidden(true)
                }
                Group {
                    switch event.content {
                    case .image, .video, .sticker: bubble
                    case .text(_, _, _) where event.jumbo: bubble
                    default:
                        VStack(alignment: .leading, spacing: 4) {
                            if let q = event.replyTo { quote(q, fg: theme.fg) }
                            content(fg: theme.fg)
                            if let link { LinkCard(url: link, fg: theme.fg).frame(maxWidth: 320, alignment: .leading) }
                        }
                        .opacity(event.sending ? 0.6 : 1)
                    }
                }
                .overlay(alignment: .topTrailing) { burstView }
                .contentShape(.contextMenuPreview, .rect(cornerRadius: 14, style: .continuous))
                .contextMenu { menu.tint(theme.fg) }
                .gesture(DoubleTap(enabled: canDoubleTap, action: quickReact))
                if !event.reactions.isEmpty { reactions.transition(.scale(scale: 0.6, anchor: event.isOwn && !rows ? .topTrailing : .topLeading).combined(with: .opacity)) }
                if event.threadCount > 0, !inThread { threadLink }
                if event.failed { retry }
                // At the row's end, out of the text's way.
                if !event.readBy.isEmpty { ReadBy(readers: event.readBy, size: 16).frame(maxWidth: .infinity, alignment: .trailing) }
            }
            // The whole width, so the faces reach the margin (a spacer beside it took half what was spare).
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .padding(.horizontal, Spacing.margin)
        .padding(.top, grouped ? 3 : 12)
    }

    @ViewBuilder private var bubble: some View {
        let fg = mine ? theme.mineFg : theme.theirsFg
        let corners = Self.corners(mine: event.isOwn, grouped: grouped, tail: tail)
        switch event.content {
        case .image(let media, let thumb, let caption, _), .video(let media, let thumb, let caption, _):
            VStack(alignment: .leading, spacing: 0) {
                if let q = event.replyTo {
                    quote(q, fg: rows ? theme.fg : fg).padding(.horizontal, 12).padding(.vertical, 8)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(rows ? theme.raised : mine ? theme.mine : theme.theirs)
                        .foregroundStyle(rows ? theme.fg : fg)
                }
                mediaView(media: media, thumb: thumb)
                if let caption {
                    captionText(caption, fg: rows ? theme.fg : fg).padding(.horizontal, 12).padding(.vertical, 8)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(rows ? theme.raised : mine ? theme.mine : theme.theirs)
                }
            }
            // The caption wraps to the photo's width, so the two make one bubble.
            .frame(width: Self.mediaSize(media: media, thumb: thumb).width)
            .clipShape(rows ? AnyShape(.rect(cornerRadius: 14, style: .continuous)) : AnyShape(corners))
            // A hairline edge, so a photo as dark (or as light) as the chat behind it keeps its shape.
            .overlay((rows ? AnyShape(.rect(cornerRadius: 14, style: .continuous)) : AnyShape(corners)).stroke(theme.line, lineWidth: 0.5))
            .opacity(event.sending ? 0.6 : 1)
        case .sticker(let media, let body):
            unframed {
                RemoteImage(json: media.json, size: 160, fit: true) { theme.raised.clipShape(.rect(cornerRadius: 12, style: .continuous)) }
                    .frame(width: 160, height: 160)
                    .accessibilityElement()
                    .accessibilityLabel("Sticker: \(body)")
            }
        case .text(_, _, _) where event.jumbo:
            unframed {
                Text(Convert.preview(event.content)).font(.ui(size: 44)).padding(.vertical, 2)
            }
        default:
            VStack(alignment: .leading, spacing: 4) {
                if let q = event.replyTo { quote(q, fg: fg) }
                content(fg: fg)
                if let link { LinkCard(url: link, fg: fg).padding(.top, 2).padding(.bottom, 2) }
            }
            .padding(.horizontal, 12)
            .padding(.top, 7)
            .padding(.bottom, 8)
            .background(mine ? theme.mine : theme.theirs, in: corners)
            .foregroundStyle(fg)
            .opacity(event.sending ? 0.7 : 1)
        }
    }

    /// Stickers and large emoji have no bubble. Their reply still needs its own jump target.
    private func unframed<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        VStack(alignment: mine ? .trailing : .leading, spacing: 4) {
            if let q = event.replyTo {
                quote(q, fg: rows ? theme.fg : mine ? theme.mineFg : theme.theirsFg)
                    .padding(.horizontal, 12).padding(.vertical, 8)
                    .background(rows ? theme.raised : mine ? theme.mine : theme.theirs, in: .rect(cornerRadius: 14))
            }
            content()
        }
        .opacity(event.sending ? 0.6 : 1)
    }

    private func captionText(_ caption: Caption, fg: Color) -> some View {
        HStack(alignment: .lastTextBaseline, spacing: 6) {
            MessageText(text: RichText.attributed(body: caption.body, html: caption.html, style: "\(theme.id).\(theme.dark).\(mine)", mention: mine ? fg : theme.mention, code: fg.opacity(0.12), quote: mine ? fg.opacity(0.7) : theme.muted))
                .font(.ui(size: 16.5))
                .tint(mine ? fg : theme.accent)
            if event.edited, rows { Text("(edited)").font(.ui(size: 11)).foregroundStyle(theme.subtle) }
        }
        .foregroundStyle(fg)
    }

    /// 18pt corners, tighter where a run of messages joins.
    static func corners(mine: Bool, grouped: Bool, tail: Bool) -> UnevenRoundedRectangle {
        let big: CGFloat = 18, small: CGFloat = 6
        return mine
            ? UnevenRoundedRectangle(topLeadingRadius: big, bottomLeadingRadius: big, bottomTrailingRadius: tail ? big : small, topTrailingRadius: grouped ? small : big, style: .continuous)
            : UnevenRoundedRectangle(topLeadingRadius: grouped ? small : big, bottomLeadingRadius: tail ? big : small, bottomTrailingRadius: big, topTrailingRadius: big, style: .continuous)
    }

    @ViewBuilder private func content(fg: Color) -> some View {
        switch event.content {
        case .text(let body, let html, let kind):
            let styled = RichText.attributed(body: body, html: html, style: "\(theme.id).\(theme.dark).\(mine)", mention: mine ? fg : theme.mention, code: fg.opacity(0.12), quote: mine ? fg.opacity(0.7) : theme.muted)
            let text = Text(styled)
            HStack(alignment: .lastTextBaseline, spacing: 6) {
                MessageText(text: styled, italic: kind == .emote, prefix: kind == .emote ? "* \(event.displayName) " : "")
                    .font(.ui(size: 16.5))
                    .tint(mine ? fg : theme.accent)
                    .textSelection(.disabled)
                    // Who said it and when, which the screen shows only once per run.
                    .accessibilityLabel(kind == .emote ? Text("\(event.displayName) \(text)") : Text("\(event.isOwn ? "You" : event.displayName): \(text)"))
                    .accessibilityValue(spokenTime)
                if event.edited, rows { Text("(edited)").font(.ui(size: 11)).foregroundStyle(theme.subtle) }
            }
            .opacity(kind == .notice ? 0.75 : 1)
        case .file(let media, let filename, let size, let caption):
            attachment(icon: Self.fileIcon(filename), name: filename, detail: size.map { ByteCountFormatter.string(fromByteCount: Int64($0), countStyle: .file) }, fg: fg) {
                open(media, filename)
            }
            if let caption { captionText(caption, fg: fg) }
        case .audio(let media, let filename, let voice, let caption):
            attachment(icon: "audio-lines", name: voice ? "Voice message" : filename, detail: nil, fg: fg) {
                open(media, filename)
            }
            if let caption { captionText(caption, fg: fg) }
        case .redacted:
            Label("Message deleted", icon: "trash").font(.ui(size: 15).italic()).opacity(0.6)
        case .utd(let reason):
            Label(reason, icon: "lock").font(.ui(size: 15).italic()).opacity(0.6)
        case .poll(let q, let answers):
            VStack(alignment: .leading, spacing: 6) {
                Label(q, icon: "chart-bar").font(.ui(size: 16, weight: .semibold))
                ForEach(answers, id: \.self) { a in Text("• \(a)").font(.ui(size: 15)) }
            }
        case .location(let body):
            Label(body, icon: "map-pin").font(.ui(size: 16))
        default:
            Text(Convert.preview(event.content).isEmpty ? "Unsupported message" : Convert.preview(event.content))
                .font(.ui(size: 15).italic()).opacity(0.6)
        }
    }

    /// A symbol for the kind of file, from its name.
    nonisolated static func fileIcon(_ filename: String) -> String {
        guard let type = UTType(filenameExtension: (filename as NSString).pathExtension) else { return "file" }
        if type.conforms(to: .pdf) { return "file-text" }
        if type.conforms(to: .image) { return "image" }
        if type.conforms(to: .movie) { return "film" }
        if type.conforms(to: .audio) { return "audio-lines" }
        if type.conforms(to: .archive) { return "file-archive" }
        if type.conforms(to: .spreadsheet) { return "file-spreadsheet" }
        if type.conforms(to: .presentation) { return "presentation" }
        if type.conforms(to: .sourceCode) { return "file-code" }
        if type.conforms(to: .text) { return "file-text" }
        return "file"
    }

    private func attachment(icon: String, name: String, detail: String?, fg: Color, open: @escaping () -> Void) -> some View {
        Button(action: open) {
            HStack(spacing: 10) {
                ZStack {
                    if fetching { ProgressView().controlSize(.small).tint(fg) }
                    else { Image(icon: icon).font(.system(size: 17)) }
                }
                .frame(width: 36, height: 36).background(fg.opacity(0.1), in: .circle)
                VStack(alignment: .leading, spacing: 1) {
                    Text(name).font(.ui(size: 15, weight: .medium)).lineLimit(1).truncationMode(.middle)
                    if let detail { Text(detail).font(.ui(size: 12)).opacity(0.6) }
                }
            }
            .padding(.vertical, 2)
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .disabled(fetching)
        .accessibilityLabel([name, detail].compactMap { $0 }.joined(separator: ", "))
        .accessibilityHint("Opens it")
        .quickLookPreview($fileURL)
        .onChange(of: fileURL) { _, url in if url == nil { file = nil } }
    }

    /// Fetches (and decrypts) a file, then shows it in Quick Look.
    private func open(_ media: MediaRef, _ filename: String) {
        guard !fetching else { return }
        fetching = true
        let mimetype = UTType(filenameExtension: (filename as NSString).pathExtension)?.preferredMIMEType ?? "application/octet-stream"
        Task {
            let f = await Media.shared.file(json: media.json, filename: filename, mimetype: mimetype)
            fetching = false
            guard let f else { toast("Couldn’t open \(filename)", danger: true); return }
            file = f
            fileURL = URL(fileURLWithPath: f.path)
        }
    }

    nonisolated static func mediaSize(media: MediaRef, thumb: MediaRef?) -> CGSize {
        let w = CGFloat(media.width ?? thumb?.width ?? 300), h = CGFloat(media.height ?? thumb?.height ?? 200)
        let maxW: CGFloat = 250, maxH: CGFloat = 320
        let scale = min(maxW / max(w, 1), maxH / max(h, 1), 1.6)
        return CGSize(width: max(120, w * scale), height: max(90, h * scale))
    }

    private func mediaView(media: MediaRef, thumb: MediaRef?) -> some View {
        let size = Self.mediaSize(media: media, thumb: thumb)
        let video = if case .video = event.content { true } else { false }
        let id = event.eventId ?? event.txnId ?? media.json
        let who = event.isOwn ? "You" : event.displayName
        return Button { if let item = MediaItem.from(event, id: id) { onView(item) } } label: {
            // A video without a still has no image source. Fetch the movie only on play.
            RemoteImage(json: video ? thumb?.json : (thumb ?? media).json, size: size.longest) { theme.raised }
                .frame(width: size.width, height: size.height)
                .overlay {
                    if video { PlayMark(size: 52) }
                    // A GIF plays once its whole file is here, over its still.
                    else if media.animated { AnimatedMedia(json: media.json) }
                }
                .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .matchedTransitionSource(id: id, in: self.media)
        .accessibilityLabel("\(video ? "Video" : "Photo") from \(who)")
        .accessibilityValue(spokenTime)
        .accessibilityHint("Opens it full screen")
    }

    private func quote(_ q: TQuote, fg: Color) -> some View {
        Button { onJump(q.eventId) } label: {
            HStack(spacing: 8) {
                Capsule().fill((mine ? theme.mineFg : theme.accent).opacity(0.6)).frame(width: 3)
                if let still = q.still { StillThumb(still: still, size: 34, corner: 7) }
                VStack(alignment: .leading, spacing: 1) {
                    // In your own bubble the name keeps the bubble's text colour, so it always reads.
                    Text(q.senderName ?? "Reply").font(.ui(size: 13, weight: .semibold))
                        .foregroundStyle(mine ? fg : q.senderId.flatMap { nameColors.color($0, dark: theme.dark) } ?? fg)
                    Text(q.ready ? q.text : "Loading…").font(.ui(size: 13)).lineLimit(2).opacity(0.75)
                }
                Spacer(minLength: 0)
            }
            .padding(.vertical, 2)
            .fixedSize(horizontal: false, vertical: true)
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .foregroundStyle(fg)
        .accessibilityHint("Shows the message this replies to")
    }

    private var reactions: some View {
        FlowRow(spacing: 4, trailing: mine) {
            ForEach(event.reactions) { r in
                Button { onReact(r.key); Haptics.tap() } label: {
                    HStack(spacing: 4) {
                        if r.key.hasPrefix("mxc://") {
                            RemoteImage(mxc: r.key, size: 20, fit: true) { theme.active.clipShape(.circle) }.frame(width: 18, height: 18)
                        } else {
                            Text(r.key).font(.ui(size: 15))
                        }
                        Text("\(r.count)").font(.ui(size: 12.5, weight: .semibold).monospacedDigit())
                            .foregroundStyle(r.mine ? theme.accent : theme.muted)
                            .contentTransition(.numericText())
                    }
                    .padding(.horizontal, 9)
                    .frame(minWidth: 44, minHeight: 30)
                    .background(r.mine ? theme.accent.opacity(0.14) : theme.main, in: .capsule)
                    .overlay(Capsule().stroke(r.mine ? theme.accent.opacity(0.45) : theme.line, lineWidth: 1))
                    .padding(.vertical, 4)
                    .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .contentShape(.contextMenuPreview, .capsule)
                .contextMenu {
                    Group {
                    Section(r.key.hasPrefix("mxc://") ? "Reacted" : "Reacted with \(r.key)") {
                        ForEach(r.senders, id: \.self) { id in Text(nameOf(id)) }
                    }
                    Button(r.key.hasPrefix("mxc://") ? (r.mine ? "Remove reaction" : "Add reaction") : r.mine ? "Remove \(r.key)" : "Add \(r.key)", icon: r.mine ? "circle-minus" : "circle-plus") { onReact(r.key) }
                    }
                    .tint(theme.fg)
                }
                // A new reaction pops in from its centre.
                .transition(.scale(scale: 0.5).combined(with: .opacity))
                .accessibilityLabel("\(r.key.hasPrefix("mxc://") ? "Custom emoji" : r.key) \(r.count)\(r.mine ? ", including you" : "")")
                .accessibilityHint("Touch and hold to see who reacted")
            }
        }
        .padding(.top, -2)
        .animation(.spring(duration: 0.32, bounce: 0.35), value: event.reactions)
    }

    private var threadLink: some View {
        Button(action: onThread) {
            HStack(spacing: 6) {
                Image(icon: "messages-square").font(.ui(size: 12, weight: .medium))
                Text(event.threadCount == 1 ? "1 reply" : "\(event.threadCount) replies").font(.ui(size: 13, weight: .semibold))
                if let latest = event.threadLatest { Text(latest).font(.ui(size: 13)).foregroundStyle(theme.subtle).lineLimit(1) }
                Image(icon: "chevron-right").font(.ui(size: 10, weight: .bold)).foregroundStyle(theme.subtle)
            }
            .padding(.horizontal, 12)
            .frame(minHeight: 32)
            .overlay(Capsule().stroke(theme.lineStrong, lineWidth: 1))
            .foregroundStyle(theme.fg)
            .padding(.vertical, 6)
            .contentShape(.rect)
        }
        .buttonStyle(PressScale())
    }

    private var retry: some View {
        Button(action: onRetry) {
            Label("Not sent · Tap to retry", icon: "circle-alert")
                .font(.ui(size: 12.5, weight: .medium)).foregroundStyle(theme.danger)
                .frame(minHeight: 32).contentShape(.rect)
        }
        .buttonStyle(.plain)
    }

    /// The time under the last message of a run, and the faces of whoever has read this far.
    private var footer: some View {
        HStack(spacing: 4) {
            if tail || pinned {
                HStack(spacing: 4) {
                    if pinned { Image(icon: "pin").font(.ui(size: 8.5, weight: .semibold)).rotationEffect(.degrees(45)) }
                    Text(Format.time(event.date))
                    if event.edited { Text("· Edited") }
                }
                .accessibilityHidden(true)
            }
            // Ringed, they're 2pt taller than the line: they overhang it rather than move the time.
            if !event.readBy.isEmpty { ReadBy(readers: event.readBy, size: 14).frame(height: footerHeight - 3).transition(.opacity) }
        }
        .font(.ui(size: 11, weight: .medium).monospacedDigit())
        .foregroundStyle(theme.subtle)
        // Lines up with the sender's name above and the text inside the bubble.
        .padding(.horizontal, 12)
        .frame(minHeight: footerHeight - 3)
        .animation(.easeOut(duration: 0.25), value: event.readBy.map(\.userId))
    }

    private var spokenTime: String {
        var parts = [Format.time(event.date)]
        if event.edited { parts.append("edited") }
        if pinned { parts.append("pinned") }
        if event.isOwn, event.sending { parts.append("sending") }
        return parts.joined(separator: ", ")
    }

    // MARK: Double tap

    private func quickReact() {
        let has = event.reactions.contains { $0.key == config.quickReaction && $0.mine }
        onReact(config.quickReaction)
        Haptics.snap()
        if !has, !reduceMotion { burst += 1 }
    }

    /// The quick reaction pops up from the bubble when you add it.
    /// Only while it plays: one waiting on every message is a hidden emoji on every message.
    @ViewBuilder private var burstView: some View {
        // A custom emoji's image isn't to hand here: only an emoji leaps out.
        if burst > 0, !config.quickReaction.hasPrefix("mxc://") { Burst(emoji: config.quickReaction).id(burst) }
    }

    /// The menu settles back onto the message first; growing it meanwhile made the two collide.
    private func reactFromMenu(_ e: String) {
        Haptics.tap()
        Task {
            try? await Task.sleep(for: .seconds(0.3))
            onReact(e)
        }
    }

    // MARK: Menu

    @ViewBuilder private var menu: some View {
        if event.eventId != nil {
            ControlGroup {
                // A menu can't wait for a custom emoji's image: those are in the picker.
                ForEach(config.reactions.filter { !$0.hasPrefix("mxc://") }, id: \.self) { e in
                    Button { reactFromMenu(e) } label: { Text(e) }
                        .accessibilityLabel(event.reactions.contains { $0.key == e && $0.mine } ? "Remove \(e)" : "React \(e)")
                }
                // Then a + for any other, in the same row, as on the web.
                // A titled label shown as its icon: a menu's palette drops an accessibility label
                // set on the button, which left this one with no name at all.
                Button(action: onMoreReactions) { SwiftUI.Label("More reactions", icon: "smile-plus") }
                    .labelStyle(.iconOnly)
            }
            .controlGroupStyle(.palette)
            // A palette's buttons leave the menu open unless told otherwise: it hid what you'd done.
            .menuActionDismissBehavior(.enabled)
        }
        if event.canReply { Button("Reply", icon: "reply", action: onReply) }
        if !inThread, event.eventId != nil { Button("Reply in thread", icon: "messages-square", action: onThread) }
        if event.editable, event.content.words != nil { Button("Edit", icon: "pencil", action: onEdit) }
        if let body = event.content.words {
            Button("Copy", icon: "copy") { UIPasteboard.general.string = body; Haptics.tap(); toast("Copied") }
        }
        // A photo or video goes to your library from here, without opening it first.
        switch event.content {
        case .image(let media, _, let caption, _):
            Button(caption == nil ? "Copy" : "Copy photo", icon: "image") { Task { await PhotoLibrary.copy(json: media.json) } }
            Button("Save to Photos", icon: "download") { Task { await PhotoLibrary.save(json: media.json) } }
        case .video(let media, _, _, let filename):
            Button("Save to Photos", icon: "download") { Task { await PhotoLibrary.saveVideo(json: media.json, filename: filename) } }
        default:
            EmptyView()
        }
        if config.canPin, event.eventId != nil, !inThread, event.content != .redacted {
            Button(pinned ? "Unpin" : "Pin", icon: pinned ? "pin-off" : "pin", action: onPin)
        }
        if event.failed { Button("Retry", icon: "rotate-cw", action: onRetry) }
        if event.isOwn, event.content != .redacted { Button("Delete", icon: "trash", role: .destructive, action: onDelete) }
    }
}

/// A link's title, summary and picture, under the message; tap to open it.
struct LinkCard: View {
    let url: URL
    let fg: Color
    @State private var info: LinkInfo?
    @Environment(\.openURL) private var openURL

    init(url: URL, fg: Color) {
        self.url = url
        self.fg = fg
        _info = State(initialValue: LinkPreviews.shared.cached(url) ?? nil)
    }

    var body: some View {
        ZStack {
            if let info, info.url == url {
                Button { openURL(info.url) } label: {
                    VStack(alignment: .leading, spacing: 0) {
                        if let image = info.image {
                            RemoteImage(mxc: image, size: 260) { fg.opacity(0.08) }
                                .frame(height: 130).frame(maxWidth: .infinity).clipped()
                        }
                        VStack(alignment: .leading, spacing: 2) {
                            if let site = info.site { Text(site).font(.ui(size: 12, weight: .medium)).opacity(0.6).lineLimit(1) }
                            if let title = info.title { Text(title).font(.ui(size: 14.5, weight: .semibold)).lineLimit(2) }
                            if let detail = info.detail { Text(detail).font(.ui(size: 13)).opacity(0.75).lineLimit(3) }
                        }
                        .multilineTextAlignment(.leading)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 10).padding(.vertical, 8)
                    }
                    .background(fg.opacity(0.08))
                    .clipShape(.rect(cornerRadius: 12, style: .continuous))
                    .overlay(alignment: .leading) { Rectangle().fill(fg.opacity(0.35)).frame(width: 3) }
                    .clipShape(.rect(cornerRadius: 12, style: .continuous))
                    .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .foregroundStyle(fg)
                .transition(.opacity)
            }
        }
        .task(id: url) {
            guard info?.url != url else { return }
            info = nil
            let fetched = await LinkPreviews.shared.fetch(url)
            guard !Task.isCancelled else { return }
            withAnimation(.easeOut(duration: 0.2)) { info = fetched }
        }
    }
}

extension VerticalAlignment {
    private enum BubbleBottom: AlignmentID {
        static func defaultValue(in d: ViewDimensions) -> CGFloat { d[.bottom] }
    }
    /// The bottom of a message's bubble, whatever hangs below it (reactions, time).
    static let bubbleBottom = VerticalAlignment(BubbleBottom.self)
}

/// The quick reaction leaping from a double-tapped message.
private struct Burst: View {
    let emoji: String
    @State private var go = false

    var body: some View {
        Text(emoji).font(.ui(size: 34))
            .keyframeAnimator(initialValue: BurstFrame(), trigger: go) { view, f in
                view.scaleEffect(f.scale).offset(y: f.y).opacity(f.opacity)
            } keyframes: { _ in
                KeyframeTrack(\.scale) {
                    SpringKeyframe(1.35, duration: 0.22, spring: .snappy)
                    SpringKeyframe(1, duration: 0.18)
                    LinearKeyframe(0.6, duration: 0.25)
                }
                KeyframeTrack(\.y) {
                    SpringKeyframe(-30, duration: 0.3, spring: .snappy)
                    LinearKeyframe(-46, duration: 0.35)
                }
                KeyframeTrack(\.opacity) {
                    LinearKeyframe(1, duration: 0.05)
                    LinearKeyframe(1, duration: 0.4)
                    LinearKeyframe(0, duration: 0.2)
                }
            }
            .onAppear { go = true }
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}

private struct BurstFrame {
    var scale: CGFloat = 0.3
    var y: CGFloat = 0
    var opacity: Double = 0
}

extension CGSize {
    nonisolated var longest: CGFloat { max(width, height) }
}

/// Wraps its children onto more lines when they don't fit, like text.
struct FlowRow: Layout {
    var spacing: CGFloat = 4
    /// Each line against the trailing edge, as under your own bubble.
    var trailing = false

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        let maxW = proposal.width ?? .infinity
        var x: CGFloat = 0, y: CGFloat = 0, line: CGFloat = 0, widest: CGFloat = 0
        for s in subviews {
            let size = s.sizeThatFits(.unspecified)
            if x > 0, x + size.width > maxW { y += line + spacing; x = 0; line = 0 }
            x += size.width + spacing
            line = max(line, size.height)
            widest = max(widest, x - spacing)
        }
        return CGSize(width: widest, height: y + line)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        // Into lines first, so a line can sit against the trailing edge.
        var lines: [[(LayoutSubview, CGSize)]] = [[]]
        var x: CGFloat = 0
        for s in subviews {
            let size = s.sizeThatFits(.unspecified)
            if x > 0, x + size.width > bounds.width { lines.append([]); x = 0 }
            lines[lines.count - 1].append((s, size))
            x += size.width + spacing
        }
        var y = bounds.minY
        for line in lines {
            let width = line.map(\.1.width).reduce(0, +) + spacing * CGFloat(max(0, line.count - 1))
            var x = trailing ? bounds.maxX - width : bounds.minX
            for (s, size) in line {
                s.place(at: CGPoint(x: x, y: y), proposal: ProposedViewSize(size))
                x += size.width + spacing
            }
            y += (line.map(\.1.height).max() ?? 0) + spacing
        }
    }
}

/// A message you've just sent rises from the composer into place, on a soft spring.
private struct Arrival: ViewModifier {
    let on: Bool
    let anchor: UnitPoint
    @State private var arrived = false

    func body(content: Content) -> some View {
        let lifted = on && !arrived
        content
            .scaleEffect(lifted ? 0.9 : 1, anchor: anchor)
            .offset(y: lifted ? 28 : 0)
            .opacity(lifted ? 0 : 1)
            .onAppear {
                guard on, !arrived else { return }
                withAnimation(.spring(duration: 0.42, bounce: 0.28)) { arrived = true }
            }
    }
}

/// Who has read this far, as their faces: tap for each name and when they read it.
private struct ReadBy: View {
    let readers: [TReceipt]
    let size: CGFloat
    @State private var showing = false
    @Environment(\.theme) private var theme

    private static let shown = 5

    var body: some View {
        Button { showing = true } label: {
            HStack(spacing: 6) {
                HStack(spacing: -size * 0.3) {
                    ForEach(readers.prefix(Self.shown)) { r in
                        Avatar(url: r.avatar, name: r.displayName, id: r.userId, size: size)
                            .padding(1.5).background(theme.main, in: .circle)
                    }
                }
                if readers.count > Self.shown { Text("+\(readers.count - Self.shown)") }
            }
            // A finger's worth to tap, without making the line any taller.
            .padding(.vertical, 12).padding(.horizontal, 6).contentShape(.rect).padding(.vertical, -12).padding(.horizontal, -6)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(spoken)
        .accessibilityHint("Shows when each read it")
        .popover(isPresented: $showing) {
            // Solid, as the web's popovers are: glass over a dark bubble smears it across the names.
            ReadList(readers: readers).presentationCompactAdaptation(.popover).presentationBackground(theme.float)
        }
    }

    private var spoken: String {
        let names = readers.map(\.displayName)
        return switch names.count {
        case 1: "Read by \(names[0])"
        case 2: "Read by \(names[0]) and \(names[1])"
        case 3: "Read by \(names[0]), \(names[1]) and \(names[2])"
        default: "Read by \(names[0]), \(names[1]) and \(names.count - 2) others"
        }
    }
}

/// Each person who has read this far, and when, latest first.
private struct ReadList: View {
    let readers: [TReceipt]
    @Environment(\.theme) private var theme

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                ForEach(readers) { r in
                    HStack(spacing: 10) {
                        Avatar(url: r.avatar, name: r.displayName, id: r.userId, size: 28)
                        Text(r.displayName).font(.ui(size: 15, weight: .medium)).foregroundStyle(theme.fg).lineLimit(1)
                        Spacer(minLength: 12)
                        if let d = r.date { Text(Format.when(d)).font(.ui(size: 13).monospacedDigit()).foregroundStyle(theme.subtle) }
                    }
                    .padding(.vertical, 7)
                    .accessibilityElement(children: .combine)
                }
            }
            .padding(.horizontal, Spacing.margin).padding(.vertical, 9)
        }
        .scrollBounceBehavior(.basedOnSize)
        .frame(width: 280)
        .frame(maxHeight: 360)
    }
}
