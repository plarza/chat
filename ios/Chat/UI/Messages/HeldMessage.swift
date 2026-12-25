import AzaList
import SwiftUI
import UIKit

/// A held finger, which goes on being followed: slide to a reaction or an action and let go there.
/// It begins only on a finger that stayed put, so it never takes a scroll, and once it has begun
/// the list doesn't scroll under it.
final class HoldRecognizer: UILongPressGestureRecognizer, UIGestureRecognizerDelegate {
    /// Whether something was there to hold.
    var began: ((HoldRecognizer) -> Bool)?
    var moved: ((CGPoint) -> Void)?
    var ended: ((CGPoint?) -> Void)?
    var anywhere = false

    init() {
        super.init(target: nil, action: nil)
        minimumPressDuration = 0.32
        allowableMovement = 8
        delegate = self
        addTarget(self, action: #selector(changed))
    }

    /// Text being selected keeps its own long press.
    func gestureRecognizerShouldBegin(_ g: UIGestureRecognizer) -> Bool {
        guard let scroll = view as? UIScrollView, !scroll.isDragging, !scroll.isDecelerating, let v = scroll.hitTest(location(in: scroll), with: nil) else { return false }
        return !v.isFirstResponder && !(v is any UITextInput)
    }

    @objc private func changed() {
        let at = location(in: nil)
        switch state {
        case .began:
            guard began?(self) == true else { state = .cancelled; return }
            // The touch is this one's from here on: what the list had begun with it ends.
            if let pan = (view as? UIScrollView)?.panGestureRecognizer { pan.isEnabled = false; pan.isEnabled = true }
        case .changed: moved?(at)
        case .ended: ended?(at); moved = nil; ended = nil
        case .cancelled, .failed: ended?(nil); moved = nil; ended = nil
        default: break
        }
    }
}

/// A message being held: how it's drawn and where on the screen.
struct Held: Identifiable {
    let line: MessageLine
    let layout: RowLayout
    /// The bubble, in its row.
    let lift: CGRect
    let corners: RowLayout.Corners
    let frame: CGRect
    let press: HoldRecognizer
    var id: String { line.id }
}

enum HeldAction: String, Hashable, CaseIterable {
    case reply, thread, copy, forward, edit, select, copyPhoto, save, pin, unpin, link, retry, delete

    var title: String {
        switch self {
        case .reply: "Reply"
        case .thread: "Thread"
        case .copy: "Copy"
        case .forward: "Forward"
        case .edit: "Edit"
        case .select: "Select text"
        case .copyPhoto: "Copy photo"
        case .save: "Save to Photos"
        case .pin: "Pin"
        case .unpin: "Unpin"
        case .link: "Copy link"
        case .retry: "Try again"
        case .delete: "Delete"
        }
    }

    var icon: String {
        switch self {
        case .reply: "reply"
        case .thread: "messages-square"
        case .copy: "copy"
        case .forward: "arrowshape.turn.up.right"
        case .edit: "pencil"
        case .select: "text.cursor"
        case .copyPhoto: "image"
        case .save: "download"
        case .pin: "pin"
        case .unpin: "pin-off"
        case .link: "link"
        case .retry: "rotate-cw"
        case .delete: "trash"
        }
    }
}

/// The message stays where it is and the rest blurs: your reactions above it, what to do below.
/// Slide without lifting to choose, or let go and tap.
struct HeldMessage: View {
    enum Choice: Hashable { case none, react(String), more, action(HeldAction) }

    let held: Held
    let quick: [String]
    let actions: [HeldAction]
    let look: MessageLook
    let done: (Choice) -> Void

    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var shown = false
    @State private var over: Choice?
    @State private var places: [Choice: CGRect] = [:]
    /// The finger has moved since: letting go chooses. Until then it only opens this.
    @State private var sliding = false
    @State private var from: CGPoint?
    @State private var leaving = false
    @State private var sizes = Sizes()

    private struct Sizes: Equatable { var faces: CGSize = .zero, menu: CGSize = .zero }

    private var large: [HeldAction] { Array(actions.prefix { [.reply, .thread, .copy].contains($0) }) }
    /// The reactions' and the menu's, one over the other.
    private var width: CGFloat { canReact ? max(256, CGFloat(quick.count + 1) * 50 + 12) : 256 }
    private var rest: [HeldAction] { Array(actions.dropFirst(large.count)) }
    private var canReact: Bool { held.line.event?.eventId != nil && held.line.event?.content != .redacted }
    private var mine: Bool { held.line.event?.isOwn == true && !look.rows }

