import UIKit
import SwiftUI

/// A settings page: the system's grouped form, in the theme's colours and type, under an inline
/// title. Its groups are `SettingsGroup`s.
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
        Form { content }
            .formStyle(.grouped)
            .scrollContentBackground(.hidden)
            .background(theme.main)
            .font(.ui(size: 16))
            .foregroundStyle(theme.fg)
            .tint(theme.accent)
            .listSectionSpacing(20)
            // The first group on the system's toolbar line, where a page's back button sits.
            .contentMargins(.top, Spacing.sheetTop, for: .scrollContent)
            .scrollDismissesKeyboard(.interactively)
            .safeAreaBar(edge: .top, spacing: 0) {
                if Pinned.self != EmptyView.self {
                    // Where a page's first group would start, so a pinned preview sits as the others do.
                    pinned.padding(.horizontal, Spacing.margin).padding(.top, Spacing.sheetTop).padding(.bottom, 12)
                }
            }
            .navigationTitle(title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .principal) { Text(title).font(.ui(size: 17, weight: .semibold)).foregroundStyle(theme.fg).lineLimit(1) } }
    }
}

extension View {
    /// A sheet's first page: nothing to go back to, so nothing in its bar, and the page runs up under
    /// the bar to the sheet's top line. The bar stays rather than being hidden: from a hidden bar the
    /// system lays each pushed page's bar out 16pt too high until the push ends, so its back button
    /// slid in under the sheet's edge and then dropped. Empty, it would still take the taps meant
    /// for what's under it (your profile, the chat's card): it takes them only with a page pushed
    /// (`deeper`), when there's a back button in it.
    func sheetRoot(deeper: Bool) -> some View {
        ignoresSafeArea(.container, edges: .top)
            .overlay(alignment: .top) { if !deeper { SheetTop() } }
            .background(BarTouches(on: deeper))
    }
}

/// The page goes under the sheet's grabber without its words crossing it.
private struct SheetTop: View {
    @Environment(\.theme) private var theme
    var body: some View {
        LinearGradient(stops: [.init(color: theme.main, location: 0.5), .init(color: theme.main.opacity(0), location: 1)], startPoint: .top, endPoint: .bottom)
            .frame(height: 32).ignoresSafeArea().allowsHitTesting(false).accessibilityHidden(true)
    }
}

/// Whether the navigation bar of the stack this is in takes touches.
private struct BarTouches: UIViewControllerRepresentable {
    let on: Bool
    func makeUIViewController(context: Context) -> Controller { Controller() }
    func updateUIViewController(_ vc: Controller, context: Context) {
        vc.on = on
        vc.apply()
    }

    final class Controller: UIViewController {
        var on = false
        override func viewDidAppear(_ animated: Bool) {
            super.viewDidAppear(animated)
            apply()
        }
        func apply() {
            guard let nav = navigationController ?? parent?.navigationController else { return }
            // The stack turns its bar's touches off for a push or pop and back on after: set them
            // once it's done.
            if let t = nav.transitionCoordinator {
                t.animate(alongsideTransition: nil) { [weak self] _ in self?.apply() }
                return
            }
            nav.navigationBar.isUserInteractionEnabled = on
        }
    }
}

extension SettingsPage where Pinned == EmptyView {
    init(title: String, @ViewBuilder content: () -> Content) {
        self.init(title: title, pinned: { EmptyView() }, content: content)
    }
}

/// A group of rows on the theme's sunken surface: the form's own section, its heading over it and
/// a line of explanation under it.
struct SettingsGroup<Content: View>: View {
    var header: String?
    var footer: String?
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme

    init(_ header: String? = nil, footer: String? = nil, @ViewBuilder content: () -> Content) {
        self.header = header
        self.footer = footer
        self.content = content()
    }

    var body: some View {
        SettingsSection(header: header, footer: footer) {
            content
                .listRowBackground(theme.sunken)
                .listRowSeparatorTint(theme.line)
        }
    }
}

/// Something of the page's own in a group (a preview, a grid of choices) rather than a row: the
/// full width, on its own card or straight on the page.
struct SettingsCard<Content: View>: View {
    var header: String?
    var footer: String?
    /// On the sunken surface, as a row would be; off, straight on the page.
    var surface = true
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme

