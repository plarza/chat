import SwiftUI

/// Every emoji, by category, searchable by name, with the ones you've used lately first.
struct EmojiPicker: View {
    let onPick: (String) -> Void
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""
    @State private var recent = EmojiCatalog.recent
    @FocusState private var searching: Bool

    private var results: [EmojiCatalog.Emoji] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased()
        guard !q.isEmpty else { return [] }
        return EmojiCatalog.all.filter { $0.name.contains(q) }
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                Image(systemName: "magnifyingglass").foregroundStyle(theme.subtle)
                TextField("Search emoji", text: $query)
                    .textInputAutocapitalization(.never).autocorrectionDisabled()
                    .focused($searching)
                if !query.isEmpty {
                    Button { query = "" } label: { Image(systemName: "xmark.circle.fill").foregroundStyle(theme.subtle).frame(width: 44, height: 44).contentShape(.rect) }
                        .buttonStyle(.plain).accessibilityLabel("Clear")
                }
            }
            .font(.ui(size: 16))
            .padding(.horizontal, 14).frame(minHeight: 44)
            .background(theme.sunken, in: .capsule)
            .padding(.horizontal, 14).padding(.top, 20).padding(.bottom, 8)

            ScrollView {
                LazyVStack(alignment: .leading, spacing: 0, pinnedViews: [.sectionHeaders]) {
                    if !query.isEmpty {
                        grid(results)
                        if results.isEmpty { EmptyState(icon: "face.dashed", title: "No emoji found", detail: "Try another word, like “heart” or “smile”.") }
                    } else {
                        if !recent.isEmpty { section("Recently used", recent.map { EmojiCatalog.Emoji(char: $0, name: "") }) }
                        ForEach(EmojiCatalog.groups, id: \.name) { g in section(g.name, g.emoji) }
                    }
                }
                .padding(.horizontal, 10)
                .padding(.bottom, 20)
            }
            .scrollDismissesKeyboard(.immediately)
        }
        .background(theme.main)
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.visible)
    }

    private func section(_ title: String, _ emoji: [EmojiCatalog.Emoji]) -> some View {
        Section {
            grid(emoji)
        } header: {
            Text(title).font(.ui(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.horizontal, 6).padding(.vertical, 8)
                .background(theme.main)
        }
    }

    private func grid(_ emoji: [EmojiCatalog.Emoji]) -> some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: 8), spacing: 0) {
            ForEach(emoji, id: \.char) { e in
                Button {
                    EmojiCatalog.used(e.char)
                    Haptics.tap()
                    onPick(e.char)
                    dismiss()
                } label: {
                    Text(e.char).font(.system(size: 30)).frame(maxWidth: .infinity, minHeight: 46).contentShape(.rect)
                }
                .buttonStyle(EmojiPress())
                .accessibilityLabel(e.name.isEmpty ? e.char : e.name)
            }
        }
    }
}

/// Under your finger an emoji grows a little on a soft disc, so you see which one you're on.
private struct EmojiPress: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 1.18 : 1)
            .background { Circle().fill(theme.active).frame(width: 46, height: 46).opacity(configuration.isPressed ? 1 : 0) }
            .animation(.spring(duration: 0.22, bounce: 0.4), value: configuration.isPressed)
    }
}

/// The emoji Unicode has as pictures, from the system's own character data: names for search,
/// grouped as keyboards group them.
enum EmojiCatalog {
    struct Emoji: Hashable { let char: String; let name: String }
    struct Group { let name: String; let emoji: [Emoji] }

    static let groups: [Group] = {
        let ranges: [(String, [ClosedRange<UInt32>])] = [
            ("Smileys & people", [0x1F600...0x1F64F, 0x1F910...0x1F92F, 0x1F970...0x1F97F, 0x1F9D0...0x1F9DF, 0x1FAE0...0x1FAEF, 0x1F44A...0x1F450, 0x1F466...0x1F487, 0x1F574...0x1F57A, 0x1F930...0x1F93E, 0x1F9B0...0x1F9B9, 0x1F9CD...0x1F9CF, 0x1FAF0...0x1FAF8]),
            ("Animals & nature", [0x1F400...0x1F43F, 0x1F980...0x1F9AE, 0x1F331...0x1F344, 0x1F490...0x1F490, 0x1F338...0x1F33F, 0x1FAB0...0x1FABF, 0x1F308...0x1F30F, 0x2600...0x2604]),
            ("Food & drink", [0x1F345...0x1F37F, 0x1F950...0x1F96F, 0x1F9C0...0x1F9CB, 0x1FAD0...0x1FADF]),
            ("Activities", [0x1F380...0x1F3CF, 0x26BD...0x26BE, 0x1F93F...0x1F94F, 0x1F9E9...0x1F9FF, 0x1FA80...0x1FA8F]),
            ("Travel & places", [0x1F3D4...0x1F3F0, 0x1F680...0x1F6FF, 0x1F30D...0x1F320, 0x26F0...0x26FD]),
            ("Objects", [0x1F4A0...0x1F4FF, 0x1F500...0x1F53D, 0x1F550...0x1F567, 0x1F9E0...0x1F9E8, 0x1FA90...0x1FAAF, 0x231A...0x23FF]),
            ("Symbols", [0x2764...0x2764, 0x1F493...0x1F49F, 0x2705...0x27BF, 0x2B00...0x2BFF, 0x1F191...0x1F19A, 0x1F7E0...0x1F7F0, 0x2648...0x2653, 0x267F...0x26AA]),
        ]
        var seen = Set<String>()
        return ranges.map { name, rs in
            var list: [Emoji] = []
            for r in rs {
                for v in r {
                    guard let s = Unicode.Scalar(v), s.properties.isEmoji else { continue }
                    let char = s.properties.isEmojiPresentation ? String(s) : String(s) + "\u{FE0F}"
                    guard s.properties.isEmojiPresentation || [0x2764, 0x2600, 0x2601, 0x26A1, 0x2B50, 0x2705, 0x2728, 0x274C, 0x2753, 0x2757, 0x231A, 0x23F0].contains(v) || v >= 0x2600 && v < 0x2800 && s.properties.isEmoji,
                          seen.insert(char).inserted else { continue }
                    list.append(Emoji(char: char, name: (s.properties.name ?? "").lowercased()))
                }
            }
            return Group(name: name, emoji: list)
        }
    }()

    static let all: [Emoji] = groups.flatMap(\.emoji)

    static var recent: [String] { UserDefaults.standard.stringArray(forKey: "emoji.recent") ?? [] }

    static func used(_ e: String) {
        var list = recent.filter { $0 != e }
        list.insert(e, at: 0)
        UserDefaults.standard.set(Array(list.prefix(24)), forKey: "emoji.recent")
    }
}
