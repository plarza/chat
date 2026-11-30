import MatrixRustSDK
import SwiftUI

/// A settings page: soft rounded groups on the theme's surface, under an inline title.
struct SettingsPage<Content: View, Pinned: View>: View {
    let title: String
    /// Stays at the top while the page scrolls under it (Appearance's preview).
    var pinned: Pinned
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme

    init(title: String, @ViewBuilder pinned: () -> Pinned, @ViewBuilder content: () -> Content) {
        self.title = title
        self.pinned = pinned()
        self.content = content()
    }

    var body: some View {
        ScrollView {
            LazyVStack(alignment: .leading, spacing: 0, pinnedViews: Pinned.self == EmptyView.self ? [] : [.sectionHeaders]) {
                Section {
                    VStack(alignment: .leading, spacing: 0) { content }
                        .padding(.horizontal, 16)
                } header: {
                    if Pinned.self != EmptyView.self {
                        pinned
                            .padding(.horizontal, 16).padding(.top, 4).padding(.bottom, 12)
                            .background(theme.main)
                            // Choices pass under it softly rather than being cut off at its edge.
                            .overlay(alignment: .bottom) {
                                LinearGradient(colors: [theme.main, theme.main.opacity(0)], startPoint: .top, endPoint: .bottom)
                                    .frame(height: 14).offset(y: 14).allowsHitTesting(false)
                            }
                    }
                }
            }
            .padding(.top, 4)
            .padding(.bottom, 40)
        }
        .scrollDismissesKeyboard(.interactively)
        .background(theme.main)
        // Named for VoiceOver and the back menu, but not shown: each page opens on what it's about.
        .navigationTitle(title)
        .navigationBarTitleDisplayMode(.inline)
        .toolbar { ToolbarItem(placement: .principal) { Color.clear.frame(width: 1, height: 1) } }
        .toolbarBackground(theme.main, for: .navigationBar)
    }
}

extension SettingsPage where Pinned == EmptyView {
    init(title: String, @ViewBuilder content: () -> Content) {
        self.init(title: title, pinned: { EmptyView() }, content: content)
    }
}

/// A heading over a group. `inset` lines it up with the text inside a group's rounded surface;
/// without, with the edge of content that has none (a grid of tiles).
struct SectionLabel: View {
    let text: String
    var inset = true
    init(_ text: String, inset: Bool = true) { self.text = text; self.inset = inset }
    @Environment(\.theme) private var theme
    var body: some View {
        Text(text).font(.ui(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
            .padding(.horizontal, inset ? 16 : 2).padding(.top, 26).padding(.bottom, 10)
    }
}

/// A line of explanation under a group.
struct SectionFooter: View {
    let text: String
    init(_ text: String) { self.text = text }
    @Environment(\.theme) private var theme
    var body: some View {
        Text(text).font(.ui(size: 13)).foregroundStyle(theme.subtle)
            .fixedSize(horizontal: false, vertical: true)
            .padding(.horizontal, 16).padding(.top, 8)
    }
}

extension ContainerValues {
    /// Where a row's text starts, so the hairline above it starts there too (past its icon).
    @Entry var rowTextInset: CGFloat = 16
}

extension View {
    /// Lines the hairline above this row up with its text: past an icon when there is one.
    func rowTextInset(icon: Bool) -> some View { containerValue(\.rowTextInset, icon ? 54 : 16) }
}

/// A group of rows on one soft surface, with hairlines between that start where the text does.
struct SettingsGroup<Content: View>: View {
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme
    var body: some View {
        VStack(spacing: 0) {
            Group(subviews: content) { subviews in
                ForEach(Array(subviews.enumerated()), id: \.offset) { i, v in
                    if i > 0 { theme.line.frame(height: 0.5).padding(.leading, v.containerValues.rowTextInset) }
                    v
                }
            }
        }
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
    }
}

struct SettingsRow<Trailing: View>: View {
    let title: String
    var subtitle: String?
    var icon: String?
    /// The icon's colour, when it should match the title's (a destructive row's red).
    var iconTint: Color?
    @ViewBuilder var trailing: Trailing
    @Environment(\.theme) private var theme

    init(_ title: String, subtitle: String? = nil, icon: String? = nil, iconTint: Color? = nil, @ViewBuilder trailing: () -> Trailing) {
        self.title = title
        self.subtitle = subtitle
        self.icon = icon
        self.iconTint = iconTint
        self.trailing = trailing()
    }

    var body: some View {
        HStack(spacing: 12) {
            if let icon {
                Image(systemName: icon).font(.system(size: 16, weight: .medium)).frame(width: 26).foregroundStyle(iconTint ?? theme.muted)
            }
            // The name keeps its line; a long value beside it truncates instead.
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.ui(size: 16)).lineLimit(1).minimumScaleFactor(0.85)
                if let subtitle { Text(subtitle).font(.ui(size: 13)).foregroundStyle(theme.subtle).fixedSize(horizontal: false, vertical: true) }
            }
            .layoutPriority(1)
            Spacer(minLength: 8)
            trailing.font(.ui(size: 15))
        }
        .padding(.horizontal, 16)
        .padding(.vertical, subtitle == nil ? 0 : 10)
        .frame(minHeight: 52)
        .contentShape(.rect)
        .rowTextInset(icon: icon != nil)
    }
}

