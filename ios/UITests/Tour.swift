import XCTest

/// The tour: every screen of the app, in every state the tour's world (tests/tour/world.ts) puts
/// it in, signed in to a real homeserver. At each stop it checks that what should be there is,
/// runs the system's accessibility audit and the layout checks (Lint.swift), and saves a
/// screenshot and what it found. `bun tests/tour.test.ts` runs it; run alone it needs
///
///   TEST_RUNNER_TOUR_HS    the homeserver (http://localhost:<port>)
///   TEST_RUNNER_TOUR_OUT   where the screenshots and report.json go
///   TEST_RUNNER_TOUR_ONLY  optional: only the stops whose names contain this
@MainActor
final class Tour: XCTestCase {
    private let env = ProcessInfo.processInfo.environment
    private var app: XCUIApplication!
    private var out: URL!
    private var theme = "light"
    private var report = Report()

    override func setUp() {
        continueAfterFailure = true
        out = URL(fileURLWithPath: env["TOUR_OUT"] ?? NSTemporaryDirectory() + "tour")
        try? FileManager.default.createDirectory(at: out, withIntermediateDirectories: true)
    }

    /// The passes: TOUR_PASSES picks some (by name, space-separated), so two simulators can share
    /// them; TOUR_HS gives each pass's homeserver, in the same order. Each pass has a copy of the
    /// world of its own: a pass reads chats, which would leave the next without its unread ones.
    func testTour() throws {
        let all: [(theme: String, args: [String], only: Set<String>?)] = [
            ("light", ["-mode", "light"], nil),
            ("dark", ["-mode", "dark"], nil),
            // Text at the largest size: the screens where it most often breaks.
            ("light-xxxl", ["-mode", "light", "-UIPreferredContentSizeCategoryName", "UICTContentSizeCategoryAccessibilityXXXL"],
             ["chats", "room-group", "room-dm", "room-info-group", "settings", "settings-appearance"]),
        ]
        let names = env["TOUR_PASSES"]?.split(separator: " ").map(String.init) ?? all.map(\.theme)
        let servers = try XCTUnwrap(env["TOUR_HS"], "TOUR_HS: the homeservers").split(separator: " ").map(String.init)
        for (i, pass) in all.filter({ names.contains($0.theme) }).enumerated() {
            theme = pass.theme
            launch(pass.args + ["-login.server", servers[i % servers.count]])
            signIn()
            for stop in stops where (env["TOUR_ONLY"].map { only in only.split(separator: ",").contains { stop.name.contains($0) } } ?? true) && (pass.only?.contains(stop.name) ?? true) {
                visit(stop)
            }
        }
        try report.write(to: reportURL)
    }

    private var reportURL: URL { out.appendingPathComponent(env["TOUR_REPORT"] ?? "report.json") }

    // MARK: The stops

    struct Stop {
        let name: String
        /// What it is: sheets are compared with sheets, pages with pages.
        var kind: Kind = .page
        /// From the chat list to the stop.
        let go: (Tour) -> Void
        /// Labels that must be on screen: what the stop is for, proven there.
        var expect: [String] = []
        /// A check a label can't make: what's wrong, or nil.
        var verify: ((Tour) -> String?)? = nil
        enum Kind: String, Codable { case page, sheet, menu, dialog, cover }
    }

