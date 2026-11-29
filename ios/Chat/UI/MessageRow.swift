import SwiftUI

/// One message in bubbles, as the web app shows them on a phone: yours on the right in your
/// colour, everyone else's on the left with the avatar at the end of a run.
struct MessageRow: View, Equatable {
    let event: TEvent
    let grouped: Bool
    let tail: Bool
    let isDM: Bool
    let inThread: Bool
    var onReact: (String) -> Void
    var onReply: () -> Void
    var onEdit: () -> Void
    var onDelete: () -> Void
    var onRetry: () -> Void
    var onThread: () -> Void
    var onView: (MediaRef) -> Void

    @Environment(\.theme) private var theme

    nonisolated static func == (a: MessageRow, b: MessageRow) -> Bool {
        a.event == b.event && a.grouped == b.grouped && a.tail == b.tail && a.isDM == b.isDM && a.inThread == b.inThread
    }

    var body: some View {
        if event.content.isEvent {
            notice
        } else {
            message
        }
    }

    private var notice: some View {
        HStack(spacing: 6) {
            if case .call = event.content { Image(systemName: "phone.fill").font(.system(size: 11)) }
            Text(Convert.preview(event.content))
        }
        .font(.system(size: 12.5))
        .foregroundStyle(theme.subtle)
        .multilineTextAlignment(.center)
        .frame(maxWidth: .infinity)
        .padding(.horizontal, 40)
        .padding(.vertical, 6)
    }

    private var message: some View {
        HStack(alignment: .bottom, spacing: 8) {
            if event.isOwn { Spacer(minLength: 56) }
            if !event.isOwn, !isDM {
                Group {
                    if tail { Avatar(url: event.senderAvatar, name: event.displayName, id: event.senderId, size: 30) }
                    else { Color.clear }
                }
                .frame(width: 30, height: 30)
            }
            VStack(alignment: event.isOwn ? .trailing : .leading, spacing: 3) {
                if !event.isOwn, !isDM, !grouped {
                    Text(event.displayName)
                        .font(.system(size: 12.5, weight: .medium))
                        .foregroundStyle(theme.subtle)
                        .padding(.horizontal, 12)
                }
                bubble
                    .contextMenu { menu }
                if !event.reactions.isEmpty { reactions }
                if event.threadCount > 0, !inThread { threadLink }
                if event.failed {
                    Button(action: onRetry) {
                        Label("Not sent · Retry", systemImage: "exclamationmark.circle").font(.system(size: 12, weight: .medium)).foregroundStyle(theme.danger)
                    }
                    .buttonStyle(.plain)
                }
            }
            if !event.isOwn { Spacer(minLength: 40) }
        }
        .padding(.horizontal, 10)
        .padding(.top, grouped ? 2 : 10)
    }