extension SettingsRow where Trailing == EmptyView {
    init(_ title: String, subtitle: String? = nil, icon: String? = nil) {
        self.init(title, subtitle: subtitle, icon: icon) { EmptyView() }
    }
}

/// A row that opens a page, with what's set there on the right.
struct NavRow<Value: Hashable>: View {
    let title: String
    var icon: String?
    var detail: String?
    var detailColor: Color?
    let value: Value
    @Environment(\.theme) private var theme

    var body: some View {
        NavigationLink(value: value) {
            SettingsRow(title, icon: icon) {
                HStack(spacing: 8) {
                    if let detail { Text(detail).foregroundStyle(detailColor ?? theme.subtle).lineLimit(1) }
                    Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold)).foregroundStyle(theme.subtle)
                }
            }
        }
        .buttonStyle(PressRowStyle())
        .rowTextInset(icon: icon != nil)
    }
}

/// A switch, the whole row tappable.
struct ToggleRow: View {
    let title: String
    var subtitle: String?
    var icon: String?
    @Binding var isOn: Bool
    var disabled = false
    @Environment(\.theme) private var theme

    var body: some View {
        Button { isOn.toggle(); Haptics.selection() } label: {
            SettingsRow(title, subtitle: subtitle, icon: icon) {
                Toggle("", isOn: $isOn).labelsHidden().allowsHitTesting(false).tint(theme.accent)
            }
        }
        .buttonStyle(PressRowStyle())
        .disabled(disabled)
        .opacity(disabled ? 0.45 : 1)
        .accessibilityRepresentation { Toggle(title, isOn: $isOn) }
        .rowTextInset(icon: icon != nil)
    }
}

/// A row that does something: tinted for sign-out and the like.
struct ActionRow: View {
    let title: String
    var icon: String?
    var danger = false
    var busy = false
    let action: () -> Void
    @Environment(\.theme) private var theme

    var body: some View {
        Button(action: action) {
            SettingsRow(title, icon: icon, iconTint: danger ? theme.danger : nil) { if busy { ProgressView() } }
                .foregroundStyle(danger ? theme.danger : theme.fg)
        }
        .buttonStyle(PressRowStyle())
        .disabled(busy)
        .rowTextInset(icon: icon != nil)
    }
}

/// Rows dim a little while pressed, as grouped lists do.
struct PressRowStyle: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(configuration.isPressed ? theme.active : .clear)
            .contentShape(.rect)
    }
}

/// A few choices in one pill, the chosen one solid.
struct Segmented<T: Hashable>: View {
    let options: [(T, String)]
    @Binding var selection: T
    @Environment(\.theme) private var theme
    @Namespace private var pill

