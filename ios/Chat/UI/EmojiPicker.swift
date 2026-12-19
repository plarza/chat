import CoreText
import SwiftUI

/// The web app's emoji picker, on a sheet: search, a row of sections under it, then the emoji,
/// eight to a row: the ones you've used lately, custom emoji by pack, and every emoji by group. In the
/// composer it has a tab for stickers too.
struct EmojiPicker: View {
    /// The chat it's for: offers that room's custom emoji, and yours. None: ordinary emoji only.
    var roomId: String?
    /// An emoji, or a custom one's mxc:// address.
    /// Where stickers can be sent: shows their tab.
    var onSticker: ((Emotes.Emote) -> Void)?
    /// Where GIFs can be sent: shows their tab.
    var onGif: ((Gifs.Gif) -> Void)?
    /// A custom emoji, for somewhere that takes its shortcode rather than its address.
    var onCustom: ((Emotes.Emote) -> Void)?
    let onPick: (String) -> Void

    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""
    @State private var all: [EmojiCatalog.Emoji] = []
    @State private var searcher: EmojiSearch?
    @State private var recent = EmojiCatalog.recent
    /// How far down the list is scrolled, and where a tap on a section sends it.
    @State private var top: CGFloat = 0
    @State private var position = ScrollPosition()
    @State private var tapped: String?
    @State private var tab = Tab.emoji
    /// The grid's width, so a section's name can start where its first emoji does.
    @State private var gridWidth: CGFloat = 0

    /// Discord's order.
    private enum Tab: String, CaseIterable { case gifs = "GIFs", stickers = "Stickers", emoji = "Emoji" }
    private var available: [Tab] { Tab.allCases.filter { $0 == .emoji || ($0 == .gifs ? onGif != nil : onSticker != nil) } }
    private var stickers: Bool { tab == .stickers }
    private var gifs: Bool { tab == .gifs }
    /// The GIF tab shows what's trending rather than its tiles.
    @State private var trending = false
    private var columns: Int { stickers ? 4 : 8 }
    private var rowHeight: CGFloat { stickers ? 92 : Self.headHeight }

    // Every row is a set height, so where a section starts is a sum rather than something to look
    // up: rows far off screen don't exist yet.
    /// The same as a row of emoji: the list guesses at rows it hasn't built from the ones it has.
    private static let headHeight: CGFloat = 44

    private enum Line: Identifiable {
        case head(Part), row(String, [EmojiCatalog.Emoji]), custom(String, [Emotes.Emote])
        var id: String { switch self { case .head(let p): "head:" + p.id; case .row(let id, _), .custom(let id, _): id } }
    }

    private struct Part: Identifiable { let id: String; let name: String; var icon = ""; var emoji: [EmojiCatalog.Emoji] = []; var pack: Emotes.Pack? }

    private var packs: [Emotes.Pack] { stickers ? Emotes.shared.stickers(roomId) : Emotes.shared.emoji(roomId) }
    private var parts: [Part] {
        if stickers { return packs.map { Part(id: "pack:\($0.id)", name: $0.name, pack: $0) } }
        let used = recent.filter { !$0.hasPrefix("mxc://") }.prefix(24).map { EmojiCatalog.Emoji(char: $0, group: -1, label: $0, codes: [], tags: []) }
        return (used.isEmpty ? [] : [Part(id: "recent", name: "Recent", icon: "clock", emoji: used)])
            + packs.map { Part(id: "pack:\($0.id)", name: $0.name, pack: $0) }
            + EmojiCatalog.groups.map { g in Part(id: "g:\(g.id)", name: g.name, icon: g.icon, emoji: all.filter { $0.group == g.id }) }
    }
    /// An emoji as drawn at the grid's size: it sits in the middle of its cell.
    private static let glyphWidth = ("😀" as NSString).size(withAttributes: [.font: UIFont.systemFont(ofSize: 29)]).width

    /// How far in from the grid's edge the first column's emoji (or sticker) starts.
    private var headIndent: CGFloat {
        guard gridWidth > 0 else { return 0 }
        return max(0, (gridWidth / CGFloat(columns) - (stickers ? 76 : Self.glyphWidth)) / 2)
    }

    private var words: String { query.trimmingCharacters(in: .whitespaces).lowercased() }

    /// A row of results, named by what's in it.
    private struct Keyed<T>: Identifiable { let id: String; let items: [T] }

    private func chunks<T>(_ a: [T]) -> [[T]] { stride(from: 0, to: a.count, by: columns).map { Array(a[$0..<min($0 + columns, a.count)]) } }

