import SwiftUI

/// Your six reactions, in one row: tap one to swap it for another emoji, drag it to move it. The
/// first is what a double tap adds. The same six as the web app's, from your account.
struct ReactionsEditor: View {
    @Environment(Reactions.self) private var reactions
    @Environment(\.theme) private var theme
    /// The slot whose emoji is being chosen.
    @State private var choosing: Slot?
    /// The slot being dragged, and how far.
    @State private var dragging: Int?
    @State private var dx: CGFloat = 0
    @State private var step: CGFloat = 52

    struct Slot: Identifiable { let id: Int }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SectionLabel("Reactions")
            HStack(spacing: 0) {
                ForEach(Array(reactions.list.enumerated()), id: \.element) { i, r in
                    slot(r, at: i).frame(maxWidth: .infinity)
                }
            }
            .padding(.horizontal, 6)
            .padding(.vertical, 12)
            .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
            .onGeometryChange(for: CGFloat.self) { ($0.size.width - 12) / CGFloat(Reactions.count) } action: { step = $0 }
        }
        .sheet(item: $choosing) { s in
            EmojiPicker { reactions.replace(s.id, with: $0) }.themedSheet()
        }
    }

    private var target: Int? {
        guard let from = dragging else { return nil }
        return max(0, min(Reactions.count - 1, from + Int((dx / step).rounded())))
    }

    private func offset(_ i: Int) -> CGFloat {
        guard let from = dragging, let to = target else { return 0 }
        if i == from { return dx }
        if from < to, i > from, i <= to { return -step }
        if from > to, i < from, i >= to { return step }
        return 0
    }

    private func slot(_ r: String, at i: Int) -> some View {
        let lifted = dragging == i
        return Group {
            if r.hasPrefix("mxc://") {
                RemoteImage(mxc: r, size: 64) { Color.clear }.frame(width: 28, height: 28)
            } else {
                Text(r).font(.system(size: 25))
            }
        }
        .frame(width: 46, height: 46)
        .background(theme.main, in: .circle)
        .shadow(color: .black.opacity(lifted ? 0.18 : 0), radius: 9, y: 5)
        .scaleEffect(lifted ? 1.08 : 1)
        .offset(x: offset(i))
        .zIndex(lifted ? 1 : 0)
        .animation(lifted ? nil : .snappy(duration: 0.2), value: offset(i))
        .contentShape(.circle)
        .onTapGesture { choosing = Slot(id: i) }
        .gesture(
            DragGesture(minimumDistance: 6)
                .onChanged { g in
                    if dragging == nil { dragging = i; Haptics.tap() }
                    let before = target
                    dx = g.translation.width
                    if target != before { Haptics.selection() }
                }
                .onEnded { _ in
                    if let from = dragging, let to = target { reactions.move(from: from, to: to) }
                    dragging = nil
                    dx = 0
                }
        )
        .accessibilityElement()
        .accessibilityLabel(r.hasPrefix("mxc://") ? "Custom emoji" : r)
        .accessibilityHint(i == 0 ? "First: a double tap adds it. Double-tap to change it." : "Double-tap to change it.")
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { choosing = Slot(id: i) }
        .accessibilityAdjustableAction { dir in
            switch dir {
            case .increment: reactions.move(from: i, to: min(Reactions.count - 1, i + 1))
            case .decrement: reactions.move(from: i, to: max(0, i - 1))
            @unknown default: break
            }
        }
    }
}
