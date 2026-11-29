import SwiftUI

/// A round picture, or initials on a colour picked from the ID, as the web app draws them.
struct Avatar: View {
    var url: String?
    var name: String
    var id: String
    var size: CGFloat
    var online = false

    @Environment(\.theme) private var theme

    var body: some View {
        RemoteImage(mxc: url, size: size) {
            ZStack {
                Self.tint(id).opacity(theme.dark ? 0.32 : 0.18)
                Text(Self.initial(name))
                    .font(.system(size: size * 0.42, weight: .semibold, design: .rounded))
                    .foregroundStyle(Self.tint(id))
            }
        }
        .frame(width: size, height: size)
        .clipShape(.circle)
        .overlay(alignment: .bottomTrailing) {
            if online {
                Circle().fill(theme.success)
                    .frame(width: size * 0.3, height: size * 0.3)
                    .overlay(Circle().stroke(theme.main, lineWidth: 2))
                    .offset(x: 1, y: 1)
            }
        }
    }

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
