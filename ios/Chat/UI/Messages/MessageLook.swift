import AzaList
import SwiftUI
import UIKit

/// The theme and text size as drawn rows take them: colours and fonts already worked out. A change
/// of either is a new look, and what's on screen is drawn again in that frame.
nonisolated struct MessageLook: Hashable, @unchecked Sendable {
    /// Symbols, drawn once: a row only colours them.
    struct Icons: Hashable, @unchecked Sendable {
        let images: [String: CGImage]
        static func == (a: Icons, b: Icons) -> Bool { a.images.count == b.images.count }
        func hash(into h: inout Hasher) { h.combine(images.count) }
    }

    var main, raised, sunken, line, lineStrong, fg, muted, subtle, accent, accentFg, danger, mine, mineFg, theirs, theirsFg, mention: CGColor
    var dark: Bool
    var rows: Bool
    /// The reader's text size over the standard one.
    var scale: CGFloat
    var body, bodyMine, small, smallMine, caption, captionStrong, captionMine, foot, name, count, countMine, notice, day, jumbo, deleted, deletedMine, file, fileMine: TextStyle
    var icons: Icons

    @MainActor init(_ theme: Theme, rows: Bool) {
        func c(_ x: Color) -> CGColor { UIColor(x).cgColor }
        main = c(theme.main); raised = c(theme.raised); sunken = c(theme.sunken); line = c(theme.line); lineStrong = c(theme.lineStrong)
        fg = c(theme.fg); muted = c(theme.muted); subtle = c(theme.subtle); accent = c(theme.accent); accentFg = c(theme.accentFg)
        danger = c(theme.danger); mine = c(theme.mine); mineFg = c(theme.mineFg); theirs = c(theme.theirs); theirsFg = c(theme.theirsFg); mention = c(theme.mention)
        dark = theme.dark
        self.rows = rows
        scale = TextScale.scaled(100) / 100
        let (fg, mineFg, accent, muted, subtle, danger) = (fg, mineFg, accent, muted, subtle, danger), mention = mention
        func style(_ size: CGFloat, _ ink: CGColor, weight: UIFont.Weight = .regular, link: CGColor? = nil, digits: Bool = false, italic: Bool = false) -> TextStyle {
            let size = TextScale.scaled(size)
            var font = digits ? UIFont.monospacedDigitSystemFont(ofSize: size, weight: weight) : UIFont.systemFont(ofSize: size, weight: weight)
            if italic, let d = font.fontDescriptor.withSymbolicTraits(.traitItalic) { font = UIFont(descriptor: d, size: size) }
            var s = TextStyle(font: font as CTFont, ink: ink, link: link ?? accent, mention: link ?? mention, quote: link == nil ? muted : ink.copy(alpha: 0.7) ?? ink,
                              codeFill: ink.copy(alpha: 0.12) ?? ink, highlight: accent.copy(alpha: 0.3) ?? accent)
            s.inks = ["accent": accent, "muted": muted, "subtle": subtle, "danger": danger]
            s.scale = TextScale.scaled(100) / 100
            s.blockSpacing = 4
            return s
        }
        body = style(16.5, fg); bodyMine = style(16.5, mineFg, link: mineFg)
        small = style(15, fg); smallMine = style(15, mineFg, link: mineFg)
        caption = style(13, fg); captionStrong = style(13, fg, weight: .semibold); captionMine = style(13, mineFg, link: mineFg)
        foot = style(11, subtle, weight: .medium, digits: true)
        name = style(12.5, fg, weight: .semibold)
        count = style(13, muted, weight: .semibold, digits: true); countMine = style(13, accent, weight: .semibold, digits: true)
        notice = style(12.5, subtle); day = style(12, subtle, weight: .semibold)
        jumbo = style(44, fg)
        deleted = style(15, muted, italic: true); deletedMine = style(15, mineFg.copy(alpha: 0.7) ?? mineFg, link: mineFg, italic: true)
        file = style(15, fg, weight: .medium); fileMine = style(15, mineFg, weight: .medium, link: mineFg)
        icons = Self.drawn
    }

    @MainActor private static let drawn: Icons = {
        let names = ["file", "file-archive", "file-code", "file-spreadsheet", "file-text", "film", "image", "presentation", "audio-lines", "trash", "lock", "map-pin", "chart-bar",
                     "pin", "chevron-right", "chevron-down", "phone", "circle-alert", "clock", "check", "reply", "play"]
        return Icons(images: Dictionary(uniqueKeysWithValues: names.compactMap { name in
            let config = UIImage.SymbolConfiguration(pointSize: 32, weight: .medium)
            guard let symbol = UIImage(systemName: sfSymbols[name] ?? "\(name).fill", withConfiguration: config) ?? UIImage(systemName: name, withConfiguration: config) else { return nil }
            let image = UIGraphicsImageRenderer(size: symbol.size).image { _ in symbol.withTintColor(.black, renderingMode: .alwaysOriginal).draw(at: .zero) }
            return image.cgImage.map { (name, $0) }
        }))
    }()
}

extension Color {
    /// A person's own colour, or the one their picture has, dark or light enough to read.
    @MainActor static func name(_ id: String, chosen: Color?, dark: Bool) -> CGColor {
        if let chosen { return UIColor(chosen).cgColor }
        let tint = Avatar.tint(id)
        return UIColor(dark ? tint.mix(with: .white, by: 0.25) : tint.mix(with: .black, by: 0.35)).cgColor
    }
}
