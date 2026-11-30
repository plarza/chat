import SwiftUI

/// The colour picker every colour choice uses (accent, bubbles, name colour), in two rows of seven:
/// Default (what you get without choosing, drawn in that colour), the theme's hues and a grey,
/// then a custom colour. A palette pick is its place ('p:red'), so it follows the theme. Its
/// label sits over its card, as every heading on these pages does.
struct ColorChoice: View {
    let title: String
    /// 'p:<place>', '#rrggbb', or nil for Default.
    let value: String?
    /// The colour Default gives.
    let fallback: Color
    let pick: (String?) -> Void
    @Environment(\.theme) private var theme
    @State private var custom: Color = .blue

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SectionLabel(title)
            let columns = Array(repeating: GridItem(.flexible(), spacing: 0), count: 7)
            LazyVGrid(columns: columns, spacing: 6) {
                swatch(fallback, on: value == nil, name: "Default") { pick(nil) }
                ForEach(Palette.choices(theme)) { s in
                    let on = value == "p:\(s.id)"
                    swatch(s.color, on: on, name: s.name) { pick("p:\(s.id)") }
                }
                let chosen = value?.hasPrefix("#") == true ? value.flatMap { Color(hex: $0) } : nil
                // As the web app draws it: a + until a colour is chosen, then that colour. The
                // system's picker sits on top, all but invisible, to take the tap.
                ZStack {
                    if let chosen {
                        Circle().fill(chosen)
                        Circle().strokeBorder(theme.dark ? .white.opacity(0.16) : .black.opacity(0.1), lineWidth: 1)
                    } else {
                        Circle().strokeBorder(theme.lineStrong, lineWidth: 1.5)
                        Image(systemName: "plus").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
                    }
                }
                .frame(width: 30, height: 30)
                .padding(3)
                .overlay(Circle().stroke(chosen != nil ? theme.fg : .clear, lineWidth: 2))
                .overlay {
                    ColorPicker("Custom", selection: Binding(get: { chosen ?? custom }, set: { c in
                        custom = c
                        pick(c.hexString)
                    }), supportsOpacity: false)
                    .labelsHidden()
                    .scaleEffect(1.3)
                    .opacity(0.02)
                }
                .frame(minWidth: 44, minHeight: 44)
                .accessibilityElement(children: .contain)
                .accessibilityLabel("Custom")
                .accessibilityAddTraits(chosen != nil ? .isSelected : [])
            }
            .padding(.horizontal, 8)
            .padding(.vertical, 10)
            .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
        }
    }

    private func swatch(_ color: Color, on: Bool, name: String, action: @escaping () -> Void) -> some View {
        Button { action(); Haptics.selection() } label: {
            ZStack {
                Circle().fill(color)
                Circle().strokeBorder(theme.dark ? .white.opacity(0.16) : .black.opacity(0.1), lineWidth: 1)
            }
            .frame(width: 30, height: 30)
            .padding(3)
            .overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 2))
            .frame(minWidth: 44, minHeight: 44)
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityLabel(name)
        .accessibilityAddTraits(on ? .isSelected : [])
    }
}

/// Appearance's preview: a short exchange drawn with the timeline's own message rows, so every
/// choice on the page (mode, theme, layout, accent, bubble colours) shows here at once.
struct AppearancePreview: View {
    @Environment(Appearance.self) private var appearance
    @Environment(Session.self) private var session
    @Environment(Reactions.self) private var reactions
    @Environment(\.theme) private var theme
    @Namespace private var media

    var body: some View {
        let config = RowConfig(layout: appearance.layout, swipeToReply: false, doubleTap: false)
        VStack(spacing: 0) {
            row(theirs, config: config, grouped: false)
            row(mine, config: config, grouped: appearance.layout == .bubbles)
        }
        .padding(.vertical, 12)
        .frame(maxWidth: .infinity)
        .background(theme.main, in: .rect(cornerRadius: 22, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 22, style: .continuous).stroke(theme.line, lineWidth: 1))
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }

    private func row(_ e: TEvent, config: RowConfig, grouped: Bool) -> some View {
        MessageRow(event: e, grouped: grouped, tail: true, isDM: false, inThread: false, read: false, highlighted: false,
                   config: config, media: media, onReact: { _ in }, onReply: {}, onEdit: {}, onDelete: {}, onRetry: {},
                   onThread: {}, onView: { _ in }, onJump: { _ in }, onMoreReactions: {})
    }

    private var theirs: TEvent {
        TEvent(eventId: "$preview1", senderId: "@mira:preview", senderName: "Mira", isOwn: false, date: .now.addingTimeInterval(-60),
               content: .text(body: "Did you see the new proof?", html: nil, kind: .text), edited: false, editable: false, canReply: false,
               reactions: [TReaction(key: reactions.first, count: 1, mine: true, senders: [session.userId ?? ""])], readBy: [], sending: false, failed: false,
               replyTo: nil, threadCount: 0, threadLatest: nil, jumbo: false)
    }

    private var mine: TEvent {
        TEvent(eventId: "$preview2", senderId: session.userId ?? "@you:preview", senderName: session.displayName ?? "You", senderAvatar: session.avatarURL,
               isOwn: true, date: .now, content: .text(body: "Reading it now", html: nil, kind: .text), edited: false, editable: false, canReply: false,
               reactions: [], readBy: [], sending: false, failed: false, replyTo: nil, threadCount: 0, threadLatest: nil, jumbo: false)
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
