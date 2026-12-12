import SwiftUI

/// A round picture, or initials on a colour picked from the ID, as the web app draws them. A space's
/// is a rounded square, as on the web.
struct Avatar: View {
    var url: String?
    var name: String
    var id: String
    var size: CGFloat
    var square = false
    var online = false
    /// Someone whose presence the corner dot shows (green online, amber away), kept fresh while
    /// this is on screen.
    var presenceOf: String? = nil

    @Environment(\.theme) private var theme

    var body: some View {
        RemoteImage(mxc: url, size: size) {
            ZStack {
                Self.tint(id).opacity(theme.dark ? 0.32 : 0.18)
                Text(Self.initial(name))
                    .font(.system(size: size * 0.42, weight: .semibold, design: .rounded))
                    // Darker than its disc in a light theme: a yellow letter on pale yellow read at 1.5:1.
                    .foregroundStyle(theme.dark ? Self.tint(id) : Self.tint(id).mix(with: .black, by: 0.4))
            }
        }
        .frame(width: size, height: size)
        .clipShape(square ? AnyShape(Self.squircle(size)) : AnyShape(.circle))
        .overlay(alignment: .bottomTrailing) {
            if let presenceOf { PresenceDot(userId: presenceOf, size: size) }
            if online {
                Circle().fill(theme.success)
                    .frame(width: size * 0.3, height: size * 0.3)
                    .overlay(Circle().stroke(theme.main, lineWidth: 2))
                    .offset(x: 1, y: 1)
            }
        }
        // A picture of a name shown beside it: the name is what's read.
        .accessibilityHidden(true)
    }

    /// The web's rounded square: corners 30% of the side.
    static func squircle(_ size: CGFloat) -> RoundedRectangle { RoundedRectangle(cornerRadius: size * 0.3, style: .continuous) }

    static func initial(_ name: String) -> String {
        let trimmed = name.drop { $0 == "@" || $0 == "#" || $0 == "!" }
        return trimmed.first.map { String($0).uppercased() } ?? "?"
    }

    private static let tints: [Color] = [C(229, 72, 77), C(247, 107, 21), C(255, 197, 61), C(48, 164, 108), C(18, 165, 148), C(0, 144, 255), C(110, 86, 207), C(214, 64, 159)]
    static func tint(_ id: String) -> Color {
        var h: UInt32 = 0
        for b in id.utf8 { h = h &* 31 &+ UInt32(b) }
        return tints[Int(h % UInt32(tints.count))]
    }
}

/// The corner dot for someone's presence: green online, amber away, nothing offline or unknown.
private struct PresenceDot: View {
    let userId: String
    let size: CGFloat
    @Environment(Presences.self) private var presences
    @Environment(\.theme) private var theme

    var body: some View {
        let kind = presences.kind(userId)
        ZStack {
            if kind == .online || kind == .away {
                Circle().fill(kind == .online ? theme.success : theme.warning)
                    .frame(width: max(9, size * 0.28), height: max(9, size * 0.28))
                    .overlay(Circle().stroke(theme.main, lineWidth: 2))
                    .offset(x: 1, y: 1)
                    .transition(.scale.combined(with: .opacity))
                    .accessibilityLabel(kind == .online ? "Online" : "Away")
            }
        }
        .animation(.snappy(duration: 0.2), value: kind)
        .modifier(WatchPresence(userId: userId))
    }
}