    var body: some View {
        GeometryReader { g in
            let safe = g.safeAreaInsets, screen = CGSize(width: g.size.width + safe.leading + safe.trailing, height: g.size.height + safe.top + safe.bottom)
            let place = place(in: screen, safe: safe)
            ZStack(alignment: .topLeading) {
                Rectangle().fill(.ultraThinMaterial).overlay(theme.main.opacity(0.35)).opacity(shown ? 1 : 0)
                    .onTapGesture { leave(.none) }
                    .accessibilityLabel("Close").accessibilityAddTraits(.isButton)
                bubble(height: place.bubble.height)
                    .scaleEffect(over == nil && shown && !reduceMotion ? 1.02 : 1, anchor: mine ? .trailing : .leading)
                    .offset(x: shown ? place.bubble.minX : held.frame.minX, y: shown ? place.bubble.minY : held.frame.minY)
                if canReact {
                    faces.onGeometryChange(for: CGSize.self) { $0.size } action: { sizes.faces = $0 }
                        .modifier(Unfold(shown: shown, still: reduceMotion, from: mine ? .bottomTrailing : .bottomLeading))
                        .offset(x: place.faces.x, y: place.faces.y)
                }
                ScrollView { menu.onGeometryChange(for: CGSize.self) { $0.size } action: { sizes.menu = $0 } }
                    .scrollBounceBehavior(.basedOnSize).scrollIndicators(.hidden)
                    .frame(width: width, height: place.height)
                    .modifier(Raised(shape: RoundedRectangle(cornerRadius: 24, style: .continuous)))
                    .modifier(Unfold(shown: shown, still: reduceMotion, from: mine ? .topTrailing : .topLeading))
                    .offset(x: place.menu.x, y: place.menu.y)
            }
            .ignoresSafeArea()
        }
        .onAppear {
            withAnimation(reduceMotion ? .easeOut(duration: 0.15) : .spring(duration: 0.3, bounce: 0.18)) { shown = true }
            held.press.moved = follow
            held.press.ended = { point in
                guard let point else { return }
                follow(point)
                if sliding, let over { leave(over) }
                over = nil
            }
        }
        .onDisappear { held.press.moved = nil; held.press.ended = nil }
        .accessibilityAction(.escape) { leave(.none) }
    }

    /// Where the keyboard begins, or the screen's end while it's away.
    private var keyboard: CGFloat {
        let app = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows).first { $0.windowLevel == .normal && !$0.isHidden }
        guard let app, app.keyboardLayoutGuide.layoutFrame.height > app.safeAreaInsets.bottom + 1 else { return .greatestFiniteMagnitude }
        return app.keyboardLayoutGuide.layoutFrame.minY
    }

    /// Where each part goes: the bubble as near its place as the rest leaves room for.
    private func place(in screen: CGSize, safe: EdgeInsets) -> (bubble: CGRect, faces: CGPoint, menu: CGPoint, height: CGFloat) {
        // iOS keeps the keyboard over everything, so all of it goes above.
        let gap: CGFloat = 10, top = safe.top + 8, bottom = min(screen.height - max(safe.bottom, 12), keyboard - 8)
        let above = canReact ? sizes.faces.height + gap : 0, menu = min(sizes.menu.height, bottom - top - above - gap - min(held.frame.height, 60)), below = menu + gap
        let height = min(held.frame.height, max(60, bottom - top - above - below))
        let y = min(max(held.frame.minY, top + above), bottom - below - height)
        // The three share an edge: yours the right one, theirs the left. A photo too near the other side
        // for the menu to fit moves over with it.
        let edge = mine ? max(held.frame.maxX, 12 + width) : min(held.frame.minX, screen.width - 12 - width)
        let x = mine ? edge - width : edge
        return (CGRect(x: mine ? edge - held.frame.width : edge, y: y, width: held.frame.width, height: height), CGPoint(x: x, y: y - above), CGPoint(x: x, y: y + height + gap), max(menu, 0))
    }

    private func bubble(height: CGFloat) -> some View {
        Canvas { context, size in
            context.withCGContext { c in
                c.translateBy(x: -held.lift.minX, y: -held.lift.minY)
                bare.render(in: c, clip: held.lift)
            }
        }
        .overlay(alignment: .topLeading) {
            // Pictures lie over a drawn row: here too, those that are in memory.
            ForEach(Array(pictures.enumerated()), id: \.offset) { _, p in
                LayerImage(contents: p.contents).frame(width: p.rect.width, height: p.rect.height).clipShape(.rect(cornerRadius: p.radius)).offset(x: p.rect.minX, y: p.rect.minY)
            }
        }
        .frame(width: held.frame.width, height: held.frame.height)
        .frame(height: height, alignment: .top)
        .clipShape(shape)
        // A grey bubble on a grey blur needs an edge. A sticker or a large emoji has none.
        .overlay { if edged { shape.strokeBorder(theme.dark ? theme.line : theme.lineStrong, lineWidth: 1).opacity(shown ? 1 : 0) } }
        .shadow(color: .black.opacity(edged && shown ? (theme.dark ? 0.4 : 0.12) : 0), radius: 16, y: 6)
        .accessibilityHidden(true)
    }