    init(_ header: String? = nil, footer: String? = nil, surface: Bool = true, @ViewBuilder content: () -> Content) {
        self.header = header
        self.footer = footer
        self.surface = surface
        self.content = content()
    }

    var body: some View {
        SettingsSection(header: header, footer: footer) {
            content
                .listRowInsets(EdgeInsets())
                .listRowBackground(surface ? theme.sunken : Color.clear)
        }
    }
}

/// The form's section, given a heading or a footer only when there is one: an empty one still
/// takes its height, and the groups without would sit lower than the ones with.
private struct SettingsSection<Content: View>: View {
    let header: String?
    let footer: String?
    @ViewBuilder var content: Content
    @Environment(\.theme) private var theme

    var body: some View {
        switch (header, footer) {
        case let (h?, f?): Section { content } header: { head(h) } footer: { foot(f) }
        case let (h?, nil): Section { content } header: { head(h) }
        case let (nil, f?): Section { content } footer: { foot(f) }
        case (nil, nil): Section { content }
        }
    }

    private func head(_ text: String) -> some View {
        Text(text).font(.ui(size: 13, weight: .semibold)).foregroundStyle(theme.subtle).textCase(nil)
    }

    private func foot(_ text: String) -> some View {
        Text(text).font(.ui(size: 13)).foregroundStyle(theme.subtle)
    }
}

/// A row's icon and name: the icon muted in its column, the hairline under the row starting where
/// the name does.
struct RowLabel: LabelStyle {
    var tint: Color?
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        HStack(spacing: 12) {
            configuration.icon.font(.system(size: 16, weight: .medium)).frame(width: 26).foregroundStyle(tint ?? theme.muted)
            configuration.title
                .alignmentGuide(.listRowSeparatorLeading) { $0[.leading] }
        }
    }
}

/// A name with what's set on the right: the form's labelled content.
struct SettingsRow<Trailing: View>: View {
    let title: String
    var subtitle: String?
    var icon: String?
    @ViewBuilder var trailing: Trailing
    @Environment(\.theme) private var theme

    init(_ title: String, subtitle: String? = nil, icon: String? = nil, @ViewBuilder trailing: () -> Trailing) {
        self.title = title
        self.subtitle = subtitle
        self.icon = icon
        self.trailing = trailing()
    }

    var body: some View {
        LabeledContent {
            trailing.font(.ui(size: 15)).foregroundStyle(theme.subtle)
        } label: {
            Label { RowTitle(title: title, subtitle: subtitle) } icon: { icon.map { Image(icon: $0) } }
                .labelStyle(RowLabel())
        }
    }
}

extension SettingsRow where Trailing == EmptyView {
    init(_ title: String, subtitle: String? = nil, icon: String? = nil) {
        self.init(title, subtitle: subtitle, icon: icon) { EmptyView() }
    }
}

/// A row's name, and a line under it when there's more to say.
struct RowTitle: View {
    let title: String
    var subtitle: String?
    @Environment(\.theme) private var theme
    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(title).lineLimit(1).minimumScaleFactor(0.85)
            if let subtitle { Text(subtitle).font(.ui(size: 13)).foregroundStyle(theme.subtle).fixedSize(horizontal: false, vertical: true) }
        }
    }
}

/// A row that opens a page, with what's set there on the right: the system's link and chevron.
struct NavRow<Value: Hashable>: View {
    let title: String
    var icon: String?
    var detail: String?
    var detailColor: Color?
    let value: Value

    var body: some View {
        NavigationLink(value: value) {
            SettingsRow(title, icon: icon) {
                if let detail { Text(detail).foregroundStyle(detailColor ?? .secondary).lineLimit(1) }
            }
        }
    }
}

/// The system's switch, in the accent.
struct ToggleRow: View {
    let title: String
    var subtitle: String?
    var icon: String?
    @Binding var isOn: Bool
    var disabled = false
    @Environment(\.theme) private var theme

    var body: some View {
        Toggle(isOn: Binding(get: { isOn }, set: { isOn = $0; Haptics.selection() })) {
            Label { RowTitle(title: title, subtitle: subtitle) } icon: { icon.map { Image(icon: $0) } }
                .labelStyle(RowLabel())
        }
        .tint(theme.accent)
        .disabled(disabled)
    }
}

/// One of a few choices, as the system's pop-up menu on the right of the row.
struct ChoiceRow<T: Hashable>: View {
    let title: String
    var icon: String?
    let options: [(T, String)]
    @Binding var selection: T
    @Environment(\.theme) private var theme

