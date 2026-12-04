import SwiftUI
import UIKit

/// A colour from the web app's tokens (0–255 channels, 0–1 alpha).
nonisolated func C(_ r: Double, _ g: Double, _ b: Double, _ a: Double = 1) -> Color {
    Color(.sRGB, red: r / 255, green: g / 255, blue: b / 255, opacity: a)
}

extension Color {
    /// `#rrggbb`.
    nonisolated init?(hex: String) {
        let h = hex.hasPrefix("#") ? String(hex.dropFirst()) : hex
        guard h.count == 6, let n = UInt32(h, radix: 16) else { return nil }
        self = C(Double(n >> 16 & 255), Double(n >> 8 & 255), Double(n & 255))
    }
}

/// One of the web app's themes: the same tokens, the same names (src/app.css).
struct Theme: Identifiable, Equatable {
    let id: String
    let name: String
    let dark: Bool
    var main, raised, float, sunken, hover, active, line, lineStrong: Color
    var fg, muted, subtle: Color
    var accent, accentFg, mention, danger, success, warning: Color
    var mine, mineFg: Color
    /// Everyone else's bubbles.
    var theirs: Color { raised }
    var theirsFg: Color { fg }

    static func find(_ id: String, dark: Bool) -> Theme {
        let list = dark ? Theme.dark : Theme.light
        return list.first { $0.id == id } ?? list[0]
    }
}

/// A theme's thirteen colours, in the same places in every theme ('p:red' is each one's red).
enum Palette {
    struct Swatch: Identifiable, Hashable {
        let id: String
        let name: String
        let hex: String
        var color: Color { Color(hex: hex) ?? .gray }
    }

    static func of(_ theme: Theme) -> [Swatch] {
        let hexes = byTheme["\(theme.dark ? "dark" : "light"):\(theme.id)"] ?? byTheme[theme.dark ? "dark:default" : "light:default"] ?? []
        return zip(slots, hexes).map { Swatch(id: $0.id, name: $0.name, hex: $1) }
    }

    /// What a colour picker offers: the eleven hues and a grey halfway between the theme's two
    /// neutrals (which only repeat the text and background colours its Default already gives).
    static func choices(_ theme: Theme) -> [Swatch] {
        let p = of(theme)
        return p.filter { $0.id != "ink" && $0.id != "paper" } + [Swatch(id: "grey", name: "Grey", hex: grey(p))]
    }

    private static func grey(_ p: [Swatch]) -> String {
        let n = ["ink", "paper"].map { id in UInt32(p.first { $0.id == id }?.hex.dropFirst() ?? "808080", radix: 16) ?? 0x808080 }
        let mid = { (sh: UInt32) in ((n[0] >> sh & 255) + (n[1] >> sh & 255) + 1) / 2 }
        return String(format: "#%02x%02x%02x", mid(16), mid(8), mid(0))
    }

    /// A stored choice ('p:red' or '#rrggbb') as a colour in this theme.
    static func resolve(_ value: String, in theme: Theme) -> String? {
        if value == "p:grey" { return grey(of(theme)) }
        if value.hasPrefix("p:") { return of(theme).first { $0.id == value.dropFirst(2) }?.hex }
        return value.hasPrefix("#") && value.count == 7 ? value : nil
    }
}

/// White or near-black, whichever reads on the colour: at least `min` contrast (4.5 for small
/// text, 3 for bubbles, as texting apps do).
nonisolated func onColor(_ hex: String, min: Double = 4.5) -> Color {
    let h = hex.dropFirst()
    guard let n = UInt32(h, radix: 16) else { return .white }
    func lin(_ c: Double) -> Double { let c = c / 255; return c <= 0.03928 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4) }
    let l = 0.2126 * lin(Double(n >> 16 & 255)) + 0.7152 * lin(Double(n >> 8 & 255)) + 0.0722 * lin(Double(n & 255))
    return 1.05 / (l + 0.05) >= min ? .white : C(11, 11, 12)
}

/// Appearance, as the web app stores it: the mode, a theme for each, an accent and bubble colours.
@Observable
final class Appearance {
    enum Mode: String, CaseIterable { case system, light, dark }
    nonisolated enum Layout: String { case bubbles, rows }

    var mode: Mode { didSet { save("mode", mode.rawValue); applyWindowStyle() } }
    var lightTheme: String { didSet { save("theme.light", lightTheme) } }
    var darkTheme: String { didSet { save("theme.dark", darkTheme) } }
    /// 'theme' (the theme's own), 'p:<place>' or '#rrggbb'.
    var accent: String { didSet { save("theme.accent", accent) } }
    var bubbleMine: String { didSet { save("bubble.mine", bubbleMine) } }
    var bubbleTheirs: String { didSet { save("bubble.theirs", bubbleTheirs) } }
    var layout: Layout { didSet { save("layout", layout.rawValue) } }

    @ObservationIgnored private let defaults = UserDefaults.standard

    init() {
        let d = UserDefaults.standard
        mode = Mode(rawValue: d.string(forKey: "mode") ?? "") ?? .system
        lightTheme = d.string(forKey: "theme.light") ?? "default"
        darkTheme = d.string(forKey: "theme.dark") ?? "default"
        accent = d.string(forKey: "theme.accent") ?? "theme"
        bubbleMine = d.string(forKey: "bubble.mine") ?? "theme"
        bubbleTheirs = d.string(forKey: "bubble.theirs") ?? "theme"
        layout = Layout(rawValue: d.string(forKey: "layout") ?? "") ?? .bubbles
    }

