import SwiftUI

// Every icon in the app is Lucide's, as on the web, by its name there. They're symbols, so a font
// sizes them; VoiceOver skips them, so a button that's only one says what it does. scripts/lucide.py makes one for each name used.

extension Image {
    init(icon: String) { self.init(decorative: "Lucide/\(icon)") }
}

extension Label where Title == Text, Icon == Image {
    /// No icon when the name is empty. The icon is always an image (an empty one for none): a
    /// menu built from labels with an optional icon lost every item's title for VoiceOver.
    init(_ title: String, icon: String) {
        self.init { Text(title) } icon: { icon.isEmpty ? Image(uiImage: UIImage()) : Image(icon: icon) }
    }
}

extension Button where Label == SwiftUI.Label<Text, Image> {
    init(_ title: String, icon: String, role: ButtonRole? = nil, action: @escaping () -> Void) {
        self.init(role: role, action: action) { SwiftUI.Label(title, icon: icon) }
    }
}

extension Menu where Label == SwiftUI.Label<Text, Image> {
    init(_ title: String, icon: String, @ViewBuilder content: () -> Content) {
        self.init(content: content) { SwiftUI.Label(title, icon: icon) }
    }
}
