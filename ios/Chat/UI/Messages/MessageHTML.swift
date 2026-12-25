import AzaList
import Foundation

/// A message's words as rows draw them: the HTML Matrix clients send (the safe subset), or the plain
/// body with its links found.
nonisolated enum MessageHTML {
    static func rich(body: String, html: String?, prefix: String = "", emphasis: Bool = false) -> AzaList.RichText {
        var out = html.map(parse) ?? AzaList.RichText(body, links: true)
        if !prefix.isEmpty {
            if out.blocks.isEmpty { out.blocks = [.init([])] }
            out.blocks[0].spans.insert(.init(prefix, .bold), at: 0)
        }
        if emphasis { for b in out.blocks.indices { for s in out.blocks[b].spans.indices { out.blocks[b].spans[s].marks.insert(.italic) } } }
        return out
    }

    /// Only custom emoji, and few enough to be shown large.
    static func onlyEmotes(_ text: AzaList.RichText) -> Bool {
        let spans = text.blocks.flatMap(\.spans)
        return spans.contains { $0.picture != nil } && spans.count <= 12 && spans.allSatisfy { $0.picture != nil || $0.text.allSatisfy(\.isWhitespace) }
    }

    static func parse(_ html: String) -> AzaList.RichText {
        var blocks: [AzaList.RichText.Block] = [], spans: [AzaList.RichText.Span] = []
        var bold = 0, italic = 0, mono = 0, strike = 0, underline = 0, quote = 0, skip = 0, pre = 0
        var kind = AzaList.RichText.Kind.paragraph
        var links: [URL?] = [], lists: [(ordered: Bool, n: Int)] = []

        func end(blank: Bool = false) {
            if pre == 0 {
                while let last = spans.last, last.picture == nil, last.text.last?.isWhitespace == true {
                    spans[spans.count - 1].text = String(last.text.reversed().drop(while: \.isWhitespace).reversed())
                    if spans[spans.count - 1].text.isEmpty { spans.removeLast() }
                }
            }
            if !spans.isEmpty || blank { blocks.append(.init(kind, quote: quote, spans)) }
            spans = []
            kind = pre > 0 ? .code : .paragraph
        }
        func append(_ raw: String) {
            guard skip == 0, !raw.isEmpty else { return }
            var text = raw
            if pre == 0 {
                // As a browser reads it: a run of spaces and newlines is one space, none at a line's start.
                text = text.replacing(/\s+/, with: " ")
                if spans.isEmpty || (spans.last?.picture == nil && spans.last?.text.last == " "), text.hasPrefix(" ") { text.removeFirst() }
                guard !text.isEmpty else { return }
            }
            var marks: AzaList.RichText.Marks = []
            if bold > 0 { marks.insert(.bold) }
            if italic > 0 { marks.insert(.italic) }
            if mono > 0, pre == 0 { marks.insert(.code) }
            if strike > 0 { marks.insert(.strike) }
            if underline > 0 { marks.insert(.underline) }
            let target = (links.last ?? nil).map { url in person(url).map(AzaList.RichText.Target.mention) ?? .link(url) }
            if case .mention = target { marks.insert(.bold) }
            let words = decode(text)
            // Code keeps its lines; elsewhere the text has none left.
            if target == nil, mono == 0 { spans += AzaList.RichText(words, links: true).blocks.flatMap(\.spans).map { s in var s = s; s.marks = marks; return s } }
            else { spans.append(.init(words, marks, target: target)) }
        }

        var i = html.startIndex
        while i < html.endIndex {
            guard html[i] == "<", let close = html[i...].firstIndex(of: ">") else {
                let next = html[html.index(after: i)...].firstIndex(of: "<") ?? html.endIndex
                append(String(html[i..<next]))
                i = next
                continue
            }
            let tag = html[html.index(after: i)..<close]
            i = html.index(after: close)
            let closing = tag.hasPrefix("/"), step = closing ? -1 : 1
            switch tag.drop(while: { $0 == "/" }).prefix(while: { $0.isLetter || $0.isNumber || $0 == "-" }).lowercased() {
            case "mx-reply": skip = max(0, skip + step)
            case "b", "strong": bold = max(0, bold + step)
            case "i", "em": italic = max(0, italic + step)
            case "code": mono = max(0, mono + step)
            case "del", "s", "strike": strike = max(0, strike + step)
            case "u": underline = max(0, underline + step)
            case "pre":
                if closing, let last = spans.last, last.text.hasSuffix("\n") { spans[spans.count - 1].text.removeLast() }
                end()
                pre = max(0, pre + step)
                kind = pre > 0 ? .code : .paragraph
            case "br": if skip == 0 { if pre > 0 { append("\n") } else { end(blank: true) } }
            case "p", "div": end()
            case "h1", "h2", "h3", "h4", "h5", "h6":
                end()
                if !closing, let n = tag.dropFirst().first?.wholeNumberValue { kind = .heading(n) }
            case "blockquote": end(); quote = max(0, quote + step)
            case "ul", "ol":
                end()
                if closing { _ = lists.popLast() } else { lists.append((tag.lowercased().hasPrefix("ol"), 0)) }
            case "li":
                end()
                if !closing, !lists.isEmpty {
                    lists[lists.count - 1].n += 1
                    let l = lists[lists.count - 1]
                    kind = .item(marker: l.ordered ? "\(l.n)." : "•", depth: lists.count - 1)
                }
            case "a": if closing { _ = links.popLast() } else { links.append(attribute("href", in: String(tag)).flatMap(URL.init(string:))) }
            case "img":
                guard skip == 0, let alt = attribute("alt", in: String(tag)) else { break }
                if let src = attribute("src", in: String(tag)), src.hasPrefix("mxc://") {
                    spans.append(.init(picture: .init(id: "emote:\(src)", alt: alt)))
                } else { append(alt) }
            default: break
            }
        }
        end()
        while blocks.last?.spans.isEmpty == true { blocks.removeLast() }
        return AzaList.RichText(blocks)
    }

    /// Whom a matrix.to link names, if it's a person.
    static func person(_ url: URL) -> String? {
        guard url.host() == "matrix.to", let part = url.absoluteString.split(separator: "#/", maxSplits: 1).last?.removingPercentEncoding, part.hasPrefix("@") else { return nil }
        return String(part.prefix { $0 != "?" && $0 != "/" })
    }

    private static func attribute(_ name: String, in tag: String) -> String? {
        guard let r = tag.range(of: "\(name)=\"") else { return nil }
        let rest = tag[r.upperBound...]
        return rest.firstIndex(of: "\"").map { decode(String(rest[..<$0])) }
    }

    private static func decode(_ s: String) -> String {
        guard s.contains("&") else { return s }
        return s.replacingOccurrences(of: "&lt;", with: "<").replacingOccurrences(of: "&gt;", with: ">")
            .replacingOccurrences(of: "&quot;", with: "\"").replacingOccurrences(of: "&#39;", with: "'")
            .replacingOccurrences(of: "&nbsp;", with: " ").replacingOccurrences(of: "&amp;", with: "&")
    }
}