    /// The list, row by row, and where each section starts in it.
    private func lines(_ parts: [Part]) -> (lines: [Line], starts: [(id: String, y: CGFloat)]) {
        var out: [Line] = [], starts: [(id: String, y: CGFloat)] = []
        var y: CGFloat = 0
        for p in parts {
            starts.append((p.id, y))
            out.append(.head(p))
            y += Self.headHeight
            if let pack = p.pack {
                for (n, r) in chunks(pack.emotes).enumerated() { out.append(.custom("\(p.id)#\(n)", r)); y += rowHeight }
            } else {
                for (n, r) in chunks(p.emoji).enumerated() { out.append(.row("\(p.id)#\(n)", r)); y += rowHeight }
            }
        }
        return (out, starts)
    }

    var body: some View {
        let parts = parts
        let (lines, starts) = lines(parts)
        let current = tapped ?? starts.last { $0.y <= top + 8 }?.id ?? parts.first?.id
        VStack(spacing: 0) {
            if available.count > 1 { tabs }
            search
            if gifs {
                GifGrid(query: query.trimmingCharacters(in: .whitespaces), trending: $trending, onCategory: { query = $0 }) { g in done { onGif?(g) } }
            } else {
            if words.isEmpty {
                sections(parts, current) { id in
                    tapped = id
                    if let y = starts.first(where: { $0.id == id })?.y { position.scrollTo(y: y) }
                }
            }
            ScrollView {
                if stickers, words.isEmpty, parts.isEmpty {
                    if Emotes.shared.loaded(roomId) { EmptyState(icon: "smile", title: "No stickers yet") }
                    else { ProgressView().frame(maxWidth: .infinity).padding(.top, 40) }
                } else if words.isEmpty {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(lines) { line in
                            switch line {
                            case .head(let p):
                                Text(p.name).font(.ui(size: 13, weight: .semibold)).foregroundStyle(theme.subtle).lineLimit(1)
                                    .padding(.leading, headIndent)
                                    .padding(.bottom, 6)
                                    .frame(maxWidth: .infinity, minHeight: Self.headHeight, maxHeight: Self.headHeight, alignment: .bottomLeading)
                                    .accessibilityAddTraits(.isHeader)
                            case .row(_, let emoji): row(emoji) { cell($0) }
                            case .custom(_, let emotes): row(emotes) { customCell($0) }
                            }
                        }
                    }
                    .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { gridWidth = $0 }
                    .padding(.horizontal, Spacing.margin).padding(.bottom, 20)
                } else {
                    let custom = packs.flatMap(\.emotes).filter { $0.shortcode.lowercased().contains(words) }
                    let usage = EmojiCatalog.usage
                    let found = stickers ? [] : searcher?.search(words, uses: { usage[$0.char] ?? 0 }) ?? []
                    LazyVStack(spacing: 0) {
                        // Each row its own ID across both: a lazy stack keeps one row per ID, and with
                        // both numbered from 0 the custom emoji's rows hid the best matches (no 🔥 for "fire").
                        ForEach(chunks(custom).map { Keyed(id: "custom " + $0.map(\.shortcode).joined(separator: " "), items: $0) }) { r in row(r.items) { customCell($0) } }
                        ForEach(chunks(found).map { Keyed(id: "emoji " + $0.map(\.char).joined(), items: $0) }) { r in row(r.items) { cell($0) } }
                        if stickers, custom.isEmpty {
                            EmptyState(icon: "search-x", title: "No stickers found")
                        } else if custom.isEmpty, found.isEmpty, !all.isEmpty {
                            EmptyState(icon: "search-x", title: "No emoji found")
                        }
                    }
                    .padding(.horizontal, Spacing.margin).padding(.vertical, 8)
                }
            }
            .scrollPosition($position)
            .scrollDismissesKeyboard(.immediately)
            .onScrollGeometryChange(for: CGFloat.self) { $0.contentOffset.y + $0.contentInsets.top } action: { _, y in top = y }
            .onScrollPhaseChange { _, phase in if phase == .interacting { tapped = nil } }
            .onChange(of: words.isEmpty) { position.scrollTo(y: 0); tapped = nil }
            }
        }
        .background(theme.main)
        .presentationDetents([.medium, .large])
        // Scrolling scrolls; the handle is what makes the sheet taller.
        .presentationContentInteraction(.scrolls)
        .presentationDragIndicator(.visible)
        .task { all = await EmojiCatalog.load(); searcher = await EmojiCatalog.searcher() }
        .task { if roomId != nil { await Emotes.shared.load(session.client, room: roomId) } }
    }

    /// Eight emoji to a row, or four stickers; a short one keeps its places.
    private func row<T, C: View>(_ items: [T], @ViewBuilder cell: @escaping (T) -> C) -> some View {
        HStack(spacing: 0) {
            ForEach(0..<columns, id: \.self) { n in
                if n < items.count { cell(items[n]) } else { Color.clear.frame(maxWidth: .infinity) }
            }
        }
        .frame(height: rowHeight)
    }

    private func cell(_ e: EmojiCatalog.Emoji) -> some View {
        Button { choose(e.char) } label: { Text(e.char).font(.system(size: 29)).frame(maxWidth: .infinity, maxHeight: .infinity).contentShape(.rect) }
            .buttonStyle(EmojiPress())
            .accessibilityLabel(e.label)
    }

    private func customCell(_ e: Emotes.Emote) -> some View {
        Button {
            if stickers { done { onSticker?(e) } }
            else if let onCustom { done { onCustom(e) } }
            else { choose(e.url) }
        } label: {
            RemoteImage(mxc: e.url, size: stickers ? 96 : 32, fit: true) { theme.sunken.clipShape(.rect(cornerRadius: stickers ? 14 : 15, style: .continuous)) }
                .frame(width: stickers ? 76 : 30, height: stickers ? 76 : 30).frame(maxWidth: .infinity, maxHeight: .infinity).contentShape(.rect)
        }
        .buttonStyle(EmojiPress())
        .accessibilityLabel(stickers ? e.body ?? e.shortcode : ":\(e.shortcode):")
    }

    private var tabs: some View {
        HStack(spacing: 4) {
            ForEach(available, id: \.self) { t in
                let on = t == tab
                Button {
                    guard !on else { return }
                    Haptics.selection()
                    position.scrollTo(y: 0)
                    tapped = nil
                    query = ""
                    trending = false
                    tab = t
                } label: {
                    Text(t.rawValue).font(.ui(size: 15, weight: .semibold)).foregroundStyle(on ? theme.fg : theme.subtle)
                        .frame(maxWidth: .infinity, minHeight: 36)
                        .background(on ? theme.active : .clear, in: .capsule)
                        .frame(minHeight: 44)
                        .contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
        .padding(.horizontal, 4)
        .glassEffect(.regular, in: .capsule)
        .padding(.horizontal, Spacing.margin).padding(.top, Spacing.sheetTop)
    }

    private var search: some View {
        HStack(spacing: 8) {
            if gifs, trending, query.isEmpty {
                Button { trending = false } label: { Image(icon: "chevron-left").font(.system(size: 15, weight: .semibold)).foregroundStyle(theme.fg).frame(width: 28, height: 40).contentShape(.rect) }
                    .buttonStyle(.plain).accessibilityLabel("Back")
            } else {
                Image(icon: "search").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
            }
            TextField(gifs ? (trending ? "Trending GIFs" : "Search GIFs") : stickers ? "Search stickers" : "Search emoji", text: $query).textInputAutocapitalization(.never).autocorrectionDisabled()
            if !query.isEmpty {
                Button { query = "" } label: { Image(icon: "circle-x").foregroundStyle(theme.subtle).frame(width: 36, height: 40).contentShape(.rect) }
                    .buttonStyle(.plain).accessibilityLabel("Clear")
            }
        }
        .font(.ui(size: 16))
        .padding(.leading, 14).padding(.trailing, query.isEmpty ? 14 : 4).frame(minHeight: 44)
        .glassEffect(.regular.interactive(), in: .capsule)
        .padding(.horizontal, Spacing.margin).padding(.top, available.count > 1 ? Spacing.gap : Spacing.sheetTop).padding(.bottom, 4)
    }

    private func sections(_ parts: [Part], _ current: String?, jump: @escaping (String) -> Void) -> some View {
        ScrollViewReader { bar in
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 0) {
                    ForEach(parts) { p in
                        let on = p.id == current
                        Button { Haptics.selection(); jump(p.id) } label: {
                            Group {
                                if let first = p.pack?.emotes.first { RemoteImage(mxc: first.url, size: 22, fit: true) { theme.active }.frame(width: 20, height: 20) }
                                else { Image(icon: p.icon).font(.system(size: 16, weight: .medium)) }
                            }
                            .foregroundStyle(on ? theme.fg : theme.subtle)
                            .frame(width: 36, height: 36)
                            .background(on ? theme.active : .clear, in: .circle)
                            .frame(minWidth: 38, minHeight: 44)
                            .contentShape(.rect)
                        }
                        .buttonStyle(.plain)
                        // Not the section's own id: the list's reader would find this button first.
                        .id("bar:\(p.id)")
                        .accessibilityLabel(p.name)
                        .accessibilityAddTraits(on ? .isSelected : [])
                    }
                }
                // The chosen one's circle (36 in its 38) at the margin.
                .padding(.horizontal, Spacing.margin - 1)
            }
            .onChange(of: current) { _, id in if let id { withAnimation(.snappy(duration: 0.2)) { bar.scrollTo("bar:\(id)") } } }
        }
    }

    private func choose(_ e: String) {
        if !e.hasPrefix("mxc://") { EmojiCatalog.used(e) }
        done { onPick(e) }
    }

    private func done(_ pick: () -> Void) {
        Haptics.tap()
        pick()
        dismiss()
    }
}