    var body: some View {
        Picker(selection: Binding(get: { selection }, set: { selection = $0; Haptics.selection() })) {
            ForEach(options, id: \.0) { value, label in Text(label).tag(value) }
        } label: {
            Label { Text(title) } icon: { icon.map { Image(icon: $0) } }.labelStyle(RowLabel())
        }
        .pickerStyle(.menu)
        .tint(theme.subtle)
    }
}

/// A row that does something: red for sign-out and the like.
struct ActionRow: View {
    let title: String
    var icon: String?
    var danger = false
    var busy = false
    let action: () -> Void
    @Environment(\.theme) private var theme

    var body: some View {
        Button(role: danger ? .destructive : nil, action: action) {
            LabeledContent {
                if busy { ProgressView() }
            } label: {
                Label { Text(title) } icon: { icon.map { Image(icon: $0) } }.labelStyle(RowLabel(tint: danger ? theme.danger : nil))
            }
            .foregroundStyle(danger ? theme.danger : theme.fg)
        }
        .disabled(busy)
    }
}

/// Rows dim a little while pressed, as grouped lists do (for rows that aren't the form's own).
struct PressRowStyle: ButtonStyle {
    @Environment(\.theme) private var theme
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .background(configuration.isPressed ? theme.active : .clear)
            .contentShape(.rect)
    }
}

/// A text field as a row of its own.
struct FieldBox: View {
    let placeholder: String
    @Binding var text: String
    var secure = false
    var mono = false
    @Environment(\.theme) private var theme