    private func save(_ key: String, _ value: String) { defaults.set(value, forKey: key) }

    /// The theme on screen for the system's scheme, with the accent and bubble choices applied.
    func theme(systemDark: Bool) -> Theme {
        let dark = mode == .dark || (mode == .system && systemDark)
        var t = Theme.find(dark ? darkTheme : lightTheme, dark: dark)
        if let hex = Palette.resolve(accent, in: t), let c = Color(hex: hex) {
            t.accent = c
            t.accentFg = onColor(hex, min: 3)
            t.mention = c
        }
        if let hex = Palette.resolve(bubbleMine, in: t), let c = Color(hex: hex) {
            t.mine = c
            t.mineFg = onColor(hex, min: 3)
        }
        if let hex = Palette.resolve(bubbleTheirs, in: t), let c = Color(hex: hex) {
            t.raised = c.mix(with: t.main, by: 0.82)
        }
        return t
    }

    /// The window follows the chosen mode (a sheet already open follows too, which
    /// `preferredColorScheme` doesn't do).
    func applyWindowStyle() {
        let style: UIUserInterfaceStyle = switch mode { case .system: .unspecified; case .light: .light; case .dark: .dark }
        for scene in UIApplication.shared.connectedScenes {
            for window in (scene as? UIWindowScene)?.windows ?? [] { window.overrideUserInterfaceStyle = style }
        }
    }
}

extension EnvironmentValues {
    @Entry var theme: Theme = Theme.light[0]
}

/// Puts the theme for the current scheme in the environment.
struct Themed: ViewModifier {
    @Environment(Appearance.self) private var appearance
    @Environment(\.colorScheme) private var scheme

    func body(content: Content) -> some View {
        let theme = appearance.theme(systemDark: scheme == .dark)
        content
            .environment(\.theme, theme)
            .tint(theme.accent)
            .background(theme.main.ignoresSafeArea())
    }
}

extension View {
    func themed() -> some View { modifier(Themed()) }
}

// MARK: Text size

/// The web app's type sizes, scaled with the system's text size (Dynamic Type), up to a cap
/// where the layout still holds.
/// The text size every font of the app's scales by. Observed: a view that drew text at one size
/// redraws when it changes, and keeps everything else it holds.
@MainActor @Observable final class TextScale {
    private static let shared = TextScale()
    /// The system's, from the start: the first screen is drawn at the right size.
    private var category: UIContentSizeCategory = UIApplication.shared.preferredContentSizeCategory
    private static let metrics = UIFontMetrics(forTextStyle: .body)
    /// Every text asks on every redraw, from a handful of sizes: each is worked out once.
    @ObservationIgnored private var cache: [CGFloat: CGFloat] = [:]

    /// Follows the system's text size (FollowsTextSize sets it).
    static func follow(_ category: UIContentSizeCategory) {
        guard shared.category != category else { return }
        shared.cache = [:]
        shared.category = category
    }

    static func scaled(_ size: CGFloat) -> CGFloat {
        let s = shared
        let capped = min(s.category, .accessibilityMedium)
        if let hit = s.cache[size] { return hit }
        let value = metrics.scaledValue(for: size, compatibleWith: UITraitCollection(preferredContentSizeCategory: capped))
        s.cache[size] = value
        return value
    }
}

/// The system's own measures, so every screen and sheet lines up with its toolbars.
enum Spacing {
    /// From the screen's or a sheet's edge to what's on it: where the system puts its toolbar buttons.
    static let margin: CGFloat = 16
    /// From a sheet's top edge to the first thing on it, when it has no bar: the grabber's bottom
    /// (about 10pt down) and the margin under it, so nothing presses against the grabber.
    static let sheetTop: CGFloat = 26
    /// From a sheet's top edge to content centred under its grabber (an icon and a title): the
    /// grabber needs clear room above what's centred below it, which a corner button beside it
    /// doesn't.
    static let sheetHero: CGFloat = 32
    /// Between controls stacked or side by side.
    static let gap: CGFloat = 8
    /// From a group's edge to the text in its rows (and the headings over it): the system form's.
    static let rowText: CGFloat = 20
    /// A group's corners, as the system form draws them (measured against it): anything that sits
    /// on a page as a group does takes these.
    static let corner: CGFloat = 26
    /// An app icon's corners at a size: Apple's icon shape.
    static func iconCorner(_ size: CGFloat) -> CGFloat { size * 0.2237 }
}

extension Font {
    /// A system font at one of the design's sizes, following the system's text size.
    @MainActor static func ui(size: CGFloat, weight: Font.Weight = .regular, design: Font.Design = .default) -> Font {
        .system(size: TextScale.scaled(size), weight: weight, design: design)
    }
}

/// Passes the system's text size on to every font of the app's. Only what draws text redraws: a
/// new identity for everything (as this once gave it) threw away whatever the screens held, such
/// as a half-written message, an open sheet, or the sign-in's username.
struct FollowsTextSize: ViewModifier {
    @Environment(\.dynamicTypeSize) private var size

    func body(content: Content) -> some View {
        // After the update, not during it: a change made while views are being drawn redraws none.
        content.onChange(of: size, initial: true) { _, size in TextScale.follow(UIContentSizeCategory(size)) }
    }
}
