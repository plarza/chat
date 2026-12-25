import AzaList
import SwiftUI

/// Draws a line of the conversation: in bubbles, yours on the right in your colour, or in rows as on the desktop.
/// Runs off the main thread; everything it needs is in its arguments.
nonisolated enum MessageLayout {
    /// The names of what can be tapped in a message, and of the views that lie in it.
    enum Name {
        static let quote = "quote", media = "media", file = "file", link = "link", thread = "thread", retry = "retry", readers = "readers", run = "run"
        static let reaction = "reaction:", moving = "moving", video = "video", upload = "upload"
    }

    static let margin: CGFloat = 16
    static let face: CGFloat = 30
    static let rowsText: CGFloat = 16 + 38 + 12

    static func make(_ line: MessageLine, _ look: MessageLook, _ t: RowTraits) -> RowLayout {
        let row = switch line.kind {
        case .message(let e): look.rows ? rows(e, line, look, t.width) : bubble(e, line, look, t.width)
        case .notice(let text, let call): notice(text, call: call, look, t.width)
        case .run(let text, let each): run(text, each, look, t.width)
        case .day(let text): day(text, look, t.width)
        case .unread: unread(look, t.width)
        case .typing(let who): typing(who, look, t.width)
        case .replies(let n): divider(n == 0 ? "No replies yet" : n == 1 ? "1 reply" : "\(n) replies", ink: look.line, look, t.width)
        }
        return t.rightToLeft ? row.mirrored(width: t.width) : row
    }

    /// About how tall a page of messages is, from what's known without reading it. Only where the scroller's thumb is hangs
    /// on this: a page on screen is laid out, and doesn't move when this was wrong.
    static func guess(_ s: ChatPages.Shape, _ look: MessageLook, width: CGFloat, isDM: Bool) -> Double {
        let k = Double(look.scale), line = Double(look.body.lineHeightNow), em = 16.5 * k, foot = max(17, 13 * k + 4)
        var h = s.days * (24 + max(24, 14.5 * k + 8)) + s.notices * (15 * k + 8) + s.quotes * (2.2 * 15.5 * k + 14) + s.reactions * (18 * k + 8)
        h += s.tall * min(270, Double(width) - 130) + s.cards * 58
        if look.rows {
            let text = max(80, min(Double(width) - Double(rowsText) - 16, 520))
            h += s.lines(text / em) * line + s.messages * 3 + s.groups * (9 + 18 * k + 3)
        } else {
            // Yours leave more room beside them than theirs do.
            let text = max(80, Double(width) - (isDM ? 106 : 125))
            h += s.lines(text / em) * line + s.texts * 16 + s.messages * 2 + s.groups * (8 + foot + (isDM ? 0 : 9 + 7.5 * k))
        }
        return max(1, h)
    }

    // MARK: Between messages

    private static func centred(_ text: String, _ style: TextStyle, _ width: CGFloat, inset: CGFloat = 40) -> (TextLayout, CGFloat) {
        let l = TextLayout(AzaList.RichText(text), style: style, width: max(40, width - inset * 2))
        return (l, ((width - l.size.width) / 2).rounded())
    }

    private static func day(_ text: String, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let (l, x) = centred(text, look.day, width), h = max(24, l.size.height + 8)
        return RowLayout(height: 18 + h + 6, parts: [.box(CGRect(x: x - 10, y: 18, width: l.size.width + 20, height: h), corners: .init(h / 2), fill: look.sunken),
                                                    .text(l, at: CGPoint(x: x, y: 18 + (h - l.size.height) / 2))], spoken: .init(text, header: true))
    }

    private static func unread(_ look: MessageLook, _ width: CGFloat) -> RowLayout {
        var s = look.name; s.ink = look.accent
        let l = TextLayout("New", style: s, width: width), h = l.size.height + 16, y = h / 2, gap = l.size.width / 2 + 8, line = look.accent.copy(alpha: 0.5)
        return RowLayout(height: h, parts: [.box(CGRect(x: margin, y: y - 0.5, width: width / 2 - gap - margin, height: 1), fill: line),
                                            .box(CGRect(x: width / 2 + gap, y: y - 0.5, width: width / 2 - gap - margin, height: 1), fill: line),
                                            .text(l, at: CGPoint(x: (width - l.size.width) / 2, y: 8))], spoken: .init("New messages", header: true))
    }

    private static func divider(_ text: String, ink: CGColor, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let l = TextLayout(AzaList.RichText(text), style: look.day, width: width), gap = l.size.width / 2 + 10, y = 14 + l.size.height / 2
        return RowLayout(height: l.size.height + 20, parts: [.box(CGRect(x: margin, y: y, width: width / 2 - gap - margin, height: 1), fill: ink),
                                                             .box(CGRect(x: width / 2 + gap, y: y, width: width / 2 - gap - margin, height: 1), fill: ink),
                                                             .text(l, at: CGPoint(x: (width - l.size.width) / 2, y: 14))], spoken: .init(text, header: true))
    }

    private static func typing(_ who: [TEvent.Face], _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let text = who.count == 1 ? "\(who[0].name) is typing" : who.count == 2 ? "\(who[0].name) and \(who[1].name) are typing" : "Several people are typing"
        let faces = Array(who.prefix(3)), start = look.rows ? 16 + 9 : margin + 5, wide = 20 + CGFloat(faces.count - 1) * 14
        let x = max(look.rows ? rowsText : margin + face + 8 + 13, start + wide + 8)
        let l = TextLayout(AzaList.RichText(text), style: look.notice, width: width - x - 16, lines: 1), h = max(20, l.size.height)
        var parts: [RowLayout.Part] = [.text(l, at: CGPoint(x: x, y: 10 + (h - l.size.height) / 2))]
        for (i, f) in faces.enumerated() { parts.append(.image("avatar:\(f.avatar ?? "")|\(f.id)|\(f.name)", CGRect(x: start + CGFloat(i) * 14, y: 10 + (h - 20) / 2, width: 20, height: 20), radius: 10, placeholder: look.sunken)) }
        return RowLayout(height: h + 14, parts: parts, spoken: .init(text))
    }

    private static func notice(_ text: String, call: Bool, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let l = TextLayout(AzaList.RichText(text), style: look.notice, width: width - (look.rows ? rowsText + 16 : 80))
        let icon: CGFloat = call ? 18 : 0
        let x = look.rows ? rowsText : (width - l.size.width - icon) / 2
        var parts: [RowLayout.Part] = [.text(l, at: CGPoint(x: x + icon, y: 6))]
        if call { symbol("phone", CGRect(x: x, y: 6 + (l.size.height - 12) / 2, width: 12, height: 12), look.subtle, look, &parts) }
        return RowLayout(height: l.size.height + 12, parts: parts, spoken: .init(text))
    }

    private static func run(_ text: String, _ each: [String]?, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let inset: CGFloat = look.rows ? rowsText : 40, room = width - inset - (look.rows ? 16 : 40)
        let l = TextLayout(AzaList.RichText(text), style: look.notice, width: room - 16, lines: 2), h = max(32, l.size.height + 10)
        let x = look.rows ? inset : (width - l.size.width - 14) / 2
        var parts: [RowLayout.Part] = [.text(l, at: CGPoint(x: x, y: 2 + (h - l.size.height) / 2))], y = 2 + h
        symbol(each == nil ? "chevron-right" : "chevron-down", CGRect(x: x + l.size.width + 5, y: 2 + h / 2 - 4, width: 8, height: 8), look.subtle, look, &parts)
        for e in each ?? [] {
            let n = TextLayout(AzaList.RichText(e), style: look.notice, width: room)
            parts.append(.text(n, at: CGPoint(x: look.rows ? inset : (width - n.size.width) / 2, y: y))); y += n.size.height + 6
        }
        parts.append(.button(Name.run, CGRect(x: 0, y: 0, width: width, height: 2 + h), label: each == nil ? "List each one" : "Hide them"))
        return RowLayout(height: y + 2, parts: parts, spoken: .init(text, value: each == nil ? "Collapsed" : "Expanded"))
    }

    // MARK: What a message holds

    /// Something in a bubble: how large it is, and how it's drawn once it has its place.
    private struct Piece {
        var size: CGSize
        /// Runs to the bubble's sides, without its padding.
        var bleeds = false
        var draw: (CGRect, inout [RowLayout.Part]) -> Void
    }

    private struct Ink { var text, small, quote, strong, deleted, file: TextStyle; var fg: CGColor; var mine: Bool }

    private static func ink(_ look: MessageLook, mine: Bool) -> Ink {
        mine ? Ink(text: look.bodyMine, small: look.smallMine, quote: look.captionMine, strong: look.captionMine, deleted: look.deletedMine, file: look.fileMine, fg: look.mineFg, mine: true)
            : Ink(text: look.body, small: look.small, quote: look.caption, strong: look.captionStrong, deleted: look.deleted, file: look.file, fg: look.theirsFg, mine: false)
    }

    private static func words(_ rich: AzaList.RichText, _ style: TextStyle, _ width: CGFloat, alpha: Bool = false) -> Piece {
        let l = TextLayout(rich, style: style, width: width)
        return Piece(size: l.size) { r, parts in
            parts.append(.text(l, at: r.origin, selectable: true))
            for p in l.pictures { parts.append(.image(p.picture.id, p.frame.offsetBy(dx: r.minX, dy: r.minY))) }
        }
    }

    private static func labelled(_ icon: String, _ text: String, _ style: TextStyle, _ tint: CGColor, _ look: MessageLook, _ width: CGFloat) -> Piece {
        let l = TextLayout(AzaList.RichText(text), style: style, width: width - 22)
        return Piece(size: CGSize(width: l.size.width + 22, height: l.size.height)) { r, parts in
            symbol(icon, CGRect(x: r.minX, y: r.minY + (min(l.size.height, 20) - 15) / 2, width: 15, height: 15), tint, look, &parts)
            parts.append(.text(l, at: CGPoint(x: r.minX + 22, y: r.minY)))
        }
    }

    private static func attachment(_ icon: String, _ name: String, _ detail: String?, _ ink: Ink, _ look: MessageLook, _ width: CGFloat) -> Piece {
        let title = TextLayout(AzaList.RichText(name), style: ink.file, width: width - 46, lines: 1)
        var faint = ink.quote; faint.ink = ink.fg.copy(alpha: 0.65) ?? ink.fg
        let sub = detail.map { TextLayout(AzaList.RichText($0), style: faint, width: width - 46, lines: 1) }
        let h = title.size.height + (sub.map { $0.size.height + 1 } ?? 0)
        return Piece(size: CGSize(width: 46 + max(title.size.width, sub?.size.width ?? 0), height: max(40, h))) { r, parts in
            let disc = CGRect(x: r.minX, y: r.midY - 18, width: 36, height: 36)
            parts.append(.box(disc, corners: .init(18), fill: ink.fg.copy(alpha: 0.1)))
            symbol(icon, disc.insetBy(dx: 9, dy: 9), ink.fg, look, &parts)
            parts.append(.text(title, at: CGPoint(x: r.minX + 46, y: r.midY - h / 2)))
            if let sub { parts.append(.text(sub, at: CGPoint(x: r.minX + 46, y: r.midY + h / 2 - sub.size.height))) }
            parts.append(.button(Name.file, CGRect(x: r.minX, y: r.minY, width: max(r.width, 160), height: r.height), label: "Open \(name)"))
        }
    }

    private static func quote(_ q: TQuote, _ nameInk: CGColor?, _ ink: Ink, _ look: MessageLook, _ width: CGFloat) -> Piece {
        let picture: CGFloat = q.still == nil ? 0 : 34 + 8, room = width - 11 - picture
        var strong = ink.strong; if ink.mine { strong.font = strong.bold } else { strong.ink = nameInk ?? ink.fg }
        var faint = ink.quote; faint.ink = ink.fg.copy(alpha: 0.75) ?? ink.fg
        let who = TextLayout(AzaList.RichText(q.senderName ?? "Reply"), style: strong, width: room, lines: 1)
        let what = TextLayout(AzaList.RichText((q.ready ? q.text : "Loading…").replacing("\n", with: " ")), style: faint, width: room, lines: 2)
        let h = max(who.size.height + 1 + what.size.height, q.still == nil ? 0 : 34) + 4
        return Piece(size: CGSize(width: 11 + picture + max(who.size.width, what.size.width), height: h)) { r, parts in
            parts.append(.box(CGRect(x: r.minX, y: r.minY + 2, width: 3, height: h - 4), corners: .init(1.5), fill: (ink.mine ? ink.fg : look.accent).copy(alpha: 0.6)))
            if let still = q.still { parts.append(.image("media:\(still.media.json)", CGRect(x: r.minX + 11, y: r.minY + (h - 34) / 2, width: 34, height: 34), radius: 7, placeholder: ink.fg.copy(alpha: 0.1))) }
            let y = r.minY + (h - who.size.height - 1 - what.size.height) / 2
            parts.append(.text(who, at: CGPoint(x: r.minX + 11 + picture, y: y)))
            parts.append(.text(what, at: CGPoint(x: r.minX + 11 + picture, y: y + who.size.height + 1)))
            parts.append(.button(Name.quote, CGRect(x: r.minX, y: r.minY, width: max(r.width, 44), height: h), label: "Show the message this replies to"))
        }
    }

    private static func card(_ info: LinkInfo, _ ink: Ink, _ width: CGFloat) -> Piece {
        let width = min(width, 260), room = width - 20
        var faint = ink.quote; faint.ink = ink.fg.copy(alpha: 0.7) ?? ink.fg
        var strong = ink.file; strong.font = strong.bold
        let lines = [info.site.map { TextLayout(AzaList.RichText($0), style: faint, width: room, lines: 1) }, info.title.map { TextLayout(AzaList.RichText($0), style: strong, width: room, lines: 2) },
                     info.detail.map { TextLayout(AzaList.RichText($0), style: faint, width: room, lines: 3) }].compactMap { $0 }
        let picture: CGFloat = info.image == nil ? 0 : 130
        let h = picture + (lines.isEmpty ? 0 : 16 + lines.map(\.size.height).reduce(0, +) + CGFloat(lines.count - 1) * 2)
        return Piece(size: CGSize(width: width, height: h + 4)) { r, parts in
            let box = CGRect(x: r.minX, y: r.minY + 2, width: width, height: h)
            parts.append(.box(box, corners: .init(12), fill: ink.fg.copy(alpha: 0.08)))
            if let image = info.image { parts.append(.image("avatar:\(image)", CGRect(x: box.minX, y: box.minY, width: width, height: picture), radius: 12, placeholder: ink.fg.copy(alpha: 0.08))) }
            var y = box.minY + picture + 8
            for l in lines { parts.append(.text(l, at: CGPoint(x: box.minX + 10, y: y))); y += l.size.height + 2 }
            parts.append(.button(Name.link, box, label: "Open \(info.title ?? info.url.host() ?? "link")"))
        }
    }

    /// A photo or video as large as it's shown, never so narrow it can't be tapped.
    static func mediaSize(_ media: MediaRef, _ thumb: MediaRef?, width: CGFloat) -> CGSize {
        let w = CGFloat(media.width ?? thumb?.width ?? 300), h = CGFloat(media.height ?? thumb?.height ?? 200)
        let scale = min(min(width, 280) / max(w, 1), 340 / max(h, 1), 1.6)
        return CGSize(width: max(120, (w * scale).rounded()), height: max(90, (h * scale).rounded()))
    }

    private static func picture(_ e: TEvent, _ media: MediaRef, _ thumb: MediaRef?, video: Bool, radius: CGFloat, _ look: MessageLook, _ size: CGSize) -> Piece {
        Piece(size: size, bleeds: true) { r, parts in
            let blur = thumb?.blurhash ?? media.blurhash
            // A video without a still has none to fetch: the film is, once it's played.
            let source = video ? thumb : thumb ?? media
            // Under it, in the frame its row is: the small one that's on the device, or its blur.
            if source != nil || blur != nil { parts.append(.image("still:\(blur ?? "")\n\(source?.json ?? "")", r, radius: radius, placeholder: look.raised)) }
            if let source { parts.append(.image("media:\(source.json)", r, radius: radius, placeholder: nil)) }
            if video { parts.append(.island(Name.video, CGRect(x: r.midX - 26, y: r.midY - 26, width: 52, height: 52))) } else if media.animated { parts.append(.island(Name.moving, r)) }
            if e.sending, let p = e.progress, p < 1 { parts.append(.island(Name.upload, CGRect(x: r.midX - 22, y: r.midY - 22, width: 44, height: 44))) }
            parts.append(.button(Name.media, r, label: video ? "Open the video" : "Open the photo"))
        }
    }

    /// Where photos sent together go: rows of two, or of three when there are many; what's over is the wider first row.
    static func cells(_ count: Int, width: CGFloat) -> [CGRect] {
        let columns = count > 6 ? 3 : 2, gap: CGFloat = 3, side = (width - gap * CGFloat(columns - 1)) / CGFloat(columns), over = count % columns
        var out: [CGRect] = [], y: CGFloat = 0
        if over > 0 {
            let w = (width - gap * CGFloat(over - 1)) / CGFloat(over), h = over == 1 ? (width * 9 / 16).rounded() : side
            for i in 0..<over { out.append(CGRect(x: CGFloat(i) * (w + gap), y: 0, width: w, height: h)) }
            y = h + gap
        }
        for i in 0..<count - over { out.append(CGRect(x: CGFloat(i % columns) * (side + gap), y: y + CGFloat(i / columns) * (side + gap), width: side, height: side)) }
        return out
    }

    private static func grid(_ photos: [TEvent], radius: CGFloat, _ look: MessageLook, _ width: CGFloat) -> Piece {
        let cells = cells(photos.count, width: width)
        return Piece(size: CGSize(width: width, height: cells.last?.maxY ?? 0), bleeds: true) { r, parts in
            for (i, e) in photos.enumerated() {
                let media: MediaRef, thumb: MediaRef?, video: Bool
                switch e.content {
                case .image(let m, let t, _, _): (media, thumb, video) = (m, t, false)
                case .video(let m, let t, _, _): (media, thumb, video) = (m, t, true)
                default: continue
                }
                let c = cells[i].offsetBy(dx: r.minX, dy: r.minY)
                if let source = video ? thumb : thumb ?? media { parts.append(.image("media:\(source.json)", c, radius: radius, placeholder: look.raised)) }
                if video { parts.append(.island("\(Name.video):\(i)", CGRect(x: c.midX - 20, y: c.midY - 20, width: 40, height: 40))) }
                if e.sending, let p = e.progress, p < 1 { parts.append(.island("\(Name.upload):\(i)", CGRect(x: c.midX - 22, y: c.midY - 22, width: 44, height: 44))) }
                parts.append(.button("\(Name.media):\(i)", c, label: "Open \(video ? "video" : "photo") \(i + 1) of \(photos.count)"))
            }
        }
    }

    private static func pieces(_ e: TEvent, _ line: MessageLine, _ ink: Ink, _ look: MessageLook, _ width: CGFloat) -> [Piece] {
        var out: [Piece] = []
        if let q = e.replyTo { out.append(quote(q, line.quoteInk, ink, look, width)) }
        func caption(_ c: Caption?, _ width: CGFloat) { if let c { out.append(words(MessageHTML.rich(body: c.body, html: c.html), ink.text, width)) } }
        switch e.content {
        case .text(let body, let html, let kind):
            out.append(words(MessageHTML.rich(body: body, html: html, prefix: kind == .emote ? "* \(e.displayName) " : "", emphasis: kind == .emote), kind == .notice ? ink.small : ink.text, width))
        case .image(let media, let thumb, let c, _), .video(let media, let thumb, let c, _):
            let size = mediaSize(media, thumb, width: width + 24), video = if case .video = e.content { true } else { false }
            // The quote and caption wrap to the picture: the three make one bubble, the picture set into it.
            let alone = e.replyTo == nil && c == nil
            if line.photos.count > 1 {
                let wide = min(width + 24, 280)
                if let q = e.replyTo { out = [quote(q, line.quoteInk, ink, look, wide - 20)] }
                out.append(grid(line.photos, radius: alone ? 19 : 16, look, wide)); caption(c, wide - 20)
                break
            }
            if let q = e.replyTo { out = [quote(q, line.quoteInk, ink, look, size.width - 20)] }
            out.append(picture(e, media, thumb, video: video, radius: alone ? 19 : 16, look, size))
            caption(c, size.width - 20)
        case .file(_, let name, let size, let c):
            out.append(attachment(FileIcon.of(name), name, size.map { ByteCountFormatter.string(fromByteCount: Int64($0), countStyle: .file) }, ink, look, width)); caption(c, width)
        case .audio(_, let name, let voice, let c):
            out.append(attachment("audio-lines", voice ? "Voice message" : name, e.duration.map(clock), ink, look, width)); caption(c, width)
        case .redacted: out.append(labelled("trash", "Message deleted", ink.deleted, ink.deleted.ink, look, width))
        case .utd(let why): out.append(labelled("lock", why, ink.deleted, ink.deleted.ink, look, width))
        case .poll(let question, let answers):
            out.append(labelled("chart-bar", question, ink.file, ink.fg, look, width))
            for a in answers { out.append(words(AzaList.RichText("• \(a)"), ink.small, width)) }
        case .location(let body): out.append(labelled("map-pin", body.isEmpty ? "Location" : body, ink.text, ink.fg, look, width))
        default:
            let text = Convert.preview(e.content)
            out.append(words(AzaList.RichText(text.isEmpty ? "Unsupported message" : text), ink.deleted, width))
        }
        if let link = line.link { out.append(card(link, ink, width)) }
        return out
    }

    // MARK: Bubbles

    private static func corners(mine: Bool, _ line: MessageLine) -> RowLayout.Corners {
        let big: CGFloat = 19, small: CGFloat = 6
        return mine ? .init(topLeft: big, topRight: line.grouped ? small : big, bottomLeft: big, bottomRight: line.tail ? big : small)
            : .init(topLeft: line.grouped ? small : big, topRight: big, bottomLeft: line.tail ? big : small, bottomRight: big)
    }

    private static func bubble(_ e: TEvent, _ line: MessageLine, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let mine = e.isOwn, faces = !mine && !line.isDM
        let left = margin + (faces ? face + 8 : 0), most = mine ? width - margin - 56 - margin : width - left - margin - 40
        var ink = ink(look, mine: mine)
        // Your name on its own tint, light enough to read.
        if line.forYou, look.dark { ink.text.mention = mix(look.mention, 0.45, look.fg) }
        var parts: [RowLayout.Part] = [], y: CGFloat = line.grouped ? 2 : 10
        if line.highlighted { parts.append(.box(.zero, fill: nil)) }

        if faces, !line.grouped {
            var s = look.name; s.ink = line.ink ?? look.subtle
            let l = TextLayout(AzaList.RichText(e.displayName), style: s, width: most, lines: 1)
            parts.append(.text(l, at: CGPoint(x: left + 13, y: y))); y += l.size.height + 3
        }
        let top = y
        let box = frame(e, line, ink, look, most: most, at: top, mine: mine, left: left, width: width, parts: &parts)
        y = box.maxY

        if faces, line.tail {
            let r = CGRect(x: margin, y: box.maxY - face, width: face, height: face)
            parts.append(.image(avatar(e), r, radius: face / 2, placeholder: look.sunken))
        }
        y = under(e, line, look, y: y, left: left, most: most, trailing: mine ? width - margin : nil, parts: &parts)
        if line.highlighted { parts[0] = .box(CGRect(x: 0, y: 0, width: width, height: y), fill: look.accent.copy(alpha: 0.14)) }
        return RowLayout(height: y, parts: parts, spoken: spoken(e, line), lift: (box, bare(e) ? .init(8) : corners(mine: mine, line)))
    }

    /// Stickers and large emoji have no bubble.
    static func bare(_ e: TEvent) -> Bool {
        switch e.content {
        case .sticker: true
        case .text(let body, let html, _): e.jumbo || (html != nil && MessageHTML.onlyEmotes(MessageHTML.rich(body: body, html: html)))
        default: false
        }
    }

    private static func frame(_ e: TEvent, _ line: MessageLine, _ ink: Ink, _ look: MessageLook, most: CGFloat, at top: CGFloat, mine: Bool, left: CGFloat, width: CGFloat, parts: inout [RowLayout.Part]) -> CGRect {
        func x(_ w: CGFloat) -> CGFloat { mine ? width - margin - w : left }
        if bare(e) {
            var y = top
            if let q = e.replyTo {
                let p = quote(q, line.quoteInk, ink, look, most - 24), r = CGRect(x: x(p.size.width + 24), y: y, width: p.size.width + 24, height: p.size.height + 12)
                parts.append(.box(r, corners: .init(14), fill: mine ? look.mine : look.theirs)); p.draw(r.insetBy(dx: 12, dy: 6), &parts); y = r.maxY + 4
            }
            switch e.content {
            case .sticker(let media, _):
                let w = CGFloat(media.width ?? 160), h = CGFloat(media.height ?? 160), k = 160 / max(w, h, 1), size = CGSize(width: w * k, height: h * k)
                let r = CGRect(x: x(size.width), y: y, width: size.width, height: size.height)
                parts.append(.image("media:\(media.json)", r)); if media.animated { parts.append(.island(Name.moving, r)) }
                return r
            default:
                guard case .text(let body, let html, _) = e.content else { return .zero }
                let l = TextLayout(MessageHTML.rich(body: body, html: html), style: look.jumbo, width: most), at = CGPoint(x: x(l.size.width), y: y + 2)
                parts.append(.text(l, at: at)); for p in l.pictures { parts.append(.image(p.picture.id, p.frame.offsetBy(dx: at.x, dy: at.y))) }
                return CGRect(x: at.x, y: y, width: l.size.width, height: l.size.height + 4)
            }
        }
        let all = pieces(e, line, ink, look, most - 26), pad: CGFloat = 13, gap: CGFloat = 5
        let alone = all.count == 1, edge: CGFloat = alone ? 0 : 3
        let w = all.map { $0.size.width + ($0.bleeds ? edge * 2 : pad * 2) }.max() ?? 0
        var h: CGFloat = 0
        for (i, p) in all.enumerated() { h += p.size.height + (p.bleeds ? edge * (i == 0 || i == all.count - 1 ? 1 : 0) : (i == 0 ? 8 : gap) + (i == all.count - 1 ? 8 : all[i + 1].bleeds ? 8 : 0)) }
        let r = CGRect(x: x(w), y: top, width: w, height: h), c = alone && all[0].bleeds ? RowLayout.Corners(19) : corners(mine: mine, line)
        parts.append(.box(r, corners: c, fill: line.forYou && !mine ? (look.dark ? mix(look.accent, 0.3, look.theirs) : mix(look.accent, 0.16, look.main)) : mine ? look.mine : look.theirs))
        var y = top
        for (i, p) in all.enumerated() {
            if p.bleeds {
                if i == 0 { y += edge }
                p.draw(CGRect(x: r.midX - p.size.width / 2, y: y, width: p.size.width, height: p.size.height), &parts); y += p.size.height
            } else {
                y += i == 0 ? 8 : gap
                p.draw(CGRect(x: r.minX + pad, y: y, width: w - pad * 2, height: p.size.height), &parts); y += p.size.height
                if i == all.count - 1 || all[i + 1].bleeds { y += 8 }
            }
        }
        if e.sending { parts.append(.box(r, corners: c, fill: look.main.copy(alpha: 0.35))) }
        return r
    }

    // MARK: Rows

    private static func rows(_ e: TEvent, _ line: MessageLine, _ look: MessageLook, _ width: CGFloat) -> RowLayout {
        let left = rowsText, most = width - left - 16
        var ink = ink(look, mine: false); ink.fg = look.fg
        var parts: [RowLayout.Part] = [], y: CGFloat = line.grouped ? 3 : 12
        parts.append(.box(.zero, fill: nil))
        if !line.grouped {
            let r = CGRect(x: 16, y: y, width: 38, height: 38)
            parts.append(.image(avatar(e), r, radius: 19, placeholder: look.sunken))
            var s = look.file; s.font = s.bold; s.ink = line.ink ?? look.fg
            let name = TextLayout(AzaList.RichText(e.displayName), style: s, width: most - 60, lines: 1), time = TextLayout(AzaList.RichText(Format.time(e.date)), style: look.foot, width: 80)
            parts.append(.text(name, at: CGPoint(x: left, y: y))); parts.append(.text(time, at: CGPoint(x: left + name.size.width + 8, y: y + name.firstBaseline - time.firstBaseline)))
            if line.pinned { symbol("pin", CGRect(x: left + name.size.width + time.size.width + 14, y: y + 5, width: 10, height: 10), look.subtle, look, &parts) }
            y += name.size.height + 3
        }
        let top = y
        var right = left
        if bare(e) {
            let r = frame(e, line, ink, look, most: most, at: y, mine: false, left: left, width: width, parts: &parts); y = r.maxY; right = r.maxX
        } else {
            for p in pieces(e, line, ink, look, min(most, 520)) {
                p.draw(CGRect(x: left, y: y, width: p.size.width, height: p.size.height), &parts); y += p.size.height + 4; right = max(right, left + p.size.width)
            }
            y -= 4
        }
        let box = CGRect(x: left - 6, y: top - 3, width: max(44, right - left) + 12, height: y - top + 6)
        y = under(e, line, look, y: y, left: left - 13, most: most, trailing: nil, parts: &parts)
        if line.highlighted || line.forYou { parts[0] = .box(CGRect(x: 0, y: line.grouped ? 0 : 6, width: width, height: y - (line.grouped ? 0 : 6)), fill: look.accent.copy(alpha: 0.12)) }
        return RowLayout(height: y, parts: parts, spoken: spoken(e, line), lift: (box, .init(12)))
    }

    // MARK: Under a message

    /// Reactions on the bubble's edge, the thread it began, and where it stands.
    private static func under(_ e: TEvent, _ line: MessageLine, _ look: MessageLook, y start: CGFloat, left: CGFloat, most: CGFloat, trailing: CGFloat?, parts: inout [RowLayout.Part]) -> CGFloat {
        var y = start
        if !e.reactions.isEmpty {
            y -= look.rows ? -4 : 6
            let h: CGFloat = max(28, look.count.lineHeightNow + 10)
            var lines: [[(TReaction, TextLayout?, TextLayout, CGFloat)]] = [[]], used: CGFloat = 0
            for r in e.reactions {
                let custom = r.key.hasPrefix("mxc://"), n = TextLayout(AzaList.RichText("\(r.count)"), style: r.mine ? look.countMine : look.count, width: 80)
                var es = look.small; es.scale = look.scale
                let emoji = custom ? nil : TextLayout(AzaList.RichText(r.key), style: es, width: 120, lines: 1), w = max(44, 18 + (emoji?.size.width ?? 18) + 4 + n.size.width)
                if used > 0, used + w > most - 8 { lines.append([]); used = 0 }
                lines[lines.count - 1].append((r, emoji, n, w)); used += w + 4
            }
            for l in lines {
                let total = l.map(\.3).reduce(0, +) + CGFloat(l.count - 1) * 4
                var x = trailing.map { $0 - 8 - total } ?? left + (look.rows ? 13 : 8)
                for (r, emoji, n, w) in l {
                    let box = CGRect(x: x, y: y, width: w, height: h)
                    parts.append(.box(box, corners: .init(h / 2), fill: r.mine ? mix(look.accent, 0.16, look.main) : look.main, stroke: r.mine ? look.accent.copy(alpha: 0.5) : look.lineStrong))
                    let inner = (emoji?.size.width ?? 18) + 4 + n.size.width, at = x + (w - inner) / 2
                    if let emoji { parts.append(.text(emoji, at: CGPoint(x: at, y: y + (h - emoji.size.height) / 2))) }
                    else { parts.append(.image("emote:\(r.key)", CGRect(x: at, y: y + (h - 18) / 2, width: 18, height: 18))) }
                    parts.append(.text(n, at: CGPoint(x: at + inner - n.size.width, y: y + (h - n.size.height) / 2)))
                    parts.append(.button(Name.reaction + r.key, box, label: "\(r.key.hasPrefix("mxc://") ? "Custom emoji" : r.key) \(r.count)\(r.mine ? ", including you" : "")"))
                    x += w + 4
                }
                y += h + 4
            }
        }
        if e.threadCount > 0, !line.inThread {
            y += 2
            let count = TextLayout(AzaList.RichText([.init(e.threadCount == 1 ? "1 reply" : "\(e.threadCount) replies", .bold, ink: "accent")]), style: look.caption, width: 160)
            let latest = e.threadLatest.map { TextLayout(AzaList.RichText([.init($0.replacing("\n", with: " "), ink: "muted")]), style: look.caption, width: max(40, most - count.size.width - 60), lines: 1) }
            let faces: CGFloat = e.threadFace == nil ? 0 : 26, w = faces + count.size.width + (latest.map { $0.size.width + 6 } ?? 0) + 14, h: CGFloat = 30
            var x = trailing.map { $0 - 8 - w } ?? left + 13
            let box = CGRect(x: x, y: y, width: w, height: h)
            if let f = e.threadFace { parts.append(.image("avatar:\(f.avatar ?? "")|\(f.id)|\(f.name)", CGRect(x: x, y: y + 5, width: 20, height: 20), radius: 10, placeholder: look.sunken)); x += faces }
            parts.append(.text(count, at: CGPoint(x: x, y: y + (h - count.size.height) / 2))); x += count.size.width + 6
            if let latest { parts.append(.text(latest, at: CGPoint(x: x, y: y + (h - latest.size.height) / 2))); x += latest.size.width + 5 }
            symbol("chevron-right", CGRect(x: x, y: y + h / 2 - 4, width: 8, height: 8), look.subtle, look, &parts)
            parts.append(.button(Name.thread, box, label: e.threadCount == 1 ? "1 reply, open the thread" : "\(e.threadCount) replies, open the thread"))
            y += h
        }
        if e.failed {
            var s = look.caption; s.ink = look.danger
            let l = TextLayout(AzaList.RichText([.init("Not sent · "), .init("Try again", .bold)]), style: s, width: most), w = l.size.width + 18, x = trailing.map { $0 - 6 - w } ?? left + 13
            symbol("circle-alert", CGRect(x: x, y: y + 9, width: 13, height: 13), look.danger, look, &parts)
            parts.append(.text(l, at: CGPoint(x: x + 18, y: y + 15.5 - l.size.height / 2)))
            parts.append(.button(Name.retry, CGRect(x: x, y: y, width: w, height: 31), label: "Not sent. Try again"))
            return y + 31
        }
        // Where it stands: on its way, sent, or seen, under your latest; the time under each run.
        var words: [String] = []
        if line.tail || line.pinned, !look.rows { words.append(Format.time(e.date)) }
        if e.edited { words.append("Edited") }
        var state: String?
        if e.isOwn, e.sending { state = "clock"; words = [e.progress.map { "Sending \(Int(($0 * 100).rounded()))%" } ?? "Sending"] }
        else if e.isOwn, line.latestOwn { state = line.seen == 0 ? "check" : nil; words.append(line.seen == 0 ? "Sent" : line.isDM ? "Seen" : "Seen by \(line.seen)") }
        let readers = line.latestOwn ? [] : Array(e.readBy.prefix(5))
        guard !words.isEmpty || !readers.isEmpty else { return y }
        let l = TextLayout(AzaList.RichText(words.joined(separator: " · ")), style: look.foot, width: most), h = max(17, l.size.height + 4)
        let facesWide = readers.isEmpty ? 0 : 14 + CGFloat(readers.count - 1) * 17 + (words.isEmpty ? 0 : 5), w = (line.pinned && !look.rows ? 13 : 0) + (state == nil ? 0 : 13) + l.size.width + facesWide
        var x = trailing.map { $0 - 6 - w } ?? left + 13
        let whole = CGRect(x: x, y: y, width: w, height: h)
        if line.pinned, !look.rows { symbol("pin", CGRect(x: x, y: y + h / 2 - 5, width: 10, height: 10), look.subtle, look, &parts); x += 13 }
        if let state { symbol(state, CGRect(x: x, y: y + h / 2 - 4.5, width: 10, height: 10), look.subtle, look, &parts); x += 13 }
        parts.append(.text(l, at: CGPoint(x: x, y: y + (h - l.size.height) / 2 + 1))); x += l.size.width + (words.isEmpty ? 0 : 5)
        for r in readers { parts.append(.image("avatar:\(r.avatar ?? "")|\(r.userId)|\(r.displayName)", CGRect(x: x, y: y + h / 2 - 6, width: 14, height: 14), radius: 7, placeholder: look.sunken)); x += 17 }
        if !e.readBy.isEmpty || (line.latestOwn && line.seen > 0) { parts.append(.button(Name.readers, whole, label: "Seen by \(max(line.seen, e.readBy.count))")) }
        return y + h
    }

    // MARK: Small things

    static func avatar(_ e: TEvent) -> String { "avatar:\(e.senderAvatar ?? "")|\(e.senderId)|\(e.displayName)" }

    static func clock(_ s: Double) -> String { let n = Int(s.rounded()); return String(format: "%d:%02d", n / 60, n % 60) }

    private static func symbol(_ name: String, _ r: CGRect, _ tint: CGColor, _ look: MessageLook, _ parts: inout [RowLayout.Part]) {
        guard let image = look.icons.images[name] else { return }
        let k = min(r.width / CGFloat(image.width), r.height / CGFloat(image.height)), size = CGSize(width: CGFloat(image.width) * k, height: CGFloat(image.height) * k)
        parts.append(.icon(image, CGRect(x: r.midX - size.width / 2, y: r.midY - size.height / 2, width: size.width, height: size.height), tint: tint))
    }

    /// `a` over `b`, solid: a translucent bubble would show what's under a lifted one.
    private static func mix(_ a: CGColor, _ k: CGFloat, _ b: CGColor) -> CGColor {
        let s = CGColorSpace(name: CGColorSpace.sRGB)!
        guard let x = a.converted(to: s, intent: .defaultIntent, options: nil)?.components, let y = b.converted(to: s, intent: .defaultIntent, options: nil)?.components, x.count > 2, y.count > 2 else { return a }
        return CGColor(srgbRed: x[0] * k + y[0] * (1 - k), green: x[1] * k + y[1] * (1 - k), blue: x[2] * k + y[2] * (1 - k), alpha: 1)
    }

    private static func spoken(_ e: TEvent, _ line: MessageLine) -> RowLayout.Spoken {
        let who = e.isOwn ? "You" : e.displayName
        let what = switch e.content {
        case .image where line.photos.count > 1, .video where line.photos.count > 1: "\(line.photos.count) photos\(e.content.caption.map { ": \($0.body)" } ?? "")"
        case .image: "Photo\(e.content.caption.map { ": \($0.body)" } ?? "")"
        case .video: "Video\(e.content.caption.map { ": \($0.body)" } ?? "")"
        case .sticker(_, let body): "Sticker: \(body)"
        default: Convert.preview(e.content)
        }
        var more = [Format.time(e.date)]
        if e.edited { more.append("edited") }
        if line.pinned { more.append("pinned") }
        if line.forYou { more.append("mentions you") }
        if e.isOwn { more.append(e.failed ? "not sent" : e.sending ? "sending" : line.seen > 0 ? "seen by \(line.seen)" : "sent") }
        return .init("\(who): \(what)", value: more.joined(separator: ", "), identifier: "message")
    }
}

nonisolated private extension TextStyle {
    var lineHeightNow: CGFloat { lineHeight > 0 ? lineHeight : CTFontGetAscent(font) + CTFontGetDescent(font) }
}
