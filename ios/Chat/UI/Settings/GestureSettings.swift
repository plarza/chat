import SwiftUI

/// How you work with messages on a phone: swiping to reply, double-tapping to react, swiping
/// back, and the taps you feel. The preview acts the gestures out as they're set.
struct GestureSettings: View {
    @Environment(Prefs.self) private var prefs
    @Environment(\.theme) private var theme

    var body: some View {
        @Bindable var prefs = prefs
        SettingsPage(title: "Gestures") {
            // On the chat's own ground with its own bubbles, as Appearance's preview is: on the
            // sunken surface the others' bubble, the same grey, all but vanished.
            SettingsCard(surface: false) {
                GesturePreview()
                    .background(theme.main, in: .rect(cornerRadius: Spacing.corner, style: .continuous))
                    .overlay(RoundedRectangle(cornerRadius: Spacing.corner, style: .continuous).stroke(theme.line, lineWidth: 1))
            }
            SettingsGroup(footer: prefs.swipeToReply && prefs.replyDirection == .right ? "Swiping right replies, so go back from the screen’s left edge." : nil) {
                ToggleRow(title: "Swipe to reply", isOn: $prefs.swipeToReply)
                if prefs.swipeToReply {
                    ChoiceRow(title: "Swipe direction", options: [(Prefs.ReplyDirection.left, "Left"), (.right, "Right")], selection: $prefs.replyDirection)
                }
                ToggleRow(title: "Double-tap to react", isOn: $prefs.doubleTapToReact)
                ToggleRow(title: "Swipe anywhere to go back",
                          isOn: Binding(get: { prefs.backFromAnywhere }, set: { prefs.swipeBackAnywhere = $0 }),
                          disabled: prefs.swipeToReply && prefs.replyDirection == .right)
            }
            SettingsGroup {
                ToggleRow(title: "Haptics", isOn: $prefs.haptics)
            }
        }
        .animation(.snappy(duration: 0.25), value: prefs.swipeToReply)
    }
}

/// Two messages acting out the gestures as they're set: one slides to reply, one gets the quick
/// reaction on a double tap.
private struct GesturePreview: View {
    @Environment(Prefs.self) private var prefs
    @Environment(Reactions.self) private var reactions
    @Environment(\.theme) private var theme

    private enum Step: CaseIterable { case rest, swipe, release, tap, react, hold }

    var body: some View {
        PhaseAnimator(Step.allCases, trigger: "\(prefs.swipeToReply)\(prefs.replyDirection)\(prefs.doubleTapToReact)\(reactions.first)") { step in
            VStack(alignment: .leading, spacing: 10) {
                theirs("Did you see the new proof?", swipe: step)
                mine("Reading it now", react: step)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
        } animation: { step in
            switch step {
            case .rest: .smooth(duration: 0.6)
            case .swipe: .smooth(duration: 0.45)
            case .release: .spring(duration: 0.4, bounce: 0.35)
            case .tap: .smooth(duration: 0.5)
            case .react: .spring(duration: 0.35, bounce: 0.5)
            case .hold: .smooth(duration: 1.2)
            }
        }
        .accessibilityHidden(true)
    }

    private func theirs(_ text: String, swipe step: Step) -> some View {
        let sign: CGFloat = prefs.replyDirection == .left ? -1 : 1
        let dx: CGFloat = prefs.swipeToReply && step == .swipe ? 56 * sign : 0
        return HStack {
            Text(text).font(.ui(size: 15)).padding(.horizontal, 12).padding(.vertical, 8)
                .background(theme.theirs, in: .rect(cornerRadius: 18, style: .continuous))
                .foregroundStyle(theme.theirsFg)
                .offset(x: dx)
                .background(alignment: prefs.replyDirection == .left ? .trailing : .leading) {
                    Image(icon: "reply").font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(theme.muted)
                        .frame(width: 30, height: 30).glassEffect(.regular, in: .circle)
                        .scaleEffect(dx == 0 ? 0.3 : 1).opacity(dx == 0 ? 0 : 1)
                        .offset(x: prefs.replyDirection == .left ? -6 : 6)
                }
            Spacer(minLength: 40)
        }
    }

    private func mine(_ text: String, react step: Step) -> some View {
        let reacted = prefs.doubleTapToReact && (step == .react || step == .hold)
        let pressed = prefs.doubleTapToReact && step == .tap
        return HStack {
            Spacer(minLength: 40)
            Text(text).font(.ui(size: 15)).padding(.horizontal, 12).padding(.vertical, 8)
                .background(theme.mine, in: .rect(cornerRadius: 18, style: .continuous))
                .foregroundStyle(theme.mineFg)
                .scaleEffect(pressed ? 0.94 : 1)
                .overlay(alignment: .bottomLeading) {
                    Text(reactions.first).font(.ui(size: 13))
                        .padding(.horizontal, 6).frame(minHeight: 22)
                        .background(theme.main, in: .capsule)
                        .overlay(Capsule().stroke(theme.line, lineWidth: 1))
                        .offset(x: -8, y: 14)
                        .scaleEffect(reacted ? 1 : 0.2, anchor: .center)
                        .opacity(reacted ? 1 : 0)
                }
        }
        .padding(.bottom, 10)
    }
}