    @ViewBuilder private var bubble: some View {
        let mine = event.isOwn
        let fg = mine ? theme.mineFg : theme.theirsFg
        let corners = Self.corners(mine: mine, grouped: grouped, tail: tail)
        switch event.content {
        case .image(let media, let thumb, let caption, _), .video(let media, let thumb, let caption, _):
            VStack(alignment: .leading, spacing: 0) {
                mediaView(media: media, thumb: thumb, video: { if case .video = event.content { true } else { false } }())
                if let caption, !caption.isEmpty {
                    Text(caption).font(.system(size: 16.5)).padding(.horizontal, 12).padding(.vertical, 8)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(mine ? theme.mine : theme.theirs).foregroundStyle(fg)
                }
            }
            .clipShape(corners)
            .opacity(event.sending ? 0.6 : 1)
        case .sticker(let media, _):
            RemoteImage(json: media.json, size: 160) { theme.raised }
                .frame(width: 160, height: 160).clipShape(.rect(cornerRadius: 12))
        case .text(_, _, _) where event.jumbo:
            Text(Convert.preview(event.content)).font(.system(size: 44)).padding(.vertical, 2)
        default:
            VStack(alignment: .leading, spacing: 4) {
                if let q = event.replyTo { quote(q, mine: mine) }
                content(fg: fg)
            }
            .padding(.horizontal, 12)
            .padding(.top, 7)
            .padding(.bottom, 8)
            .background(mine ? theme.mine : theme.theirs, in: corners)
            .foregroundStyle(fg)
            .opacity(event.sending ? 0.7 : 1)
        }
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
            let text = Text(RichText.attributed(body: body, html: html, mention: event.isOwn ? fg : theme.mention, code: fg.opacity(0.12)))
            HStack(alignment: .lastTextBaseline, spacing: 6) {
                (kind == .emote ? Text("* \(event.displayName) ").italic() + text.italic() : text)
                    .font(.system(size: 16.5))
                    .tint(event.isOwn ? fg : theme.accent)
                    .textSelection(.disabled)
                if event.edited { Text("edited").font(.system(size: 11)).foregroundStyle(fg.opacity(0.6)) }
            }
            .opacity(kind == .notice ? 0.75 : 1)
        case .file(_, let filename, let size):
            attachment(icon: "doc", name: filename, detail: size.map { ByteCountFormatter.string(fromByteCount: Int64($0), countStyle: .file) }, fg: fg)
        case .audio(_, let filename, let voice):
            attachment(icon: "waveform", name: voice ? "Voice message" : filename, detail: nil, fg: fg)
        case .redacted:
            Label("Message deleted", systemImage: "trash").font(.system(size: 15).italic()).opacity(0.6)
        case .utd(let reason):
            Label(reason, systemImage: "lock").font(.system(size: 15).italic()).opacity(0.6)
        case .poll(let q, let answers):
            VStack(alignment: .leading, spacing: 6) {
                Label(q, systemImage: "chart.bar").font(.system(size: 16, weight: .semibold))
                ForEach(answers, id: \.self) { a in Text("• \(a)").font(.system(size: 15)) }
            }
        case .location(let body):
            Label(body, systemImage: "mappin.and.ellipse").font(.system(size: 16))
        default:
            Text(Convert.preview(event.content).isEmpty ? "Unsupported message" : Convert.preview(event.content))
                .font(.system(size: 15).italic()).opacity(0.6)
        }
    }

    private func attachment(icon: String, name: String, detail: String?, fg: Color) -> some View {
        HStack(spacing: 10) {
            Image(systemName: icon).font(.system(size: 17))
                .frame(width: 36, height: 36).background(fg.opacity(0.1), in: .circle)
            VStack(alignment: .leading, spacing: 1) {
                Text(name).font(.system(size: 15, weight: .medium)).lineLimit(1)
                if let detail { Text(detail).font(.system(size: 12)).opacity(0.6) }
            }
        }
        .padding(.vertical, 2)
    }

    private func mediaView(media: MediaRef, thumb: MediaRef?, video: Bool) -> some View {
        let w = CGFloat(media.width ?? thumb?.width ?? 300), h = CGFloat(media.height ?? thumb?.height ?? 200)
        let maxW: CGFloat = 250, maxH: CGFloat = 320
        let scale = min(maxW / max(w, 1), maxH / max(h, 1), 1.6)
        let size = CGSize(width: max(120, w * scale), height: max(90, h * scale))
        return Button { if !video { onView(media) } } label: {
            RemoteImage(json: (thumb ?? media).json, size: max(size.width, size.height)) { theme.raised }
                .frame(width: size.width, height: size.height)
                .overlay { if video { Image(systemName: "play.fill").font(.system(size: 22)).foregroundStyle(.white).frame(width: 52, height: 52).background(.black.opacity(0.4), in: .circle) } }
                .contentShape(.rect)
        }
        .buttonStyle(.plain)
    }

    private func quote(_ q: TQuote, mine: Bool) -> some View {
        HStack(spacing: 8) {
            Capsule().fill((mine ? theme.mineFg : theme.accent).opacity(0.6)).frame(width: 3)
            VStack(alignment: .leading, spacing: 1) {
                Text(q.senderName ?? "Reply").font(.system(size: 13, weight: .semibold))
                Text(q.ready ? q.text : "Loading…").font(.system(size: 13)).lineLimit(2).opacity(0.75)
            }
        }
        .padding(.vertical, 2)
        .fixedSize(horizontal: false, vertical: true)
    }

    private var reactions: some View {
        HStack(spacing: 4) {
            ForEach(event.reactions) { r in
                Button { onReact(r.key) } label: {
                    HStack(spacing: 4) {
                        Text(r.key).font(.system(size: 15))
                        Text("\(r.count)").font(.system(size: 12.5, weight: .semibold).monospacedDigit())
                            .foregroundStyle(r.mine ? theme.accent : theme.muted)
                    }
                    .padding(.horizontal, 9)
                    .frame(height: 28)
                    .background(r.mine ? theme.accent.opacity(0.14) : theme.main, in: .capsule)
                    .overlay(Capsule().stroke(r.mine ? theme.accent.opacity(0.45) : theme.line, lineWidth: 1))
                }
                .buttonStyle(.plain)
            }
        }
        .padding(.horizontal, 2)
    }

    private var threadLink: some View {
        Button(action: onThread) {
            HStack(spacing: 6) {
                Image(systemName: "bubble.left.and.bubble.right").font(.system(size: 12, weight: .medium))
                Text(event.threadCount == 1 ? "1 reply" : "\(event.threadCount) replies").font(.system(size: 13, weight: .semibold))
                if let latest = event.threadLatest { Text(latest).font(.system(size: 13)).foregroundStyle(theme.subtle).lineLimit(1) }
                Image(systemName: "chevron.right").font(.system(size: 10, weight: .bold)).foregroundStyle(theme.subtle)
            }
            .padding(.horizontal, 12)
            .frame(height: 30)
            .overlay(Capsule().stroke(theme.lineStrong, lineWidth: 1))
            .foregroundStyle(theme.fg)
        }
        .buttonStyle(.plain)
    }

    @ViewBuilder private var menu: some View {
        if event.eventId != nil {
            ControlGroup {
                ForEach(["👍", "❤️", "😂", "😮", "🙏"], id: \.self) { e in Button(e) { onReact(e) } }
            }
            .controlGroupStyle(.compactMenu)
        }
        if event.canReply { Button("Reply", systemImage: "arrowshape.turn.up.left", action: onReply) }
        if !inThread, event.eventId != nil { Button("Reply in thread", systemImage: "bubble.left.and.bubble.right", action: onThread) }
        if event.editable, case .text = event.content { Button("Edit", systemImage: "pencil", action: onEdit) }
        if case .text(let body, _, _) = event.content {
            Button("Copy", systemImage: "doc.on.doc") { UIPasteboard.general.string = body }
        }
        if event.failed { Button("Retry", systemImage: "arrow.clockwise", action: onRetry) }
        if event.isOwn, event.content != .redacted { Button("Delete", systemImage: "trash", role: .destructive, action: onDelete) }
    }
}

