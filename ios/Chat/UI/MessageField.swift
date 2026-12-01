import SwiftUI
import UIKit

/// Where a message is written: text with its custom emoji drawn in the line. What's bound is the
/// message as it's sent, with each of them as its :shortcode:. Grows to six lines, then scrolls.
struct MessageField: View {
    let placeholder: String
    @Binding var text: String
    @Binding var focused: Bool
    /// The custom emoji in the text: where each one's image is, by shortcode.
    let emotes: [String: String]
    let proxy: Proxy
    @Environment(\.theme) private var theme

    var body: some View {
        EmoteTextView(text: $text, focused: $focused, emotes: emotes, proxy: proxy, placeholder: placeholder,
                      size: TextScale.scaled(16.5), color: UIColor(theme.fg), tint: UIColor(theme.accent))
            .background(alignment: .topLeading) {
                if text.isEmpty {
                    Text(placeholder).font(.ui(size: 16.5)).foregroundStyle(theme.subtle.opacity(0.6)).lineLimit(1)
                        .allowsHitTesting(false).accessibilityHidden(true)
                }
            }
    }

    /// Puts something in where the cursor is, over anything selected. The cursor stays where it was
    /// while the picker has the screen.
    final class Proxy {
        fileprivate weak var view: EmoteUITextView?
        func insert(_ text: String, emote: String? = nil) { view?.put(text, emote: emote) }
    }
}

private nonisolated final class EmoteAttachment: NSTextAttachment, @unchecked Sendable {
    var code = ""
    var url = ""

    static func make(_ code: String, _ url: String, font: UIFont) -> EmoteAttachment {
        let a = EmoteAttachment(data: nil, ofType: nil)
        a.code = code
        a.url = url
        let height = font.lineHeight * 1.1
        a.bounds = CGRect(x: 0, y: (font.capHeight - height) / 2, width: height, height: height)
        // Clear until it's loaded: with no image at all, it'd be drawn as a document.
        a.image = Media.shared.cached(Media.key(mxc: url, json: nil, size: 48)).map(a.fit) ?? UIImage()
        a.accessibilityLabel = ":\(code):"
        return a
    }

    /// Whole, at the line's height, whatever its shape.
    func fit(_ image: UIImage) -> UIImage {
        let w = min(bounds.height * 3, image.size.width / max(image.size.height, 1) * bounds.height)
        bounds.size.width = w
        return image
    }
}

private final class EmoteUITextView: UITextView {
    var emotes: [String: String] = [:]
    var changed: (String) -> Void = { _ in }
    var base: [NSAttributedString.Key: Any] = [:]
    private static let code = /:[^\s:]+:/

    /// The text as it's sent.
    var plain: String { plain(NSRange(location: 0, length: textStorage.length)) }

    func plain(_ range: NSRange) -> String {
        var out = ""
        let whole = textStorage.string as NSString
        textStorage.enumerateAttribute(.attachment, in: range) { a, r, _ in
            out += (a as? EmoteAttachment).map { ":\($0.code):" } ?? whole.substring(with: r)
        }
        return out
    }

    func show(_ text: String) {
        attributedText = NSAttributedString(string: text, attributes: base)
        typingAttributes = base
        decorate()
        selectedRange = NSRange(location: textStorage.length, length: 0)
    }

    /// Draws the emoji whose names are written out. Not in code, where a name stays a name, nor in
    /// what a keyboard is still composing.
    func decorate() {
        guard markedTextRange == nil, !emotes.isEmpty else { return }
        let string = textStorage.string
        for m in string.matches(of: Self.code).reversed() {
            let name = String(m.output.dropFirst().dropLast())
            guard let url = emotes[name], !Self.inCode(string, m.range.lowerBound) else { continue }
            let r = NSRange(m.range, in: string)
            let caret = selectedRange
            textStorage.replaceCharacters(in: r, with: emote(name, url))
            if caret.location >= NSMaxRange(r) { selectedRange = NSRange(location: caret.location - r.length + 1, length: caret.length) }
            else if caret.location > r.location { selectedRange = NSRange(location: r.location + 1, length: 0) }
        }
        typingAttributes = base
    }

    private static func inCode(_ s: String, _ i: String.Index) -> Bool { s[..<i].count { $0 == "`" } % 2 == 1 }

    private func emote(_ code: String, _ url: String) -> NSAttributedString {
        let a = EmoteAttachment.make(code, url, font: base[.font] as? UIFont ?? .systemFont(ofSize: 16.5))
        if Media.shared.cached(Media.key(mxc: url, json: nil, size: 48)) == nil {
            Task { [weak self] in
                guard let image = await Media.shared.image(mxc: url, size: 48) else { return }
                a.image = a.fit(image)
                self?.redraw(a)
            }
        }
        let out = NSMutableAttributedString(attachment: a)
        out.addAttributes(base, range: NSRange(location: 0, length: out.length))
        return out
    }