    var body: some View {
        HStack(spacing: 2) {
            ForEach(options, id: \.0) { value, label in
                Button {
                    guard selection != value else { return }
                    withAnimation(.spring(duration: 0.32, bounce: 0.18)) { selection = value }
                    Haptics.selection()
                } label: {
                    Text(label).font(.ui(size: 14, weight: .medium))
                        .lineLimit(1).fixedSize()
                        .padding(.horizontal, 11).frame(minWidth: 44, minHeight: 34)
                        // One pill that slides to the choice, rather than one fading out as another fades in.
                        .background {
                            if selection == value { Capsule().fill(theme.fg).matchedGeometryEffect(id: "pill", in: pill) }
                        }
                        .foregroundStyle(selection == value ? theme.main : theme.muted)
                        .contentShape(.capsule)
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(selection == value ? .isSelected : [])
            }
        }
        .padding(2)
        .background(theme.active, in: .capsule)
        // Never squeezed: the row's title gives way first.
        .fixedSize()
    }
}

/// A text field on the sunken surface.
struct FieldBox: View {
    let placeholder: String
    @Binding var text: String
    var secure = false
    var mono = false
    @Environment(\.theme) private var theme

    var body: some View {
        Group {
            if secure { SecureField(placeholder, text: $text) } else { TextField(placeholder, text: $text) }
        }
        .font(.ui(size: 16, design: mono ? .monospaced : .default))
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
        .padding(.horizontal, 16)
        .frame(minHeight: 52)
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
    }
}

// MARK: Toasts

/// A short message at the top of the screen: something done, or something that went wrong.
@Observable
final class Toasts {
    static let shared = Toasts()
    struct Item: Equatable { let id = UUID(); let text: String; let danger: Bool }
    private(set) var current: Item?
    @ObservationIgnored private var hide: Task<Void, Never>?

    func show(_ text: String, danger: Bool = false) {
        current = Item(text: text, danger: danger)
        if danger { Haptics.error() }
        AccessibilityNotification.Announcement(text).post()
        hide?.cancel()
        hide = Task { [weak self] in
            try? await Task.sleep(for: .seconds(danger ? 3.5 : 2))
            guard !Task.isCancelled else { return }
            self?.current = nil
        }
    }
    func error(_ error: Error) { show(Self.describe(error), danger: true) }

    /// What went wrong, said plainly: the server's reason, not the SDK's dump of it.
    static func describe(_ error: Error) -> String {
        if let e = error as? ClientError {
            switch e {
            case .MatrixApi(let kind, _, let msg, _):
                switch kind {
                case .forbidden: return "You don’t have permission to do that here"
                case .limitExceeded: return "Too many requests. Try again in a moment"
                case .notFound: return "That isn’t there any more"
                case .tooLarge: return "That’s too big for your server"
                default: return plain(msg)
                }
            case .Generic(let msg, _): return plain(msg)
            case .ContentScanner: return "Your server blocked that file"
            }
        }
        if (error as NSError).domain == NSURLErrorDomain { return "Couldn’t reach your server. Check your connection" }
        return plain(error.localizedDescription)
    }

    /// One short sentence: the first line, without a trailing full stop.
    private static func plain(_ text: String) -> String {
        let line = text.split(whereSeparator: \.isNewline).first.map(String.init) ?? text
        let short = line.count > 120 ? String(line.prefix(117)) + "…" : line
        return short.hasSuffix(".") ? String(short.dropLast()) : short
    }
}

func toast(_ text: String, danger: Bool = false) { Toasts.shared.show(text, danger: danger) }

struct ToastHost: ViewModifier {
    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    func body(content: Content) -> some View {
        content.overlay(alignment: .top) {
            if let t = Toasts.shared.current {
                Text(t.text)
                    .font(.ui(size: 14, weight: .semibold))
                    .multilineTextAlignment(.center)
                    .lineLimit(3)
                    .padding(.horizontal, 18).padding(.vertical, 11)
                    .background(t.danger ? theme.danger : theme.fg, in: .capsule)
                    .foregroundStyle(t.danger ? .white : theme.main)
                    .shadow(color: .black.opacity(0.18), radius: 16, y: 6)
                    .padding(.horizontal, 24).padding(.top, 8)
                    // Drops in from under the status bar and settles; leaves the way it came.
                    .transition(reduceMotion ? .opacity : .offset(y: -44).combined(with: .scale(scale: 0.88, anchor: .top)).combined(with: .opacity))
                    .id(t.id)
                    .allowsHitTesting(false)
            }
        }
        .animation(reduceMotion ? .easeOut(duration: 0.2) : .spring(duration: 0.4, bounce: 0.3), value: Toasts.shared.current)
    }
}

extension View {
    func toasts() -> some View { modifier(ToastHost()) }
}
