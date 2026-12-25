import SwiftUI

// Icons are named as on the web (Lucide's names) and drawn as the system's SF Symbols, so the app
// looks like the rest of iOS. A name not in the table is taken as an SF Symbol's own. A font sizes
// them; VoiceOver skips them, so a button that's only one says what it does.

extension Image {
    init(icon: String) {
        self.init(systemName: sfSymbols[icon] ?? icon)
    }
}

let sfSymbols: [String: String] = [
    "app-window": "app.dashed",
    "arrow-down": "arrow.down",
    "arrow-down-to-line": "arrow.down.to.line",
    "arrow-left-right": "arrow.left.arrow.right",
    "arrow-up": "arrow.up",
    "arrow-up-right": "arrow.up.right",
    "audio-lines": "waveform",
    "badge-check": "checkmark.seal",
    "bell": "bell",
    "bell-off": "bell.slash",
    "camera": "camera",
    "car": "car",
    "chart-bar": "chart.bar",
    "check": "checkmark",
    "chevron-down": "chevron.down",
    "chevron-left": "chevron.left",
    "chevron-right": "chevron.right",
    "circle-alert": "exclamationmark.circle",
    "circle-minus": "minus.circle",
    "circle-plus": "plus.circle",
    "circle-x": "xmark.circle",
    "clock": "clock",
    "cloud": "icloud",
    "code": "chevron.left.forwardslash.chevron.right",
    "copy": "doc.on.doc",
    "crown": "crown",
    "download": "square.and.arrow.down",
    "ellipsis": "ellipsis",
    "eye": "eye",
    "file": "doc",
    "file-archive": "doc.zipper",
    "file-code": "curlybraces.square",
    "file-spreadsheet": "tablecells",
    "file-text": "doc.text",
    "film": "film",
    "flag": "flag",
    "folder": "folder",
    "folder-input": "folder",
    "folder-minus": "folder.badge.minus",
    "globe": "globe",
    "hand": "hand.raised",
    "hash": "number",
    "heart": "heart",
    "hourglass": "hourglass",
    "image": "photo",
    "image-plus": "photo.badge.plus",
    "images": "photo.on.rectangle",
    "info": "info.circle",
    "key": "key",
    "laptop": "laptopcomputer",
    "layers": "square.stack.3d.up",
    "layers-2": "square.stack",
    "layout": "square.grid.2x2",
    "leaf": "leaf",
    "lightbulb": "lightbulb",
    "list-plus": "text.badge.plus",
    "lock": "lock",
    "lock-open": "lock.open",
    "log-out": "rectangle.portrait.and.arrow.right",
    "mail": "envelope",
    "mail-open": "envelope.open",
    "mail-plus": "envelope.badge",
    "map-pin": "mappin.and.ellipse",
    "message-square-text": "text.bubble",
    "messages-square": "bubble.left.and.bubble.right",
    "monitor-smartphone": "laptopcomputer.and.iphone",
    "network": "network",
    "octagon-x": "xmark.octagon",
    "palette": "paintpalette",
    "pencil": "pencil",
    "phone": "phone",
    "pin": "pin",
    "pin-off": "pin.slash",
    "play-fill": "play.fill",
    "plus": "plus",
    "pointer": "hand.tap",
    "presentation": "play.rectangle",
    "refresh-cw": "arrow.clockwise",
    "reply": "arrowshape.turn.up.left",
    "rotate-ccw": "arrow.counterclockwise",
    "rotate-cw": "arrow.clockwise",
    "search": "magnifyingglass",
    "search-x": "magnifyingglass",
    "server": "server.rack",
    "share": "square.and.arrow.up",
    "shield": "shield",
    "shield-alert": "exclamationmark.shield",
    "shield-check": "checkmark.shield",
    "smartphone": "iphone",
    "smile": "face.smiling",
    "smile-plus": "face.smiling",
    "tablet": "ipad",
    "text-search": "text.magnifyingglass",
    "trash": "trash",
    "trophy": "trophy",
    "type": "textformat",
    "user": "person",
    "user-round-check": "person.crop.circle.badge.checkmark",
    "user-x": "person.crop.circle.badge.xmark",
    "message-circle": "bubble",
    "user-plus": "person.badge.plus",
    "ban": "nosign",
    "users": "person.2",
    "utensils": "fork.knife",
    "x": "xmark",
]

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