    private var stops: [Stop] {
        [
            Stop(name: "chats", go: { _ in }, expect: ["paradoxes", "category-theory-café", "Bookshelf", "Bartholomew Featherstonehaugh-Worthington III", "Settings"]),
            Stop(name: "chats-bottom", go: { t in t.app.swipeUp(velocity: .fast); t.app.swipeUp(velocity: .fast); t.settle() }, expect: ["cosmology"]),
            Stop(name: "chats-search", go: { t in t.search("par") }, expect: ["paradoxes", "Cancel"]),
            Stop(name: "chats-search-none", go: { t in t.search("zzzz") }, expect: ["No results"]),
            Stop(name: "chats-space", go: { t in t.tap(t.app.buttons["Agora"]) }, expect: ["Agora", "All chats", "reading-group"]),
            Stop(name: "chats-menu", kind: .menu, go: { t in t.hold(t.room("paradoxes")); t.settle() }, expect: []),
            Stop(name: "room-group", go: { t in t.open("paradoxes") }, expect: ["Back", "Message paradoxes", "one box, final answer"]),
            Stop(name: "room-message-menu", kind: .menu, go: { t in t.open("paradoxes"); t.hold(t.message("I’d rather be rich than right")); t.settle() }, expect: ["More reactions"]),
            Stop(name: "room-reply", go: { t in t.open("paradoxes"); t.hold(t.message("I’d rather be rich than right")); t.tap(t.menuItem(0)) }, expect: ["Cancel reply"]),
            Stop(name: "room-writing", go: { t in t.open("paradoxes"); t.tap(t.composer); t.type("Sleeping Beauty is ⅓, and I can prove it") }, expect: ["Send"]),
            Stop(name: "room-emoji", kind: .sheet, go: { t in t.open("paradoxes"); t.tap(t.app.buttons["Emoji"]) }, expect: ["Emoji", "Stickers"]),
            Stop(name: "room-thread", go: { t in t.open("paradoxes"); let chip = t.app.buttons.matching(NSPredicate(format: "label CONTAINS ' repl'")).firstMatch; t.reveal(chip); t.tap(chip) }, expect: ["Thread", "Gibbard and Harper"]),
            Stop(name: "room-pinned", kind: .sheet, go: { t in t.open("general"); t.tap(t.app.buttons["3 pinned messages"]) }, expect: ["Photo", "Hausdorff dimension"]),
            Stop(name: "room-photos", go: { t in t.open("general") }, expect: ["Photo", "Lorenz attractor"]),
            Stop(name: "media-viewer", kind: .cover, go: { t in t.open("general"); t.tap(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Photo from'")).firstMatch) }, expect: []),
            Stop(name: "room-dm", go: { t in t.open("Bartholomew Featherstonehaugh-Worthington III") }, expect: ["Sticker: a fern", "Still on. Bring the planks."]),
            Stop(name: "room-dm-top", go: { t in t.open("Bartholomew Featherstonehaugh-Worthington III"); t.app.swipeDown(velocity: .fast); t.app.swipeDown(velocity: .fast); t.settle() }, expect: ["ship of Theseus"]),
            Stop(name: "room-reactors", kind: .menu, go: { t in t.open("Bartholomew Featherstonehaugh-Worthington III"); t.hold(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH '🪵'")).firstMatch); t.settle() }, expect: ["Bartholomew Featherstonehaugh-Worthington III"]),
            Stop(name: "room-readers", kind: .menu, go: { t in t.open("paradoxes"); t.tap(t.app.buttons.matching(NSPredicate(format: "label CONTAINS[c] 'read by'")).firstMatch) }, expect: ["mira"]),
            Stop(name: "room-empty", go: { t in t.open("quiet-room") }, expect: ["quiet-room"]),
            Stop(name: "room-undecryptable", go: { t in t.open("secrets") }, expect: ["secrets", "Encrypted"]),
            Stop(name: "room-unread", go: { t in t.open("The committee for naming things") }, expect: ["Point of order 150"]),
            Stop(name: "room-info-group", kind: .sheet, go: { t in t.open("paradoxes"); t.info() }, expect: ["paradoxes", "Puzzles that break your intuitions"]),
            Stop(name: "room-info-dm", kind: .sheet, go: { t in t.open("Bartholomew Featherstonehaugh-Worthington III"); t.info() }, expect: ["Bartholomew Featherstonehaugh-Worthington III"]),
            Stop(name: "room-info-long", kind: .sheet, go: { t in t.open("The committee for naming things"); t.info() }, expect: ["Minutes, motions, and what to call the minutes"]),
            Stop(name: "room-leave", kind: .dialog, go: { t in t.open("quiet-room"); t.info(); t.scrollTo(t.app.buttons["Leave"]); t.tap(t.app.buttons["Leave"]) }, expect: ["Leave quiet-room?"]),
            // Search for an emoji with a custom one that matches too: the custom row once hid the best matches.
            Stop(name: "room-emoji-search", kind: .sheet, go: { t in t.open("paradoxes"); t.tap(t.app.buttons["Emoji"]); t.tap(t.app.textFields["Search emoji"]); t.type("fire") }, expect: ["fire engine"], verify: { t in t.firstEmoji(is: "fire") }),
            // The same search from a message's More reactions, where it was first found wanting: fire is first.
            Stop(name: "room-react-search", kind: .sheet, go: { t in
                t.open("paradoxes"); t.hold(t.message("I’d rather be rich than right")); t.settle()
                t.tap(t.app.buttons["More reactions"]); t.tap(t.app.textFields["Search emoji"]); t.type("fire")
            }, expect: ["fire", "fire engine"], verify: { t in t.firstEmoji(is: "fire") }),
            // Reading a chat reads its threads too: #paradoxes is unread by a reply in a thread alone.
            Stop(name: "chats-read", go: { t in t.open("paradoxes"); t.tap(t.app.buttons["Back"]); t.settle(1) }, expect: ["paradoxes"], verify: { t in
                for _ in 0..<16 {
                    let label = t.room("paradoxes").label
                    if !label.localizedCaseInsensitiveContains("unread"), !label.localizedCaseInsensitiveContains("mention") { return nil }
                    t.settle(0.5)
                }
                return "paradoxes still says it's unread after it was read: \(t.room("paradoxes").label)"
            }),
            // Messages from every chat, from the phone's own index.
            // Just after signing in the phone's index is still reading history: as long as someone would wait.
            Stop(name: "chats-search-messages", go: { t in t.search("Newcomb"); _ = t.app.staticTexts["Messages"].waitForExistence(timeout: 30) }, expect: ["Messages", "Newcomb"]),
            // One chat's messages, from the search in its header; picking one shows it there.
            Stop(name: "room-search", kind: .sheet, go: { t in t.open("paradoxes"); t.tap(t.app.buttons["Search"]); t.type("box") }, expect: ["Search messages", "one box, final answer"]),
            Stop(name: "room-search-open", go: { t in
                t.open("paradoxes"); t.tap(t.app.buttons["Search"]); t.type("rich than right")
                t.tap(t.app.buttons.matching(NSPredicate(format: "label CONTAINS 'rich than right'")).firstMatch)
            }, expect: ["Back", "Fine. One box. I’d rather be rich than right."]),
            Stop(name: "search-open", go: { t in t.search("Newcomb"); _ = t.app.staticTexts["Messages"].waitForExistence(timeout: 30); t.tap(t.app.buttons.matching(NSPredicate(format: "label CONTAINS 'Newcomb'")).firstMatch) }, expect: ["Back", "Newcomb’s problem"]),
            // A photo waiting to be sent, opened: what it says about itself, and how it goes.
            Stop(name: "attachment-info", kind: .sheet, go: { t in t.withPhoto(); t.open("quiet-room"); t.tap(t.app.buttons["Photo"]) },
                 expect: ["Camera", "iPhone 17 Pro", "Original file", "Remove metadata", "Sent as"]),
            // And sent: made small (the runner checks it reached the server as AVIF, without its metadata).
            // A video, sent: made AV1 (the runner checks what reached the server).
            Stop(name: "video-sent", go: { t in t.withVideo(); t.open("quiet-room"); t.tap(t.app.buttons["Send"]); t.settle(10) }, expect: ["Video"]),
            Stop(name: "attachment-sent", go: { t in t.withPhoto(); t.open("quiet-room"); t.tap(t.app.buttons["Send"]); t.settle(3) }, expect: ["Photo from"]),
            // As the original, with its metadata taken out (checked on the server too).
            Stop(name: "attachment-original", go: { t in
                t.withPhoto(); t.open("quiet-room"); t.tap(t.app.buttons["Photo"])
                t.flip(t.app.switches.matching(NSPredicate(format: "label BEGINSWITH 'Original file'")).firstMatch)
                t.flip(t.app.switches.matching(NSPredicate(format: "label BEGINSWITH 'Remove metadata'")).firstMatch)
                t.capture(Stop(name: "attachment-original-choices", kind: .sheet, go: { _ in }, expect: ["Original file", "Remove metadata"]))
                // The rest of what it says about itself, below the fold.
                t.scrollTo(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'All metadata'")).firstMatch)
                t.capture(Stop(name: "attachment-info-more", kind: .sheet, go: { _ in }, expect: ["Location", "Sydney", "Software", "All metadata"]))
                // Pulled down: the first pull may only scroll the page back to its top.
                for _ in 0..<3 where !t.app.buttons["Send"].isHittable {
                    t.app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.1)).press(forDuration: 0.05, thenDragTo: t.app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.98)))
                    t.settle(1)
                }
                t.tap(t.app.buttons["Send"]); t.settle(4)
            }, expect: ["Photo from"]),
            Stop(name: "settings", kind: .sheet, go: { t in t.settings() }, expect: ["Notifications", "Appearance", "Security", "Sign out"]),
            Stop(name: "settings-account", go: { t in t.settings(); t.tap(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Jules'")).firstMatch) }, expect: ["Jules"]),
            Stop(name: "settings-notifications", go: { t in t.settings(); t.tap(t.app.buttons["Notifications"]) }, expect: []),
            Stop(name: "settings-appearance", go: { t in t.settings(); t.tap(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Appearance'")).firstMatch) }, expect: []),
            Stop(name: "settings-emoji", go: { t in t.settings(); t.tap(t.app.buttons["Emoji"]) }, expect: [":mandelbrot:"]),
            Stop(name: "settings-security", go: { t in t.settings(); t.tap(t.app.buttons.matching(NSPredicate(format: "label BEGINSWITH 'Security'")).firstMatch) }, expect: []),
            Stop(name: "settings-sessions", go: { t in t.settings(); t.tap(t.app.buttons["Sessions"]) }, expect: []),
            Stop(name: "settings-gestures", go: { t in t.settings(); t.tap(t.app.buttons["Gestures"]) }, expect: []),
            Stop(name: "settings-app-icon", go: { t in t.settings(); t.tap(t.app.buttons["App icon"]) }, expect: []),
            Stop(name: "settings-sign-out", kind: .dialog, go: { t in t.settings(); t.scrollTo(t.app.buttons["Sign out"]); t.tap(t.app.buttons["Sign out"]) }, expect: ["Sign out?"]),
        ]
    }

    // MARK: Going places

    private func launch(_ args: [String]) {
        if let app, app.state != .notRunning, app.state != .unknown { app.terminate() }
        app = XCUIApplication()
        app.launchArguments = args
        app.launch()
    }

    /// Signs out if signed in, then in again: the sign-in screen's states are stops of their own.
    private func signIn() {
        if app.buttons["Settings"].waitForExistence(timeout: 20) {
            settings()
            scrollTo(app.buttons["Sign out"])
            tap(app.buttons["Sign out"])
            tap(app.sheets.buttons["Sign out"].exists ? app.sheets.buttons["Sign out"] : app.buttons["Sign out"].firstMatch)
        }
        let server = app.textFields["Server"]
        XCTAssert(server.waitForExistence(timeout: 30), "the sign-in screen")
        settle(1)
        capture(Stop(name: "sign-in", go: { _ in }, expect: ["Continue"]))
        tap(app.buttons["Continue"])
        XCTAssert(app.textFields["Username"].waitForExistence(timeout: 20), "asks for a password")
        tap(app.textFields["Username"])
        type("jules")
        tap(app.secureTextFields["Password"])
        type("not-the-password\n")
        capture(Stop(name: "sign-in-refused", go: { _ in }, expect: ["Sign in"]))
        // iOS offers to save a password when its field goes: after a refusal, it mustn't.
        let save = app.buttons["Not Now"]
        if save.waitForExistence(timeout: 4) {
            report.fail(stop: "sign-in-refused-\(theme)", "iOS offered to save a password that was refused")
            save.tap()
            settle()
            capture(Stop(name: "sign-in-after-refusal", go: { _ in }, expect: ["Sign in", "Wrong username or password"]))
        }
        // A secure field starts again when it's typed in anew.
        tap(app.secureTextFields.firstMatch)
        type("bench-password\n")
        XCTAssert(app.buttons["Settings"].waitForExistence(timeout: 60), "signed in")
        // The first sync brings every chat; give the list a moment to settle on them.
        _ = room("Bartholomew Featherstonehaugh-Worthington III").waitForExistence(timeout: 60)
        settle(2)
    }

    private func visit(_ stop: Stop) {
        current = "\(stop.name)-\(theme)"
        home()
        stop.go(self)
        settle()
        capture(stop)
    }

    /// Back to the chat list, however deep the last stop went.
    private func home() {
        for _ in 0..<6 {
            let back = app.buttons["Back"], cancel = app.buttons["Cancel"], all = app.buttons["All chats"]
            if app.buttons["Settings"].isHittable, !anySheet, !back.exists, !cancel.exists, !all.exists {
                return
            }
            if cancel.exists, cancel.isHittable { cancel.tap(); settle(0.5); continue }
            if all.exists, all.isHittable { all.tap(); settle(0.5); continue }
            if back.exists, back.isHittable, !anySheet { back.tap(); settle(0.8); continue }
            // A menu, dialog or sheet: tap outside it, or pull it down.
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.04)).tap()
            settle(0.6)
            if anySheet { app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.12)).press(forDuration: 0.05, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.98))) }
            settle(0.6)
        }
        // Lost: start again from the top.
        launch(app.launchArguments)
        _ = app.buttons["Settings"].waitForExistence(timeout: 30)
    }

    private var anySheet: Bool { app.otherElements["sheet"].exists }

    func tap(_ e: XCUIElement, file: StaticString = #filePath, line: UInt = #line) {
        guard e.waitForExistence(timeout: 10) else {
            report.fail(stop: current, "couldn’t find \(e.description)")
            return
        }
        e.tap()
        settle(0.5)
    }

    func room(_ name: String) -> XCUIElement {
        app.buttons.matching(NSPredicate(format: "label CONTAINS %@", name)).firstMatch
    }

    func open(_ name: String) {
        let r = room(name)
        if !r.waitForExistence(timeout: 5) || !r.isHittable { search(String(name.prefix(12))) }
        tap(room(name))
        _ = app.buttons["Back"].waitForExistence(timeout: 10)
        settle(1.2)
    }

    /// A context menu's `n`th item, under its row of reactions. (Its items' titles reach VoiceOver
    /// but not XCUITest's queries, so they're found by place.)
    func menuItem(_ n: Int) -> XCUIElement {
        let rows = app.cells.allElementsBoundByIndex.filter { $0.frame.width > 200 }
        return n < rows.count ? rows[n] : app.cells["no menu item \(n)"]
    }

    /// The field a message is written in.
    var composer: XCUIElement {
        let field = app.textViews.matching(identifier: "composer").firstMatch
        return field.exists ? field : app.descendants(matching: .any).matching(identifier: "composer").firstMatch
    }

    func message(_ text: String) -> XCUIElement {
        app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
    }

    /// Whether `name` leads the emoji results: no other emoji sits above it, or level with it and left
    /// of it. (Custom emoji, named `:like-this:`, have their own row above.)
    func firstEmoji(is name: String) -> String? {
        let lead = app.buttons.matching(NSPredicate(format: "label == %@", name)).firstMatch
        guard lead.waitForExistence(timeout: 3) else { return "no “\(name)” among the results" }
        let top = lead.frame
        let field = app.textFields["Search emoji"].frame
        for b in app.buttons.allElementsBoundByIndex where b.exists && b.isHittable {
            let f = b.frame, l = b.label
            guard f.minY > field.maxY, f.width < 80, !l.hasPrefix(":"), l != name, !l.isEmpty else { continue }
            if f.midY < top.minY || (abs(f.midY - top.midY) < 8 && f.midX < top.midX) { return "“\(l)” comes before “\(name)”" }
        }
        return nil
    }

    func search(_ q: String) {
        let field = app.textFields["Search"]
        tap(field)
        type(q)
        settle()
    }

    /// Types, if something has the keyboard: typing into nothing fails the whole pass.
    func type(_ text: String) {
        guard app.keyboards.firstMatch.waitForExistence(timeout: 3) else {
            report.fail(stop: current, "nothing to type “\(text)” into")
            return
        }
        app.typeText(text)
    }

    func info() {
        tap(app.buttons["room-info"])
        settle()
    }

    func settings() {
        tap(app.buttons["Settings"])
        settle()
    }

    /// The app again, with the tour's photo waiting in quiet-room's composer (a debug build's
    /// `-attach`): a test can't pick one from the system's picker.
    func withPhoto() { attaching(env["TOUR_FIXTURE"]) }
    func withVideo() { attaching(env["TOUR_VIDEO"]) }

    /// Relaunches with `file` waiting in quiet-room's composer, unless it's there already.
    private func attaching(_ file: String?) {
        guard let file, !app.launchArguments.contains(file) else { return }
        var args = app.launchArguments
        if let i = args.firstIndex(of: "-attach"), i + 3 < args.count { args.removeSubrange(i...(i + 3)) }
        launch(args + ["-attach", file, "-attachTo", "quiet-room"])
        _ = app.buttons["Settings"].waitForExistence(timeout: 30)
        settle(2)
    }

    /// Touches and holds, if it's there: an action on nothing ends the whole pass.
    func hold(_ e: XCUIElement) {
        guard e.waitForExistence(timeout: 10) else {
            report.fail(stop: current, "couldn’t find \(e.description) to hold")
            return
        }
        e.press(forDuration: 1.2)
        settle(0.5)
    }

    /// Scrolls the conversation back until `e` is where a finger can reach it.
    func reveal(_ e: XCUIElement) {
        for _ in 0..<8 where !(e.exists && e.isHittable && e.frame.minY > 120) {
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.35)).press(forDuration: 0.05, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.65)))
            settle(0.4)
        }
    }

    /// A switch turned over: by its knob, as a person does. A row's label doesn't turn it (as in
    /// the system's Settings), and a tap at the element's middle lands on the label.
    func flip(_ e: XCUIElement) {
        guard e.waitForExistence(timeout: 10) else {
            report.fail(stop: current, "couldn’t find \(e.description)")
            return
        }
        // Not while it's still changing from the switch before it.
        settle(0.8)
        let was = e.value as? String
        e.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.5)).tap()
        settle(0.5)
        if e.value as? String == was { report.fail(stop: current, "\(e.label) didn’t turn \(was == "1" ? "off" : "on")") }
    }

    func scrollTo(_ e: XCUIElement) {
        for _ in 0..<6 where !(e.exists && e.isHittable) { app.swipeUp() }
    }

    func settle(_ seconds: TimeInterval = 0.8) {
        RunLoop.current.run(until: Date().addingTimeInterval(seconds))
    }

    // MARK: Looking

    private var current = ""

    func capture(_ stop: Stop) {
        let name = "\(stop.name)-\(theme)"
        current = name
        var entry = Report.Entry(name: stop.name, theme: theme, kind: stop.kind.rawValue)
        // Proof the stop is the screen it's named for (at the largest text, less of it fits).
        for label in theme.hasSuffix("xxxl") ? [] : stop.expect {
            let found = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@ OR placeholderValue CONTAINS %@", label, label)).firstMatch.waitForExistence(timeout: 4)
            if !found { entry.missing.append(label) }
        }
        if let wrong = stop.verify?(self) { entry.missing.append(wrong) }
        if env["TOUR_TREE"].map({ stop.name.contains($0) }) == true { print("TREE \(stop.name)", app.debugDescription) }
        let shot = XCUIScreen.main.screenshot()
        try? shot.pngRepresentation.write(to: out.appendingPathComponent("\(name).png"))
        if let tree = try? app.snapshot() {
            let lint = Lint(tree: tree, screen: app.windows.firstMatch.frame)
            entry.findings += lint.findings
            entry.metrics = lint.metrics
        }
        // The system's own audit: contrast, clipped text, hit regions, labels, Dynamic Type.
        do {
            try app.performAccessibilityAudit(for: [.contrast, .elementDetection, .hitRegion, .sufficientElementDescription, .textClipped, .trait]) { issue in
                entry.findings.append(.init(rule: "audit.\(issue.auditType.name)", message: issue.compactDescription + (issue.detailedDescription.isEmpty ? "" : ": \(issue.detailedDescription)"), element: issue.element.map { "\($0.elementType.name) “\($0.label)”" } ?? "", frame: issue.element?.frame))
                return true
            }
        } catch {
            entry.findings.append(.init(rule: "audit.error", message: "\(error)", element: "", frame: nil))
        }
        report.entries.append(entry)
        try? report.write(to: reportURL)
    }
}