    var body: some View {
        let hint = Text(placeholder).foregroundStyle(theme.subtle)
        Group {
            if secure { SecureField(placeholder, text: $text, prompt: hint) } else { TextField(placeholder, text: $text, prompt: hint) }
        }
        .font(.ui(size: 16, design: mono ? .monospaced : .default))
        .textInputAutocapitalization(.never)
        .autocorrectionDisabled()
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
    /// The places that can show one, in the order they appeared: only the last (the sheet on top)
    /// does, or a toast over a sheet showed twice, once on it and once on what's under it.
    private(set) var hosts: [UUID] = []
    func appeared(_ host: UUID) { hosts.removeAll { $0 == host }; hosts.append(host) }
    func disappeared(_ host: UUID) { hosts.removeAll { $0 == host } }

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

    /// What went wrong, said plainly: the server's reason, not a dump of it.
    static func describe(_ error: Error) -> String {
        if let e = error as? ChatError {
            if e.network { return "Couldn’t reach your server. Check your connection" }
            // The server's own words when it has some ("Wrong username or password"): for a
            // sign-in, "no permission" was the wrong thing to say.
            let said = plain(e.message.replacing(/^M_[A-Z_]+:\s*/, with: ""))
            switch e.errcode {
            case "M_FORBIDDEN": return said.isEmpty ? "You don’t have permission to do that here" : said
            case "M_LIMIT_EXCEEDED": return said.isEmpty ? "Too many requests. Try again in a moment" : said
            case "M_NOT_FOUND": return "That isn’t there any more"
            case "M_TOO_LARGE": return "That’s too big for your server"
            default: return said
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
    /// How far below the top of the safe area: clear of a screen's own header.
    var top: CGFloat = 0
    @Environment(\.theme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var id = UUID()
    func body(content: Content) -> some View {
        content.overlay(alignment: .top) {
            if let t = Toasts.shared.current, Toasts.shared.hosts.last == id {
                Text(t.text)
                    .font(.ui(size: 14, weight: .semibold))
                    .multilineTextAlignment(.center)
                    .lineLimit(3)
                    .padding(.horizontal, 18).padding(.vertical, 11)
                    .foregroundStyle(t.danger ? .white : theme.fg)
                    // Solid, not glass: it lands on the header (or the spaces, or a back button),
                    // whose words read through glass and through its own.
                    .background(t.danger ? theme.danger : theme.float, in: .capsule)
                    .overlay(Capsule().stroke(theme.line, lineWidth: t.danger ? 0 : 0.5))
                    .shadow(color: .black.opacity(theme.dark ? 0.4 : 0.12), radius: 14, y: 4)
                    .padding(.horizontal, 24).padding(.top, 8 + top)
                    // Drops in from under the status bar and settles; leaves the way it came.
                    .transition(reduceMotion ? .opacity : .offset(y: -44).combined(with: .scale(scale: 0.88, anchor: .top)).combined(with: .opacity))
                    .id(t.id)
                    .allowsHitTesting(false)
            }
        }
        .animation(reduceMotion ? .easeOut(duration: 0.2) : .spring(duration: 0.4, bounce: 0.3), value: Toasts.shared.current)
        .onAppear { Toasts.shared.appeared(id) }
        .onDisappear { Toasts.shared.disappeared(id) }
    }
}

extension View {
    func toasts(top: CGFloat = 0) -> some View { modifier(ToastHost(top: top)) }
}

/// A sheet of one thing to read and decide (verifying, a recovery key): an icon, a title and a
/// line, whatever it shows, then its buttons, and exactly as tall as that. It scrolls only when
/// large text leaves it no room.
struct FittedSheet<Content: View>: View {
    @ViewBuilder var content: Content
    /// Under its last button: clear of the home indicator (13pt up from the edge), not far beyond.
    private static var bottom: CGFloat { 24 }
    @State private var height: CGFloat = 320
    @State private var inset: CGFloat = 0
    @Environment(\.theme) private var theme

    var body: some View {
        ScrollView {
            content
                .padding(.horizontal, Spacing.margin)
                .padding(.top, Spacing.sheetHero)
                .padding(.bottom, Self.bottom)
                .frame(maxWidth: .infinity)
                .onGeometryChange(for: CGFloat.self) { $0.size.height } action: { height = $0 }
        }
        .scrollBounceBehavior(.basedOnSize)
        // Its own room at the foot rather than the home indicator's 34pt as well: that left the
        // buttons three times as far from the bottom as from the sides. (The keyboard still counts.)
        .ignoresSafeArea(.container, edges: .bottom)
        // A height for the sheet counts from above the home indicator: the room it adds there is
        // taken back out of the measured height, which already has its own room at the foot.
        .background {
            GeometryReader { g in
                Color.clear.onChange(of: g.safeAreaInsets.bottom, initial: true) { _, b in inset = b }
            }
            .ignoresSafeArea(.keyboard)
        }
        .background(theme.main)
        .presentationDetents([.height(max(160, height - inset))])
        .presentationDragIndicator(.visible)
    }
}

/// The top of a fitted sheet: its icon (on nothing), title and a line under it.
struct SheetHeader: View {
    let icon: String
    let title: String
    var detail = ""
    var tint: Color?
    /// Something happening: a spinner where the icon would be.
    var busy = false
    @Environment(\.theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Group {
                if busy { ProgressView().controlSize(.large) }
                else { Image(icon: icon).font(.system(size: 40, weight: .regular)).foregroundStyle(tint ?? theme.accent) }
            }
            .frame(height: 44)
            .padding(.bottom, 14)
            Text(title).font(.ui(size: 22, weight: .bold)).tracking(-0.3).multilineTextAlignment(.center)
            if !detail.isEmpty {
                Text(detail).font(.ui(size: 15)).foregroundStyle(theme.muted).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, 6)
            }
        }
        .frame(maxWidth: .infinity)
    }
}

/// A fitted sheet's buttons: the one to press, and the way out under it.
struct SheetButtons: View {
    var primary: (String, () -> Void)?
    var secondary: (String, () -> Void)?
    var primaryDisabled = false

    var body: some View {
        VStack(spacing: Spacing.gap) {
            if let primary { Button(action: primary.1) { Text(primary.0).frame(maxWidth: .infinity) }.buttonStyle(PillButton(prominent: true)).disabled(primaryDisabled) }
            if let secondary { Button(action: secondary.1) { Text(secondary.0).frame(maxWidth: .infinity) }.buttonStyle(PillButton()) }
        }
    }
}

/// A spinner for something that's usually quick: it shows only once a wait has gone on long enough
/// to notice (0.4s), and fades in, rather than flashing for an instant before what it stood for.
struct PatientSpinner: View {
    @State private var shown = false

    var body: some View {
        ProgressView()
            .opacity(shown ? 1 : 0)
            .task {
                try? await Task.sleep(for: .milliseconds(400))
                withAnimation(.easeOut(duration: 0.2)) { shown = true }
            }
    }
}
