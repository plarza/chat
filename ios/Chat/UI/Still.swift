import SwiftUI

/// A video's play mark over its still: a frosted disc, so it reads on a dark frame or a light one.
struct PlayMark: View {
    var size: CGFloat
    var body: some View {
        Image(icon: "play-fill").font(.system(size: size * 0.4)).foregroundStyle(.white)
            .offset(x: size * 0.03)
            .frame(width: size, height: size)
            .background(.ultraThinMaterial, in: .circle)
            .background(.black.opacity(0.18), in: .circle)
            .overlay(Circle().stroke(.white.opacity(0.35), lineWidth: 0.75))
            .environment(\.colorScheme, .dark)
            .shadow(color: .black.opacity(0.25), radius: 6, y: 2)
            .accessibilityHidden(true)
    }
}

/// A message's picture, small, where the message is a line: a reply, the chat list, the message
/// you're replying to. A video's frame carries its play mark.
struct StillThumb: View {
    let still: Still
    var size: CGFloat
    var corner: CGFloat = 5
    @Environment(\.theme) private var theme

    var body: some View {
        RemoteImage(json: still.media.json, size: size) { theme.raised }
            .frame(width: size, height: size)
            .clipShape(.rect(cornerRadius: corner, style: .continuous))
            .overlay(RoundedRectangle(cornerRadius: corner, style: .continuous).stroke(theme.line, lineWidth: 0.5))
            .overlay {
                if still.video {
                    Image(icon: "play-fill").font(.system(size: max(7, size * 0.34))).foregroundStyle(.white)
                        .shadow(color: .black.opacity(0.45), radius: 2)
                }
            }
            .accessibilityHidden(true)
    }
}