@MainActor
extension XCUIAccessibilityAuditType {
    var name: String {
        switch self {
        case .contrast: "contrast"
        case .elementDetection: "elementDetection"
        case .hitRegion: "hitRegion"
        case .sufficientElementDescription: "description"
        case .textClipped: "textClipped"
        case .trait: "trait"
        case .dynamicType: "dynamicType"
        default: "other"
        }
    }
}

@MainActor
extension XCUIElement.ElementType {
    var name: String {
        switch self {
        case .button: "button"
        case .staticText: "text"
        case .image: "image"
        case .cell: "cell"
        case .textField: "textField"
        case .textView: "textView"
        case .switch: "switch"
        case .link: "link"
        case .scrollView: "scrollView"
        case .collectionView: "collectionView"
        case .other: "other"
        default: "type\(rawValue)"
        }
    }
}

/// What the tour found: one entry per stop and theme, written as it goes.
struct Report: Codable {
    struct Finding: Codable {
        var rule: String
        var message: String
        var element: String
        var frame: CGRect?
    }
    struct Entry: Codable {
        var name: String
        var theme: String
        var kind: String
        var missing: [String] = []
        var findings: [Finding] = []
        var metrics: [String: Double] = [:]
    }
    var entries: [Entry] = []
    var failures: [String] = []

    mutating func fail(stop: String, _ message: String) { failures.append("\(stop): \(message)") }

    func write(to url: URL) throws {
        let e = JSONEncoder()
        e.outputFormatting = [.prettyPrinted, .sortedKeys]
        try e.encode(self).write(to: url)
    }
}