    private var shape: UnevenRoundedRectangle {
        UnevenRoundedRectangle(topLeadingRadius: held.corners.topLeft, bottomLeadingRadius: held.corners.bottomLeft, bottomTrailingRadius: held.corners.bottomRight, topTrailingRadius: held.corners.topRight)
    }
    private var edged: Bool { !look.rows && held.line.event.map { !MessageLayout.bare($0) } ?? false }

    /// The bubble without what hangs on its edge: half a reaction would be left on it.
    private var bare: RowLayout {
        var l = held.layout
        l.parts.removeAll { part in
            switch part {
            case .box(let r, _, _, _, _): r.maxY > held.lift.maxY + 1
            case .text(let t, let at, _): at.y + t.size.height > held.lift.maxY + 1
            case .icon(_, let r, _): r.maxY > held.lift.maxY + 1
            default: false
            }
        }
        return l
    }

    private var pictures: [(contents: Any, rect: CGRect, radius: CGFloat)] {
        let scale = UIScreen.main.scale
        return held.layout.parts.compactMap { part in
            guard case .image(let id, let r, let radius, _) = part, held.lift.contains(CGPoint(x: r.midX, y: r.midY)), r.maxY <= held.lift.maxY + 1, let c = Pictures.cached(id, CGSize(width: r.width * scale, height: r.height * scale)) else { return nil }
            return (c, r.offsetBy(dx: -held.lift.minX, dy: -held.lift.minY), radius)
        }
    }

    private func leave(_ choice: Choice) {
        guard !leaving else { return }
        leaving = true
        withAnimation(.easeOut(duration: 0.16)) { shown = false } completion: {
            var quiet = Transaction(); quiet.disablesAnimations = true
            withTransaction(quiet) { done(choice) }
        }
    }

    private func follow(_ point: CGPoint) {
        guard shown, !leaving else { return }
        if from == nil { from = point }
        if !sliding, let from, hypot(point.x - from.x, point.y - from.y) > 12 { sliding = true }
        guard sliding else { return }
        let now = places.first { $0.value.insetBy(dx: -2, dy: -2).contains(point) }?.key
        if now != over {
            withAnimation(.snappy(duration: 0.14)) { over = now }
            if now != nil { Haptics.selection() }
        }
    }

    private func placed(_ choice: Choice, _ view: some View) -> some View {
        view.onGeometryChange(for: CGRect.self) { $0.frame(in: .global) } action: { places[choice] = $0 }
    }

    // MARK: Parts

    private var faces: some View {
        HStack(spacing: 0) {
            ForEach(quick, id: \.self) { key in
                let on = held.line.event?.reactions.contains { $0.key == key && $0.mine } == true, choice = Choice.react(key)
                placed(choice, Button { leave(choice) } label: {
                    Group {
                        if key.hasPrefix("mxc://") { RemoteImage(mxc: key, size: 32, fit: true) { Color.clear }.frame(width: 30, height: 30) } else { Text(key).font(.system(size: 29)) }
                    }
                    .frame(width: 50, height: 50)
                    .background(on ? theme.accent.opacity(0.2) : .clear, in: .circle)
                    .scaleEffect(over == choice ? 1.35 : 1, anchor: .bottom)
                    .contentShape(.rect)
                })
                .accessibilityLabel(on ? "Remove \(key)" : "React \(key)")
            }
            placed(.more, Button { leave(.more) } label: {
                Image(icon: "smile-plus").font(.system(size: 18, weight: .medium)).foregroundStyle(over == .more ? theme.accentFg : theme.muted).environment(\.colorScheme, .light)
                    .frame(width: 40, height: 40).background(over == .more ? theme.accent : theme.fg.opacity(0.08), in: .circle).frame(width: 50, height: 50).contentShape(.rect)
            })
            .accessibilityLabel("More reactions")
        }
        .buttonStyle(.plain)
        .padding(.horizontal, 6)
        .frame(width: width)
        // Solid: what's behind must not read through what's on it.
        .modifier(Raised(shape: Capsule()))
        .fixedSize()
    }

