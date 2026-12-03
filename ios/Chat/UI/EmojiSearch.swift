import Foundation

/// Emoji search, as aza/spotlight's, and the same search as the web app's
/// (src/lib/client/emoji-search.ts), line for line, so both find the same emoji for the same words:
///
/// - Each emoji is matched by its name (most), its shortcodes and its keywords, the way Spotlight
///   matches names: the whole name, its start, a word's start, initials, anywhere, then the letters
///   in order with gaps. A keyword or shortcode that is exactly what was typed counts nearly as much
///   as the name ("lol" is 😆 before it's 🍭 lollipop).
/// - A word nothing knows is corrected first, to the nearest word that is known ("quriky" is "quirky").
/// - And by meaning: emoji-meaning.json (scripts/emoji-meaning.swift, from the English word vectors
///   macOS ships) says which emoji words each word is near, so "quirky" finds 🤪 and 😜 though
///   neither has "quirky" among its keywords.
/// - Of matches about as good, the more commonly used comes first (Unicode's ranking), and the
///   ones you use most come first among good matches.
nonisolated final class EmojiSearch: Sendable {
    /// emoji-meaning.json: the emoji words, and for each word near any of them, which (by index)
    /// and how near (hundredths); and how commonly each emoji is used, in Unicode's rows.
    struct Meaning: Decodable, Sendable {
        let words: [String]
        let near: [String: [Int]]
        let rows: [String: Int]?

        static func load() -> Meaning? {
            guard let url = Bundle.main.url(forResource: "emoji-meaning", withExtension: "json"), let data = try? Data(contentsOf: url) else { return nil }
            return try? JSONDecoder().decode(Meaning.self, from: data)
        }
    }

    private struct Prepared: Sendable {
        let names: [Fuzzy.Name]
        let lastWord: String
        let labelWords: [String]
        /// Its words, as indexes into the meaning table's.
        let words: [Int]
        let common: Double
    }

    private let all: [EmojiCatalog.Emoji]
    private let meaning: Meaning?
    private let prepared: [Prepared]
    private let index: [String: Int]
    /// Every word anything here knows: the emoji's own and those near them.
    private let known: Set<String>
    /// The same, in order: a typo goes to the first that's one letter off, so the web's goes to the same one.
    private let knownList: [String]

    private static let stop: Set<String> = ["with", "and", "the", "for", "of", "on", "in", "a", "an", "to", "emoji", "emojis"]
    /// The words of a name or a search, as the meaning table has them.
    static func words(_ text: String) -> [String] {
        Fuzzy.fold(text).split { !$0.isLetter }.map(String.init).filter { !stop.contains($0) }
    }

    /// A little for how commonly an emoji is used, so of matches about as good the common one is
    /// first: at most 0.08, for the top row (only those above the median are listed).
    private static func commonness(_ row: Int?) -> Double { 0.08 * max(0, 1 - Double(row ?? 11) / 11) }

    init(_ all: [EmojiCatalog.Emoji], meaning: Meaning?) {
        self.all = all
        self.meaning = meaning
        var index: [String: Int] = [:]
        for (i, w) in (meaning?.words ?? []).enumerated() { index[w] = i }
        self.index = index
        var known = Set(meaning?.near.keys.map { $0 } ?? [])
        known.formUnion(meaning?.words ?? [])
        prepared = all.map { e in
            // A flag by its country: "flag: Ireland" by its initials and the rest was "fire".
            let label = e.label.hasPrefix("flag: ") ? String(e.label.dropFirst(6)) : e.label
            let names = [label] + e.codes.map { $0.replacingOccurrences(of: "_", with: " ") } + e.tags
            for n in names { known.formUnion(Self.words(n)) }
            var seen = Set<String>()
            let words = Self.words(label + " " + e.tags.joined(separator: " "))
                .filter { $0.count >= 3 && seen.insert($0).inserted }
                .compactMap { index[$0] }
            let labelWords = Fuzzy.fold(label).split(separator: " ").map(String.init)
            return Prepared(names: names.map(Fuzzy.Name.init), lastWord: labelWords.last ?? "", labelWords: labelWords, words: words,
                            common: Self.commonness(meaning?.rows?[e.char.replacingOccurrences(of: "\u{FE0F}", with: "")]))
        }
        self.known = known
        knownList = known.sorted()
    }

    /// A word nothing knows, as the nearest one that's known (one typo, or two in a longer word).
    private func corrected(_ word: String) -> String {
        guard word.count >= 3, !known.contains(word) else { return word }
        let max = word.count >= 6 ? 2 : 1
        let w = Array(word)
        var best = word, bestEdits = max + 1, bestShared = -1
        // Of words as near, the one that starts most like it ("usa" is "us", not Ukraine's "ua").
        func shared(_ k: [Character]) -> Int {
            var n = 0
            while n < k.count, n < w.count, k[n] == w[n] { n += 1 }
            return n
        }
        for k in knownList {
            if max == 1, k.first != w.first { continue }
            let kc = Array(k)
            let d = Self.edits(w, kc, Swift.min(max, bestEdits))
            if d < bestEdits || (d == bestEdits && d <= max && shared(kc) > bestShared) {
                bestEdits = d
                best = k
                bestShared = shared(kc)
            }
        }
        return best
    }

    /// Letters changed, added, removed or two swapped, up to `max` (past it, max + 1).
    private static func edits(_ a: [Character], _ b: [Character], _ max: Int) -> Int {
        guard abs(a.count - b.count) <= max else { return max + 1 }
        var prev = Array(0...b.count), prev2: [Int] = []
        for i in 1...Swift.max(a.count, 1) where !a.isEmpty {
            var row = [i], low = i
            for j in 1...Swift.max(b.count, 1) where !b.isEmpty {
                let cost = a[i - 1] == b[j - 1] ? 0 : 1
                var v = Swift.min(prev[j] + 1, row[j - 1] + 1, prev[j - 1] + cost)
                // Two letters swapped is one typo.
                if i > 1, j > 1, a[i - 1] == b[j - 2], a[i - 2] == b[j - 1] { v = Swift.min(v, prev2[j - 2] + 1) }
                row.append(v)
                low = Swift.min(low, v)
            }
            if low > max { return max + 1 }
            prev2 = prev
            prev = row
        }
        return prev[b.count]
    }

    /// How close in meaning each emoji is to the words typed, on a name match's scale (at most
    /// 0.75, so a real match stays ahead).
    private func meaningScores(_ words: [String]) -> [Int: Double] {
        guard let meaning else { return [:] }
        // For each word typed, how near each emoji word is (in the vectors' units).
        let rows: [[Int: Double]] = words.filter { $0.count >= 3 }.map { w in
            var row: [Int: Double] = [:]
            if let own = index[w] { row[own] = 0 }
            let near = meaning.near[w] ?? []
            for i in stride(from: 0, to: near.count - 1, by: 2) where row[near[i]] == nil { row[near[i]] = Double(near[i + 1]) / 100 }
            return row
        }.filter { !$0.isEmpty }
        guard !rows.isEmpty else { return [:] }
        var out: [Int: Double] = [:]
        for (i, p) in prepared.enumerated() where !p.words.isEmpty {
            // Every word typed should be near one of the emoji's words.
            var total = 0.0
            for row in rows { total += p.words.map { row[$0] ?? 2 }.min() ?? 2 }
            let distance = total / Double(rows.count)
            // About 0.6 is a near synonym, 1.05 barely related: only the near ones count ("fire" was
            // a jellyfish, by way of "burn", and a bomb, by "explosion").
            if distance < 0.9 { out[i] = 0.75 - Swift.max(0, distance - 0.6) * 0.6 }
        }
        return out
    }

    /// Best matches first. `uses`: how often you've picked each, which lifts it a little.
    func search(_ text: String, uses: (EmojiCatalog.Emoji) -> Int = { _ in 0 }, limit: Int = 120) -> [EmojiCatalog.Emoji] {
        var typed = Fuzzy.fold(text.replacingOccurrences(of: ":", with: "").trimmingCharacters(in: .whitespaces))
        guard !typed.isEmpty else { return [] }
        let words = Self.words(typed)
        let corrected = words.map(corrected)
        if corrected != words { typed = corrected.joined(separator: " ") }
        let meaning = meaningScores(corrected)
        var scored: [(EmojiCatalog.Emoji, Double)] = []
        for (i, p) in prepared.enumerated() {
            // The name counts most, above all when it ends in the word typed ("red heart" for
            // "heart"); shortcodes and keywords count less, and only when they match well.
            var best = Fuzzy.score(typed, p.names[0]) * 1.1
            if p.lastWord == typed { best += 0.15 }
            // A whole word of the name ("party" in "party popper") is as good as a keyword that is it.
            else if p.labelWords.contains(typed) { best = Swift.max(best, 0.95) }
            for n in p.names.dropFirst() {
                if best >= 0.95 { break }
                let s = Fuzzy.score(typed, n)
                // One that is exactly what was typed says what the emoji is for ("lol" on 😆): ahead
                // of a name that only starts with it (🍭 lollipop), behind one that is it.
                if s == 1 { best = Swift.max(best, 0.95) } else if s >= 0.6 { best = Swift.max(best, Swift.min(s, 0.85)) }
            }
            if let close = meaning[i] { best = Swift.max(best, close) }
            if best >= 0.5 { scored.append((all[i], best + p.common + Swift.min(0.3, Double(uses(all[i])) * 0.03))) }
        }
        // Stable, as the web's sort is: equal scores keep the emoji's own order.
        return scored.enumerated().sorted { $0.element.1 != $1.element.1 ? $0.element.1 > $1.element.1 : $0.offset < $1.offset }
            .prefix(limit).map(\.element.0)
    }
}

