import SwiftUI

/// A custom emoji in a message: its mxc:// address, on the text that stands in for it.
nonisolated enum EmoteKey: AttributedStringKey {
    typealias Value = String
    static let name = "chat.emote"
}

/// A message's text with its custom emoji drawn in the line, once they've loaded (until then, their
/// names); alone, they're large.
struct MessageText: View {
    let text: AttributedString
    var italic = false
    var prefix = ""
    @State private var images: [String: UIImage] = [:]

    private var urls: [String] { Array(Set(text.runs.compactMap { $0[EmoteKey.self] })).sorted() }
    private var alone: Bool {
        text.runs.allSatisfy { $0[EmoteKey.self] != nil || text[$0.range].characters.allSatisfy(\.isWhitespace) }
            && text.runs.contains { $0[EmoteKey.self] != nil } && text.characters.count <= 200
    }

    var body: some View {
        let urls = urls
        if urls.isEmpty {
            join(prefix.isEmpty ? Text(text) : Text("\(prefix)\(text)"))
        } else {
            let height = TextScale.scaled(alone && prefix.isEmpty ? 44 : 22)
            join(inline(height: height))
                .task(id: urls) {
                    images = images.filter { urls.contains($0.key) }
                    for url in urls where images[url] == nil {
                        let image = await Media.shared.image(mxc: url, size: 48)
                        guard !Task.isCancelled else { return }
                        images[url] = image
                    }
                }
        }
    }

    private func inline(height: CGFloat) -> Text {
        var parts = LocalizedStringKey.StringInterpolation(literalCapacity: 0, interpolationCount: text.runs.count)
        parts.appendInterpolation(Text(verbatim: prefix))
        for run in text.runs {
            if let url = run[EmoteKey.self],
               let image = images[url] ?? Media.shared.cached(Media.key(mxc: url, json: nil, size: 48)) {
                let fitted = Self.fit(image, url: url, height)
                parts.appendInterpolation(Text(Image(uiImage: fitted)).baselineOffset(-height * 0.22))
            } else {
                parts.appendInterpolation(Text(AttributedString(text[run.range])))
            }
        }
        return Text(LocalizedStringKey(stringInterpolation: parts))
    }

    static func clear() { sized.removeAllObjects() }

    private func join(_ t: Text) -> Text { italic ? t.italic() : t }

    private static let sized: NSCache<NSString, UIImage> = { let c = NSCache<NSString, UIImage>(); c.countLimit = 300; return c }()

    /// In a line of text an image is drawn at its own size: it's made to the line's.
    private static func fit(_ image: UIImage, url: String, _ height: CGFloat) -> UIImage {
        let key = "\(url)#\(height)" as NSString
        if let hit = sized.object(forKey: key) { return hit }
        let size = CGSize(width: min(height * 3, image.size.width / max(image.size.height, 1) * height), height: height)
        let out = UIGraphicsImageRenderer(size: size).image { _ in image.draw(in: CGRect(origin: .zero, size: size)) }
        sized.setObject(out, forKey: key)
        return out
    }
}