    private var menu: some View {
        VStack(spacing: 0) {
            if !large.isEmpty {
                HStack(spacing: 0) {
                    ForEach(large, id: \.self) { a in
                        placed(.action(a), Button { leave(.action(a)) } label: {
                            VStack(spacing: 5) {
                                Image(icon: a.icon).font(.system(size: min(TextScale.scaled(19), 26))).frame(height: 26)
                                Text(a.title).font(.ui(size: 12.5, weight: .medium)).lineLimit(1).minimumScaleFactor(0.8)
                            }
                            .frame(maxWidth: .infinity).frame(height: 62)
                            .background(over == .action(a) ? theme.fg.opacity(0.1) : .clear, in: .rect(cornerRadius: 18, style: .continuous))
                            .contentShape(.rect)
                        })
                    }
                }
                .padding(.horizontal, 6)
                if !rest.isEmpty { theme.line.frame(height: 1).padding(.horizontal, 14).padding(.vertical, 4) }
            }
            ForEach(rest, id: \.self) { a in
                placed(.action(a), Button { leave(.action(a)) } label: {
                    HStack(spacing: 12) {
                        Image(icon: a.icon).font(.system(size: min(TextScale.scaled(a == .edit ? 19 : 17), 26))).frame(width: 28)
                        Text(a.title).font(.ui(size: 16.5))
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 14).frame(minHeight: 44)
                    .foregroundStyle(a == .delete ? theme.danger : theme.fg)
                    .background(over == .action(a) ? theme.fg.opacity(0.1) : .clear, in: .rect(cornerRadius: 18, style: .continuous))
                    .contentShape(.rect)
                })
                .padding(.horizontal, 6)
            }
        }
        .buttonStyle(.plain)
        .foregroundStyle(theme.fg)
        .padding(.vertical, 6)
        .frame(width: width)
    }
}

/// Grows out of the message's corner and goes back into it. It's there and gone within the first
/// part of the movement, as one piece, so it's never a small solid card lying on the words behind.
private struct Unfold: ViewModifier {
    let shown: Bool, still: Bool, from: UnitPoint
    func body(content: Content) -> some View {
        content.compositingGroup()
            .scaleEffect(shown || still ? 1 : 0.5, anchor: from)
            .animation(.easeOut(duration: 0.1)) { $0.opacity(shown ? 1 : 0) }
    }
}

/// A solid piece lying over the page: the theme's own colour, a hairline and a soft shadow.
private struct Raised<S: InsettableShape>: ViewModifier {
    let shape: S
    @Environment(\.theme) private var theme
    func body(content: Content) -> some View {
        content.background(theme.float, in: shape).overlay(shape.strokeBorder(theme.dark ? theme.line : theme.lineStrong, lineWidth: 1)).shadow(color: .black.opacity(theme.dark ? 0.5 : 0.14), radius: 24, y: 8)
    }
}

/// A message drawn outside the conversation, as it would be in it.
struct DrawnMessage: View {
    let line: MessageLine
    let look: MessageLook
    @State private var width: CGFloat = 0

    var body: some View {
        let layout = width > 0 ? MessageLayout.make(line, look, RowTraits(width: width, scale: UIScreen.main.scale)) : nil
        Canvas { context, size in context.withCGContext { layout?.render(in: $0, clip: CGRect(origin: .zero, size: size)) } }
            .overlay(alignment: .topLeading) {
                if let layout {
                    ForEach(Array(layout.parts.enumerated()), id: \.offset) { _, part in
                        if case .image(let id, let r, let radius, _) = part, let c = Pictures.cached(id, CGSize(width: r.width * UIScreen.main.scale, height: r.height * UIScreen.main.scale)) {
                            LayerImage(contents: c).frame(width: r.width, height: r.height).clipShape(.rect(cornerRadius: radius)).offset(x: r.minX, y: r.minY)
                        }
                    }
                }
            }
            .frame(height: layout?.height ?? 60)
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { width = $0 }
    }
}

/// What a layer shows, as a list's row has it: an image, or a surface already on the graphics chip.
struct LayerImage: UIViewRepresentable {
    let contents: Any
    func makeUIView(context: Context) -> UIView {
        let v = UIView(); v.isUserInteractionEnabled = false; v.layer.contentsGravity = .resizeAspectFill; v.layer.masksToBounds = true; v.layer.contents = contents
        return v
    }
    func updateUIView(_ v: UIView, context: Context) { v.layer.contents = contents }
}

nonisolated extension TContent {
    var isPicture: Bool {
        switch self { case .image, .video: true; default: false }
    }

    /// What can be said again elsewhere. (A poll's votes and a call stay where they are.)
    var canForward: Bool {
        switch self {
        case .text, .image, .video, .file, .audio, .sticker, .location: true
        default: false
        }
    }
}