    private func redraw(_ a: EmoteAttachment) {
        textStorage.enumerateAttribute(.attachment, in: NSRange(location: 0, length: textStorage.length)) { v, r, _ in
            if v as? EmoteAttachment === a { textStorage.edited(.editedAttributes, range: r, changeInLength: 0) }
        }
    }

    func put(_ text: String, emote url: String?) {
        unmarkText()
        let r = selectedRange
        let code = String(text.dropFirst().dropLast())
        let before = textStorage.string
        let at = Range(NSRange(location: r.location, length: 0), in: before)?.lowerBound ?? before.endIndex
        let piece = url.flatMap { Self.inCode(before, at) ? nil : emote(code, $0) } ?? NSAttributedString(string: text, attributes: base)
        if let url { emotes[code] = url }
        textStorage.replaceCharacters(in: r, with: piece)
        selectedRange = NSRange(location: r.location + piece.length, length: 0)
        typingAttributes = base
        changed(plain)
    }

    // Copied, an emoji is its name, which pastes back as the emoji.
    override func copy(_ sender: Any?) { UIPasteboard.general.string = plain(selectedRange) }
    override func cut(_ sender: Any?) {
        copy(sender)
        textStorage.replaceCharacters(in: selectedRange, with: "")
        selectedRange = NSRange(location: selectedRange.location, length: 0)
        changed(plain)
    }
}

private struct EmoteTextView: UIViewRepresentable {
    @Binding var text: String
    @Binding var focused: Bool
    let emotes: [String: String]
    let proxy: MessageField.Proxy
    let placeholder: String
    let size: CGFloat
    let color: UIColor
    let tint: UIColor

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeUIView(context: Context) -> EmoteUITextView {
        let v = EmoteUITextView()
        v.backgroundColor = .clear
        v.textContainerInset = .zero
        v.textContainer.lineFragmentPadding = 0
        v.showsVerticalScrollIndicator = false
        v.isScrollEnabled = false
        v.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        v.delegate = context.coordinator
        let c = context.coordinator
        v.changed = { c.parent.text = $0 }
        proxy.view = v
        return v
    }

    func updateUIView(_ v: EmoteUITextView, context: Context) {
        context.coordinator.parent = self
        proxy.view = v
        let font = UIFont.systemFont(ofSize: size)
        let restyled = (v.base[.font] as? UIFont) != font || (v.base[.foregroundColor] as? UIColor) != color
        if restyled {
            v.base = [.font: font, .foregroundColor: color]
            v.font = font
            v.textColor = color
        }
        v.tintColor = tint
        v.accessibilityLabel = placeholder
        let learned = v.emotes != emotes
        v.emotes = emotes
        if v.plain != text || (restyled && v.markedTextRange == nil) { v.show(text) } else if learned { v.decorate() }
        // After this update: taking the keyboard changes the state this is drawn from.
        if focused != v.isFirstResponder, context.coordinator.asked != focused {
            context.coordinator.asked = focused
            let on = focused, c = context.coordinator
            Task { @MainActor in
                _ = on ? v.becomeFirstResponder() : v.resignFirstResponder()
                c.asked = nil
                // Refused (something else has the screen): what's bound says so.
                if v.isFirstResponder != on { c.parent.focused = v.isFirstResponder }
            }
        }
    }

    func sizeThatFits(_ proposal: ProposedViewSize, uiView v: EmoteUITextView, context: Context) -> CGSize? {
        guard let width = proposal.width, width > 0, width.isFinite else { return nil }
        let wanted = v.sizeThatFits(CGSize(width: width, height: .greatestFiniteMagnitude)).height
        let line = UIFont.systemFont(ofSize: size).lineHeight
        let height = min(max(wanted, line), line * 6)
        let scrolls = wanted > height + 1
        if v.isScrollEnabled != scrolls { v.isScrollEnabled = scrolls }
        return CGSize(width: width, height: height)
    }

    final class Coordinator: NSObject, UITextViewDelegate {
        var parent: EmoteTextView
        var asked: Bool?
        init(_ parent: EmoteTextView) { self.parent = parent }

        func textViewDidChange(_ v: UITextView) {
            guard let v = v as? EmoteUITextView else { return }
            v.typingAttributes = v.base
            parent.text = v.plain
            v.decorate()
        }
        func textViewDidBeginEditing(_ v: UITextView) { if !parent.focused { parent.focused = true } }
        func textViewDidEndEditing(_ v: UITextView) { if parent.focused { parent.focused = false } }
    }
}