/// How well typed text matches a name, from 0 (not at all) to 1 (exactly), as aza/spotlight's:
/// the whole name, its start, the start of a word in it, its initials, anywhere in it, and last the
/// letters in order with gaps, which counts for less the more scattered they are.
nonisolated enum Fuzzy {
    static func fold(_ s: String) -> String { s.folding(options: [.diacriticInsensitive, .caseInsensitive], locale: nil).lowercased() }

    struct Name: Sendable {
        let folded: [Character]
        /// Where each word starts.
        let starts: [Int]

        init(_ text: String) {
            let original = Array(text)
            let folded = Array(Fuzzy.fold(text))
            self.folded = folded
            var starts: [Int] = []
            var previous: Character = " "
            for (i, c) in folded.enumerated() {
                // A word starts after a separator, or at a capital after a lowercase letter.
                let upper = i < original.count && original[i].isUppercase && original[i].isASCII
                let prevLower = i > 0 && i - 1 < original.count && original[i - 1].isLowercase && original[i - 1].isASCII
                if Fuzzy.alnum(c) && (!Fuzzy.alnum(previous) || (upper && prevLower)) { starts.append(i) }
                previous = c
            }
            self.starts = starts
        }
    }

    fileprivate static func alnum(_ c: Character) -> Bool { c.isLetter || c.isNumber }

    static func score(_ query: String, _ n: Name) -> Double {
        let q = Array(query), s = n.folded
        guard !q.isEmpty, q.count <= s.count else { return 0 }
        if q == s { return 1 }
        if s.starts(with: q) { return 0.92 - 0.1 * Double(s.count - q.count) / Double(s.count) }
        // At the start of a word.
        for start in n.starts.dropFirst() where start + q.count <= s.count {
            if s[start..<(start + q.count)].elementsEqual(q) { return 0.8 - 0.1 * Double(start) / Double(s.count) }
        }
        // The initials, possibly followed by more of the last word.
        if q.count >= 2, n.starts.count >= 2, initials(q, n) { return 0.75 }
        // Anywhere.
        if let found = find(q, in: s) { return 0.6 - 0.1 * Double(found) / Double(s.count) }
        // In order, with gaps: only for a query long enough to mean it.
        return q.count >= 4 ? scattered(q, n) : 0
    }

    private static func find(_ q: [Character], in s: [Character]) -> Int? {
        guard q.count <= s.count else { return nil }
        for i in 0...(s.count - q.count) where s[i] == q[0] && s[i..<(i + q.count)].elementsEqual(q) { return i }
        return nil
    }

    private static func initials(_ q: [Character], _ n: Name) -> Bool {
        let s = n.folded
        var qi = 0, wi = 0
        while qi < q.count, wi < n.starts.count {
            guard s[n.starts[wi]] == q[qi] else { return false }
            qi += 1
            // The last word may be spelled out further.
            if wi == n.starts.count - 1 {
                var p = n.starts[wi] + 1
                while qi < q.count, p < s.count, s[p] == q[qi] { qi += 1; p += 1 }
            }
            wi += 1
        }
        return qi == q.count
    }

    private static func scattered(_ q: [Character], _ n: Name) -> Double {
        let s = n.folded
        var qi = 0, gaps = 0, last = -1, atStart = 0, word = 0
        for (i, c) in s.enumerated() where qi < q.count && c == q[qi] {
            if last >= 0, i != last + 1 { gaps += 1 }
            while word < n.starts.count, n.starts[word] < i { word += 1 }
            if word < n.starts.count, n.starts[word] == i { atStart += 1 }
            last = i
            qi += 1
        }
        guard qi == q.count else { return 0 }
        return 0.2 + 0.2 * (1 - Double(gaps) / Double(q.count)) + 0.1 * Double(atStart) / Double(q.count)
    }
}
