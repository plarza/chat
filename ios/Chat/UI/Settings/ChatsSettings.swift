import SwiftUI

/// How you work with messages on a phone: swiping to reply, double-tapping to react, swiping back.
struct ChatsSettings: View {
    @Environment(Prefs.self) private var prefs
    @Environment(\.theme) private var theme
    @State private var choosing = false

    var body: some View {
        @Bindable var prefs = prefs
        SettingsPage(title: "Chats") {
            GesturePreview()
                .padding(.top, 8)

            SectionLabel("Gestures")
            SettingsGroup {
                ToggleRow(title: "Swipe to reply", icon: "arrowshape.turn.up.left", isOn: $prefs.swipeToReply)
                if prefs.swipeToReply {
                    SettingsRow("Swipe direction", icon: "arrow.left.and.right") {
                        Segmented(options: [(Prefs.ReplyDirection.left, "Left"), (.right, "Right")], selection: $prefs.replyDirection)
                    }
                }
                ToggleRow(title: "Double-tap to react", icon: "hand.tap", isOn: $prefs.doubleTapToReact)
                if prefs.doubleTapToReact { reactionPicker }
                ToggleRow(title: "Swipe anywhere to go back", icon: "chevron.backward",
                          isOn: Binding(get: { prefs.backFromAnywhere }, set: { prefs.swipeBackAnywhere = $0 }),
                          disabled: prefs.swipeToReply && prefs.replyDirection == .right)
            }
            .animation(.snappy(duration: 0.25), value: prefs.swipeToReply)
            .animation(.snappy(duration: 0.25), value: prefs.doubleTapToReact)
            SectionFooter(prefs.swipeToReply && prefs.replyDirection == .right
                          ? "Swiping right replies, so you go back by swiping from the screen’s left edge."
                          : "Swipe right anywhere in a chat to go back to your chats.")

            SectionLabel("Feedback")
            SettingsGroup {
                ToggleRow(title: "Haptics", subtitle: "A tap you can feel when you send, reply or react", icon: "iphone.radiowaves.left.and.right", isOn: $prefs.haptics)
            }
        }
        // On the page, not the row: a sheet on a row in a group makes a row of its own.
        .sheet(isPresented: $choosing) { EmojiPicker { prefs.quickReaction = $0 }.themedSheet() }
    }

    private var reactionPicker: some View {
        let custom = Prefs.reactions.contains(prefs.quickReaction) ? nil : prefs.quickReaction
        return VStack(alignment: .leading, spacing: 10) {
            // Icon and title line up with the rows around it; the choices use the card's whole width.
            HStack(spacing: 12) {
                Image(systemName: "face.smiling").font(.system(size: 16, weight: .medium)).frame(width: 26).foregroundStyle(theme.muted)
                    .accessibilityHidden(true)
                Text("Quick reaction").font(.ui(size: 16))
            }
            HStack(spacing: 0) {
                ForEach(Prefs.reactions + (custom.map { [$0] } ?? []), id: \.self) { e in
                    let on = prefs.quickReaction == e
                    Button { prefs.quickReaction = e; Haptics.selection() } label: {
                        Text(e).font(.system(size: 26))
                            .frame(width: 46, height: 46)
                            .background(on ? theme.active : .clear, in: .circle)
                            .overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 2))
                            .contentShape(.circle)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(e)
                    .accessibilityAddTraits(on ? .isSelected : [])
                    .frame(maxWidth: .infinity)
                }
                Button { choosing = true } label: {
                    Image(systemName: "plus").font(.system(size: 18, weight: .semibold)).foregroundStyle(theme.muted)
                        .frame(width: 44, height: 44).background(theme.active, in: .circle)
                        .contentShape(.circle)
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Choose another emoji")
                .frame(maxWidth: .infinity)
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
        .rowTextInset(icon: true)
    }
}

/// Two messages acting out the gestures as they're set: one slides to reply, one gets the quick
/// reaction on a double tap.
private struct GesturePreview: View {
    @Environment(Prefs.self) private var prefs
    @Environment(\.theme) private var theme

    private enum Step: CaseIterable { case rest, swipe, release, tap, react, hold }

    var body: some View {
        PhaseAnimator(Step.allCases, trigger: "\(prefs.swipeToReply)\(prefs.replyDirection)\(prefs.doubleTapToReact)\(prefs.quickReaction)") { step in
            VStack(alignment: .leading, spacing: 10) {
                theirs("Did you see the new proof?", swipe: step)
                mine("Reading it now", react: step)
            }
            .padding(16)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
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
                .background(theme.raised, in: .rect(cornerRadius: 18, style: .continuous))
                .offset(x: dx)
                .background(alignment: prefs.replyDirection == .left ? .trailing : .leading) {
                    Image(systemName: "arrowshape.turn.up.left.fill").font(.system(size: 14, weight: .semibold))
                        .foregroundStyle(theme.muted)
                        .frame(width: 30, height: 30).background(theme.active, in: .circle)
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
                    Text(prefs.quickReaction).font(.ui(size: 13))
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
