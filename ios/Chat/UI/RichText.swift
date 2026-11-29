import SwiftUI

/// A message body as styled text: the HTML Matrix clients send (the safe subset), or the plain
/// body with its links found. Parsed once per message and cached.
nonisolated enum RichText {
    nonisolated(unsafe) private static let cache: NSCache<NSString, Box> = { let c = NSCache<NSString, Box>(); c.countLimit = 3000; return c }()
    private final class Box { let value: AttributedString; init(_ v: AttributedString) { value = v } }

    /// `style` names the colours passed in (theme and whose bubble), so a cached body never shows
    /// another theme's or bubble's colours.
    static func attributed(body: String, html: String?, style: String, mention: Color, code: Color, quote: Color) -> AttributedString {
        let key = html.map { "\(style)\u{1F}\($0)" } ?? body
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
        var skip = 0
        var i = html.startIndex
        var pendingBreak = false

        func append(_ text: String) {
            guard skip == 0, !text.isEmpty else { return }
            if pendingBreak, !out.characters.isEmpty { out.append(AttributedString("\n")) }
            pendingBreak = false
            var s = AttributedString(decode(text))
            var font = Font.body
            if mono > 0 { font = .system(.body, design: .monospaced) }
            if bold > 0 { font = font.bold() }
            if italic > 0 { font = font.italic() }
            if bold > 0 || italic > 0 || mono > 0 { s.font = font }
            if mono > 0 { s.backgroundColor = code }
            if strike > 0 { s.strikethroughStyle = .single }
            if underline > 0 { s.underlineStyle = .single }
            if quote > 0 { s.foregroundColor = quoteColor }
            if let url = links.last ?? nil {
                s.link = url
                if url.host() == "matrix.to" {
                    s.foregroundColor = mention
                    s.font = .body.weight(.semibold)
                } else {
                    s.underlineStyle = .single
                }
            }
            out.append(s)
        }
        func lineBreak() { pendingBreak = true }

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
                case "pre": mono += closing ? -1 : 1; lineBreak()
                case "del", "s", "strike": strike += closing ? -1 : 1
                case "u": underline += closing ? -1 : 1
                case "br": if skip == 0 { out.append(AttributedString("\n")) }
                case "p", "div", "h1", "h2", "h3", "h4", "h5", "h6": if !closing { lineBreak() } else { lineBreak() }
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
                    if let alt = attribute("alt", in: String(tag)) { append(alt) }
                default: break
                }
            } else {
                let next = html[i...].firstIndex(of: "<") ?? html.endIndex
                append(String(html[i..<next]))
                i = next
            }
        }
        while out.characters.last == "\n" { out.characters.removeLast() }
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
