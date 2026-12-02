// Which words mean what each emoji's words mean, for the emoji search on the web and the iPhone:
// static/emoji-meaning.json (and the iPhone app's copy), from the English word vectors built into macOS (the way aza/spotlight
// finds 🤪 for "quirky", though no emoji has "quirky" among its keywords). Both apps load it, so
// they find the same emoji for the same words.
//
//   swift scripts/emoji-meaning.swift      (on a Mac, after `bun install`)
//
// Every word in an emoji's name and keywords that the vectors know, and for each the words
// nearest it: a word typed is matched to the emoji words it's near, with how near.
import Foundation
import NaturalLanguage

let root = URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
let compact = try JSONSerialization.jsonObject(with: Data(contentsOf: root.appendingPathComponent("node_modules/emojibase-data/en/compact.json"))) as! [[String: Any]]
guard let embedding = NLEmbedding.wordEmbedding(for: .english) else { fatalError("no English word vectors") }

let stop: Set<String> = ["with", "and", "the", "for", "of", "on", "in", "a", "an", "to", "emoji", "emojis"]
func words(_ text: String) -> [String] {
    text.lowercased().split { !$0.isLetter }.map(String.init).filter { $0.count >= 3 && !stop.contains($0) }
}

// The emoji's own words, each once.
var vocabulary: [String] = []
var seen = Set<String>()
for e in compact where e["group"] != nil && (e["group"] as? Int) != 2 {
    let text = ((e["label"] as? String) ?? "") + " " + ((e["tags"] as? [String]) ?? []).joined(separator: " ")
    for w in words(text) where !seen.contains(w) && embedding.contains(w) {
        seen.insert(w)
        vocabulary.append(w)
    }
}

// For each word near an emoji word: which, and how near (hundredths of the vectors' distance;
// about 60 is a near synonym, 105 barely related, so nothing past that is kept).
var near: [String: [Int]] = [:]
for (i, w) in vocabulary.enumerated() {
    for (other, distance) in embedding.neighbors(for: w, maximumCount: 40) where distance < 1.05 {
        guard other.count >= 3, other.allSatisfy(\.isLetter), other == other.lowercased(), !stop.contains(other) else { continue }
        near[other, default: []] += [i, Int((distance * 100).rounded())]
    }
}
// How common each emoji is: Unicode's ranking by median frequency of use, in rows (0 is the most
// used, 😂 and ❤️; each row about half as frequent as the one before). Among matches about as good
// as each other, the more common one comes first ("love" is 🥰 before 🏩 love hotel). Variants
// are ranked as their base emoji; the selector that asks for colour is left out of the keys.
let page = try String(contentsOf: URL(string: "https://www.unicode.org/emoji/frequency.html")!, encoding: .utf8)
// The page writes each emoji as character references, numeric and (for a few) named.
let named = ["hearts": "\u{2665}", "spades": "\u{2660}", "clubs": "\u{2663}", "diams": "\u{2666}", "harr": "\u{2194}", "zwj": "\u{200D}", "hellip": "…"]
func decoded(_ html: String) -> String {
    var out = ""
    var rest = Substring(html)
    while let amp = rest.firstIndex(of: "&"), let semi = rest[amp...].firstIndex(of: ";") {
        out += rest[..<amp]
        let name = rest[rest.index(after: amp)..<semi]
        if name.hasPrefix("#x"), let v = UInt32(name.dropFirst(2), radix: 16), let u = Unicode.Scalar(v) { out.unicodeScalars.append(u) }
        else if name.hasPrefix("#"), let v = UInt32(name.dropFirst()), let u = Unicode.Scalar(v) { out.unicodeScalars.append(u) }
        else { out += named[String(name)] ?? "" }
        rest = rest[rest.index(after: semi)...]
    }
    return out + rest
}
var rows: [String: Int] = [:]
let ranking = page.components(separatedBy: "Ranked Order").last ?? ""
let rowPattern = try NSRegularExpression(pattern: #"<tr>\s*<td>(.*?)</td>\s*<td>(.*?)</td>\s*</tr>"#, options: [.dotMatchesLineSeparators])
for m in rowPattern.matches(in: ranking, range: NSRange(ranking.startIndex..., in: ranking)) {
    let cell = { (i: Int) in Range(m.range(at: i), in: ranking).map { String(ranking[$0]).replacingOccurrences(of: "<[^>]+>", with: "", options: .regularExpression) } ?? "" }
    guard let row = Int(cell(1).trimmingCharacters(in: .whitespacesAndNewlines)) else { continue }
    for emoji in decoded(cell(2)).split(whereSeparator: \.isWhitespace) where !emoji.contains("…") {
        let key = String(emoji).replacingOccurrences(of: "\u{FE0F}", with: "")
        if rows[key] == nil { rows[key] = row }
    }
}
guard rows.count > 500 else { fatalError("Unicode's frequency page has changed: \(rows.count) emoji ranked") }

let out: [String: Any] = ["words": vocabulary, "near": near, "rows": rows]
let data = try JSONSerialization.data(withJSONObject: out, options: [.sortedKeys])
// The web app fetches it; the iPhone app has it in its bundle.
try data.write(to: root.appendingPathComponent("static/emoji-meaning.json"))
try data.write(to: root.appendingPathComponent("ios/Chat/Resources/emoji-meaning.json"))
print("\(vocabulary.count) emoji words, \(near.count) words near them, \(rows.count) ranked, \(data.count / 1024) KB")