/// A photo, full screen: pinch to zoom, drag down to close.
struct ImageViewer: View {
    let media: MediaRef
    @Environment(\.dismiss) private var dismiss
    @State private var zoom: CGFloat = 1
    @State private var drag: CGSize = .zero

    var body: some View {
        ZStack {
            Color.black.opacity(1 - min(abs(drag.height) / 400, 0.6)).ignoresSafeArea()
            RemoteImage(json: media.json, size: nil) { ProgressView().tint(.white) }
                .scaledToFit()
                .scaleEffect(zoom)
                .offset(drag)
                .gesture(MagnifyGesture().onChanged { zoom = max(1, $0.magnification) }.onEnded { _ in withAnimation(.snappy) { zoom = 1 } })
                .simultaneousGesture(DragGesture().onChanged { if zoom == 1 { drag = $0.translation } }.onEnded { v in
                    if abs(v.translation.height) > 120 { dismiss() } else { withAnimation(.snappy) { drag = .zero } }
                })
        }
        .overlay(alignment: .topTrailing) {
            Button { dismiss() } label: {
                Image(systemName: "xmark").font(.system(size: 15, weight: .bold)).foregroundStyle(.white)
                    .frame(width: 40, height: 40).background(.white.opacity(0.18), in: .circle)
            }
            .padding(16)
        }
    }
}