/// A message body as styled text: the HTML Matrix clients send (the safe subset), or the plain
/// body with its links found. Parsed once per message and cached.
nonisolated enum RichText {
    nonisolated(unsafe) private static let cache: NSCache<NSString, Box> = { let c = NSCache<NSString, Box>(); c.countLimit = 3000; return c }()
    private final class Box { let value: AttributedString; init(_ v: AttributedString) { value = v } }

    static func clear() { cache.removeAllObjects() }

    /// `style` names the colours passed in (theme and whose bubble), so a cached body never shows
    /// another theme's or bubble's colours.
    static func attributed(body: String, html: String?, style: String, mention: Color, code: Color, quote: Color) -> AttributedString {
        let key = html.map { "html:\(style)\u{1F}\($0)" } ?? "plain:" + body
        if let hit = cache.object(forKey: key as NSString) { return hit.value }
        let out = html.map { parse($0, mention: mention, code: code, quote: quote) } ?? plain(body)
        cache.setObject(Box(out), forKey: key as NSString)
        return out
    }

    private static let linkFinder = try? NSDataDetector(types: NSTextCheckingResult.CheckingType.link.rawValue)

    static func plain(_ text: String) -> AttributedString {
        var out = AttributedString(text)
        guard let finder = linkFinder else { return out }
        let ns = text as NSString
        for m in finder.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            guard let url = m.url, let r = Range(m.range, in: text), let ar = Range(r, in: out) else { continue }
            out[ar].link = url
            out[ar].underlineStyle = .single
        }
        return out
    }

    /// A small HTML reader: enough for what Matrix allows in messages.
    static func parse(_ html: String, mention: Color, code: Color, quote quoteColor: Color) -> AttributedString {
        var out = AttributedString()
        var bold = 0, italic = 0, mono = 0, strike = 0, underline = 0, quote = 0
        var links: [URL?] = []
        var lists: [(ordered: Bool, n: Int)] = []
        var skip = 0, pre = 0
        var i = html.startIndex
        var pendingBreak = false

        func append(_ raw: String, emote: String? = nil) {
            guard skip == 0, !raw.isEmpty else { return }
            var text = raw
            // As a browser reads it: outside <pre>, any run of spaces and newlines is one space, and
            // none at the start of a line. The newlines between tags were blank lines.
            if pre == 0 {
                text = text.replacing(/\s+/, with: " ")
                let lineStart = pendingBreak || out.characters.isEmpty || out.characters.last == "\n" || out.characters.last == " "
                if lineStart, text.hasPrefix(" ") { text.removeFirst() }
                guard !text.isEmpty else { return }
            }
            if pendingBreak, !out.characters.isEmpty { newline() }
            pendingBreak = false
            var s = AttributedString(decode(text))
            // Intents, not fonts: they take the message's own font and size. A font set here was the
            // system's body size, which outgrew the message at large text sizes.
            var intent: InlinePresentationIntent = []
            if mono > 0 { intent.insert(.code) }
            if bold > 0 { intent.insert(.stronglyEmphasized) }
            if italic > 0 { intent.insert(.emphasized) }
            // Inline code on a tint; a block of it is the bubble's own (a tint behind each line was ragged).
            if mono > 0, pre == 0 { s.backgroundColor = code }
            if strike > 0 { s.strikethroughStyle = .single }
            if underline > 0 { s.underlineStyle = .single }
            if quote > 0 { s.foregroundColor = quoteColor }
            if let url = links.last ?? nil {
                s.link = url
                if url.host() == "matrix.to" {
                    s.foregroundColor = mention
                    intent.insert(.stronglyEmphasized)
                } else {
                    s.underlineStyle = .single
                }
            }
            if !intent.isEmpty { s.inlinePresentationIntent = intent }
            if let emote { s[EmoteKey.self] = emote }
            out.append(s)
        }
        func lineBreak() { pendingBreak = true }
        func newline() {
            while out.characters.last == " " { out.characters.removeLast() }
            out.append(AttributedString("\n"))
        }

        while i < html.endIndex {
            if html[i] == "<", let close = html[i...].firstIndex(of: ">") {
                let tag = html[html.index(after: i)..<close]
                i = html.index(after: close)
                let closing = tag.hasPrefix("/")
                let name = tag.drop { $0 == "/" }.prefix { $0.isLetter || $0.isNumber || $0 == "-" }.lowercased()
                switch name {
                case "mx-reply": skip += closing ? -1 : 1
                case "b", "strong": bold += closing ? -1 : 1
                case "i", "em": italic += closing ? -1 : 1
                case "code": mono += closing ? -1 : 1
                case "pre":
                    mono += closing ? -1 : 1; pre += closing ? -1 : 1
                    // A browser shows no empty line for the newline before </pre>.
                    if closing, out.characters.last == "\n" { out.characters.removeLast() }
                    lineBreak()
                case "del", "s", "strike": strike += closing ? -1 : 1
                case "u": underline += closing ? -1 : 1
                case "br": if skip == 0 { if pendingBreak, !out.characters.isEmpty { newline() }; pendingBreak = false; newline() }
                case "p", "div", "h1", "h2", "h3", "h4", "h5", "h6": lineBreak()
                case "blockquote": quote += closing ? -1 : 1; lineBreak()
                case "ul", "ol":
                    if closing { _ = lists.popLast() } else { lists.append((name == "ol", 0)) }
                    lineBreak()
                case "li":
                    if !closing, !lists.isEmpty {
                        lineBreak()
                        lists[lists.count - 1].n += 1
                        let l = lists[lists.count - 1]
                        append(l.ordered ? "\(l.n). " : "• ")
                    }
                case "a":
                    if closing { _ = links.popLast() } else { links.append(attribute("href", in: String(tag)).flatMap(URL.init(string:))) }
                case "img":
                    if let alt = attribute("alt", in: String(tag)) { append(alt, emote: attribute("src", in: String(tag)).flatMap { $0.hasPrefix("mxc://") ? $0 : nil }) }
                default: break
                }
            } else {
                let next = html[i...].firstIndex(of: "<") ?? html.endIndex
                append(String(html[i..<next]))
                i = next
            }
        }
        while out.characters.last == "\n" || out.characters.last == " " { out.characters.removeLast() }
        return out
    }

    /// The custom emoji in a message's HTML: where each one's image is, by shortcode.
    static func emotes(_ html: String) -> [String: String] {
        var out: [String: String] = [:]
        for m in html.matches(of: /<img[^>]*>/) {
            let tag = String(m.output)
            guard let url = attribute("src", in: tag), url.hasPrefix("mxc://"), let alt = attribute("alt", in: tag) else { continue }
            out[alt.trimmingCharacters(in: CharacterSet(charactersIn: ":"))] = url
        }
        return out
    }

    private static func attribute(_ name: String, in tag: String) -> String? {
        guard let r = tag.range(of: "\(name)=\"") else { return nil }
        let rest = tag[r.upperBound...]
        guard let end = rest.firstIndex(of: "\"") else { return nil }
        return decode(String(rest[..<end]))
    }

    private static func decode(_ s: String) -> String {
        guard s.contains("&") else { return s }
        return s.replacingOccurrences(of: "&lt;", with: "<").replacingOccurrences(of: "&gt;", with: ">")
            .replacingOccurrences(of: "&quot;", with: "\"").replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&nbsp;", with: " ").replacingOccurrences(of: "&amp;", with: "&")
    }
}