/// Under your finger an emoji grows a little on a soft rounded square, so you see which one you're on.
private struct EmojiPress: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 1.15 : 1)
            .background { RoundedRectangle(cornerRadius: 12, style: .continuous).fill(theme.active).frame(width: 44, height: 44).opacity(configuration.isPressed ? 1 : 0) }
            .animation(.spring(duration: 0.2, bounce: 0.35), value: configuration.isPressed)
    }
}

/// Every emoji, in the web app's groups and order (Resources/emoji.json, from scripts/emoji.ts).
nonisolated enum EmojiCatalog {
    struct Emoji: Hashable, Sendable { let char: String; let group: Int; let label: String; let codes: [String]; let tags: [String] }
    struct Group { let id: Int; let name: String; let icon: String }
    private struct Entry: Decodable { let u: String; let g: Int; let l: String; let t: [String]; let k: [String] }

    static let groups = [
        Group(id: 0, name: "Smileys & emotion", icon: "smile"), Group(id: 1, name: "People & body", icon: "hand"),
        Group(id: 3, name: "Animals & nature", icon: "leaf"), Group(id: 4, name: "Food & drink", icon: "utensils"),
        Group(id: 5, name: "Travel & places", icon: "car"), Group(id: 6, name: "Activities", icon: "trophy"),
        Group(id: 7, name: "Objects", icon: "lightbulb"), Group(id: 8, name: "Symbols", icon: "heart"), Group(id: 9, name: "Flags", icon: "flag"),
    ]

    /// The emoji, and the search over them (EmojiSearch): with the meanings, read once.
    private static let loading = Task.detached(priority: .userInitiated) { () -> (all: [Emoji], search: EmojiSearch) in
        guard let url = Bundle.main.url(forResource: "emoji", withExtension: "json"), let data = try? Data(contentsOf: url),
              let entries = try? JSONDecoder().decode([Entry].self, from: data) else { return ([], EmojiSearch([], meaning: nil)) }
        let all = entries.filter { drawable($0.u) }.map { Emoji(char: $0.u, group: $0.g, label: $0.l, codes: $0.t, tags: $0.k) }
        return (all, EmojiSearch(all, meaning: .load()))
    }
    static func load() async -> [Emoji] { await loading.value.all }
    static func searcher() async -> EmojiSearch { await loading.value.search }

    /// Emoji newer than this phone's font come out as a box, or fall apart into several.
    private static func drawable(_ s: String) -> Bool {
        let line = CTLineCreateWithAttributedString(NSAttributedString(string: s, attributes: [.font: CTFontCreateWithName("AppleColorEmoji" as CFString, 20, nil)]))
        let runs = CTLineGetGlyphRuns(line) as? [CTRun] ?? []
        guard runs.reduce(0, { $0 + CTRunGetGlyphCount($1) }) == 1, let run = runs.first else { return false }
        // A character the emoji font lacks comes from the last resort font: a box with a ?.
        guard let font = (CTRunGetAttributes(run) as NSDictionary)[kCTFontAttributeName],
              (CTFontCopyPostScriptName(font as! CTFont) as String).contains("AppleColorEmoji") else { return false }
        var glyph = CGGlyph()
        CTRunGetGlyphs(run, CFRange(location: 0, length: 1), &glyph)
        return glyph != 0
    }

    /// How many times you've picked each emoji, for the search.
    static var usage: [String: Int] { UserDefaults.standard.dictionary(forKey: "emoji.usage") as? [String: Int] ?? [:] }

    static var recent: [String] { UserDefaults.standard.stringArray(forKey: "emoji.recent") ?? [] }

    static func used(_ e: String) {
        var counts = usage
        counts[e, default: 0] += 1
        UserDefaults.standard.set(counts, forKey: "emoji.usage")
        var list = recent.filter { $0 != e }
        list.insert(e, at: 0)
        UserDefaults.standard.set(Array(list.prefix(24)), forKey: "emoji.recent")
    }
}
