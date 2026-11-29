import SwiftUI

/// The colour picker every colour choice uses: the theme's thirteen colours and a custom one,
/// in two rows of seven. Picking the chosen one again goes back to the theme's own.
struct PickerRow: View {
    enum Bubble { case mine, theirs }
    let title: String
    @Binding var value: String
    var bubble: Bubble?
    @Environment(\.theme) private var theme
    @State private var custom: Color = .blue

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text(title).font(.ui(size: 16))
            let swatches = Palette.of(theme)
            let columns = Array(repeating: GridItem(.flexible(), spacing: 0), count: 7)
            LazyVGrid(columns: columns, spacing: 0) {
                ForEach(swatches) { s in
                    let on = value == "p:\(s.id)"
                    Button { value = on ? "theme" : "p:\(s.id)"; Haptics.selection() } label: { swatch(hex: s.hex, on: on).frame(minWidth: 44, minHeight: 44).contentShape(.rect) }
                        .buttonStyle(.plain)
                        .accessibilityLabel(s.name)
                        .accessibilityAddTraits(on ? .isSelected : [])
                        .accessibilityHint(on ? "Goes back to the theme’s own" : "")
                }
                ColorPicker("Custom", selection: Binding(get: { value.hasPrefix("#") ? Color(hex: value) ?? custom : custom }, set: { c in
                    custom = c
                    value = c.hexString
                }), supportsOpacity: false)
                .labelsHidden()
                .frame(width: 30, height: 30)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
    }

    private func swatch(hex: String, on: Bool) -> some View {
        let color = Color(hex: hex) ?? .gray
        let fill: Color = bubble == .theirs ? color.mix(with: theme.main, by: 0.82) : color
        return ZStack {
            Circle().fill(fill)
            Circle().strokeBorder(theme.dark ? .white.opacity(0.16) : .black.opacity(0.1), lineWidth: 1)
            if bubble != nil {
                Text("Aa").font(.system(size: 10, weight: .bold))
                    .foregroundStyle(bubble == .mine ? onColor(hex, min: 3) : theme.fg)
            }
        }
        .frame(width: 30, height: 30)
        .padding(3)
        .overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 2))
    }
}

extension Color {
    var hexString: String {
        let c = UIColor(self).resolvedColor(with: .current)
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        c.getRed(&r, green: &g, blue: &b, alpha: &a)
        return String(format: "#%02x%02x%02x", Int(max(0, min(1, r)) * 255), Int(max(0, min(1, g)) * 255), Int(max(0, min(1, b)) * 255))
    }
}

/// Themes three to a row, each a small picture of itself.
struct ThemeGrid: View {
    let themes: [Theme]
    @Binding var selected: String
    @Environment(\.theme) private var theme

    var body: some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 12), count: 3), spacing: 12) {
            ForEach(themes) { t in
                let on = selected == t.id
                Button { selected = t.id; Haptics.selection() } label: {
                    preview(t)
                        .padding(3)
                        .overlay(RoundedRectangle(cornerRadius: 19, style: .continuous).stroke(on ? theme.fg : .clear, lineWidth: 2))
                        .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .accessibilityLabel(t.name)
                .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
    }

    /// The theme as itself, as the web app draws it: its background, a message to you and one
    /// from you (the names are for VoiceOver; the colours say which is which).
    private func preview(_ t: Theme) -> some View {
        RoundedRectangle(cornerRadius: 16, style: .continuous)
            .fill(t.main)
            .overlay {
                GeometryReader { g in
                    VStack(spacing: g.size.height * 0.09) {
                        Capsule().fill(t.raised).frame(width: g.size.width * 0.64 * 0.76, height: g.size.height * 0.18)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        Capsule().fill(t.mine).frame(width: g.size.width * 0.48 * 0.76, height: g.size.height * 0.18)
                            .frame(maxWidth: .infinity, alignment: .trailing)
                    }
                    .padding(.horizontal, g.size.width * 0.12)
                    .frame(maxHeight: .infinity)
                }
            }
            .overlay(RoundedRectangle(cornerRadius: 16, style: .continuous).stroke(theme.line, lineWidth: 1))
            .aspectRatio(4 / 3, contentMode: .fit)
    }
}
