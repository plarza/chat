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
        VStack(alignment: .leading, spacing: 12) {
            Text(title).font(.system(size: 16))
            let swatches = Palette.of(theme)
            let columns = Array(repeating: GridItem(.flexible(), spacing: 0), count: 7)
            LazyVGrid(columns: columns, spacing: 10) {
                ForEach(swatches) { s in
                    let on = value == "p:\(s.id)"
                    Button { value = on ? "theme" : "p:\(s.id)" } label: { swatch(hex: s.hex, on: on) }
                        .buttonStyle(.plain)
                        .accessibilityLabel(s.name)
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
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 10), count: 3), spacing: 14) {
            ForEach(themes) { t in
                let on = selected == t.id
                Button { selected = t.id } label: {
                    VStack(alignment: .leading, spacing: 6) {
                        preview(t)
                            .padding(3)
                            .overlay(RoundedRectangle(cornerRadius: 19, style: .continuous).stroke(on ? theme.fg : .clear, lineWidth: 2))
                        Text(t.name).font(.system(size: 12.5, weight: on ? .semibold : .regular))
                            .foregroundStyle(on ? theme.fg : theme.muted).lineLimit(2).padding(.leading, 4)
                    }
                }
                .buttonStyle(.plain)
            }
        }
    }

    private func preview(_ t: Theme) -> some View {
        let pal = Palette.of(t)
        return RoundedRectangle(cornerRadius: 16, style: .continuous)
            .fill(t.main)
            .overlay(alignment: .topLeading) {
                VStack(alignment: .leading, spacing: 5) {
                    HStack(spacing: 3) { ForEach(0..<3) { i in Circle().fill(t.fg.opacity(i == 0 ? 1 : 0.3)).frame(width: 6, height: 6) } }
                    Capsule().fill(t.fg.opacity(0.55)).frame(width: 28, height: 4)
                    Capsule().fill(t.raised).frame(width: 40, height: 4)
                    Spacer()
                    HStack {
                        Spacer()
                        Capsule().fill(t.mine).frame(width: 34, height: 10)
                    }
                    HStack {
                        Capsule().fill(t.raised).frame(width: 40, height: 10)
                        Spacer()
                        Circle().fill(Color(hex: pal.first { $0.id == "blue" }?.hex ?? "#0a84ff") ?? .blue).frame(width: 0, height: 0)
                    }
                }
                .padding(9)
            }
            .overlay(RoundedRectangle(cornerRadius: 16, style: .continuous).stroke(theme.line, lineWidth: 1))
            .aspectRatio(1.4, contentMode: .fit)
    }
}
