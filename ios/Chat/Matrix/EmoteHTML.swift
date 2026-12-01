import Foundation

/// A message's Markdown as HTML with its custom emoji as inline images, which the SDK's own
/// Markdown can't add.
nonisolated enum EmoteHTML {
    /// Nothing when the message has no custom emoji: the SDK does those.
    static func make(_ body: String, _ emotes: [String: String]) -> String? {
        let codes = emotes.keys.sorted()
        // Characters of no use in a message stand in for the emoji, so Markdown can't touch their names.
        let used = codes.enumerated().compactMap { n, code in Unicode.Scalar(0xF0000 + UInt32(n)).map { (String(Character($0)), code, emotes[code] ?? "") } }
            .filter { body.contains(":\($0.1):") }
        guard !used.isEmpty else { return nil }
        let md = used.reduce(body) { $0.replacingOccurrences(of: ":\($1.1):", with: $1.0) }
        func image(_ html: String) -> String {
            used.reduce(html) { out, e in
                let name = escape(":\(e.1):")
                return out.replacingOccurrences(of: e.0, with: "<img data-mx-emoticon src=\"\(escape(e.2))\" alt=\"\(name)\" title=\"\(name)\" height=\"32\" />")
            }
        }
        // In code they're what you typed.
        func typed(_ s: String) -> String { used.reduce(s) { $0.replacingOccurrences(of: $1.0, with: ":\($1.1):") } }

        /// A link's address escapes the stand-ins.
        func address(_ url: URL) -> String {
            used.reduce(url.absoluteString) { out, e in
                out.replacingOccurrences(of: e.0.addingPercentEncoding(withAllowedCharacters: .alphanumerics) ?? e.0, with: e.0)
            }
        }

        func inline(_ s: String) -> String {
            guard let text = try? AttributedString(markdown: s, options: .init(interpretedSyntax: .inlineOnlyPreservingWhitespace)) else { return image(escape(s)) }
            return text.runs.map { run in
                let raw = String(text[run.range].characters)
                let intent = run.inlinePresentationIntent ?? []
                var out = intent.contains(.code) ? "<code>\(escape(typed(raw)))</code>" : image(escape(raw))
                if intent.contains(.strikethrough) { out = "<del>\(out)</del>" }
                if intent.contains(.emphasized) { out = "<em>\(out)</em>" }
                if intent.contains(.stronglyEmphasized) { out = "<strong>\(out)</strong>" }
                if let url = run.link { out = "<a href=\"\(escape(typed(address(url))))\">\(out)</a>" }
                return out
            }
            .joined().replacingOccurrences(of: "\n", with: "<br />")
        }

        var blocks: [String] = []
        var lines = md.components(separatedBy: "\n")[...]
        /// The lines from here on that are this kind of block, without what marks them as it.
        func take(_ marker: Regex<Substring>) -> [String] {
            var out: [String] = []
            while let l = lines.first, let m = l.prefixMatch(of: marker) { out.append(String(l[m.range.upperBound...])); lines.removeFirst() }
            return out
        }
        let quote = /> ?/, bullet = /[-*+] +/, number = /[0-9]{1,9}[.)] +/, heading = /#{1,6} +/
        var text: [String] = []
        func flush() {
            while text.last?.isEmpty == true { text.removeLast() }
            if !text.isEmpty { blocks.append("<p>\(inline(text.joined(separator: "\n")))</p>") }
            text = []
        }
        while let line = lines.first {
            if line.hasPrefix("```") {
                flush()
                lines.removeFirst()
                let code = lines.prefix { !$0.hasPrefix("```") }
                lines = lines.dropFirst(code.count + 1)
                blocks.append("<pre><code>\(escape(typed(code.joined(separator: "\n"))))</code></pre>")
            } else if line.prefixMatch(of: quote) != nil {
                flush()
                blocks.append("<blockquote>\(inline(take(quote).joined(separator: "\n")))</blockquote>")
            } else if line.prefixMatch(of: bullet) != nil {
                flush()
                blocks.append("<ul>\(take(bullet).map { "<li>\(inline($0))</li>" }.joined())</ul>")
            } else if line.prefixMatch(of: number) != nil {
                flush()
                let start = line.prefix { $0.isNumber }
                blocks.append("<ol\(start == "1" ? "" : " start=\"\(start)\"")>\(take(number).map { "<li>\(inline($0))</li>" }.joined())</ol>")
            } else if let m = line.prefixMatch(of: heading) {
                flush()
                let level = line.prefix { $0 == "#" }.count
                blocks.append("<h\(level)>\(inline(String(line[m.range.upperBound...])))</h\(level)>")
                lines.removeFirst()
            } else {
                if line.isEmpty { flush() } else { text.append(line) }
                lines.removeFirst()
            }
        }
        flush()
        // A single paragraph goes without its <p>, as the SDK's own Markdown does.
        if blocks.count == 1, blocks[0].hasPrefix("<p>") { return String(blocks[0].dropFirst(3).dropLast(4)) }
        return blocks.joined()
    }

    private static func escape(_ s: String) -> String {
        s.replacingOccurrences(of: "&", with: "&amp;").replacingOccurrences(of: "<", with: "&lt;")
            .replacingOccurrences(of: ">", with: "&gt;").replacingOccurrences(of: "\"", with: "&quot;")
    }
}
