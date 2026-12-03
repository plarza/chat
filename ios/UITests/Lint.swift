import XCTest

/// Layout checks on what the screen holds, from the accessibility tree's frames: what a person
/// would see as broken without needing taste to say so. And the measurements siblings are
/// compared by (tests/tour.test.ts lines every sheet's up against the others).
@MainActor
struct Lint {
    var findings: [Report.Finding] = []
    var metrics: [String: Double] = [:]

    init(tree: XCUIElementSnapshot, screen: CGRect) {
        walk(tree, ancestors: [], screen: screen)
        if let sheet = find(tree, { $0.identifier == "sheet" }) { measureSheet(sheet) }
    }

    private static let leaves: Set<XCUIElement.ElementType> = [.button, .staticText, .image, .textField, .secureTextField, .textView, .switch, .link, .slider, .segmentedControl]
    private static let scrolling: Set<XCUIElement.ElementType> = [.scrollView, .collectionView, .table, .webView]

    private func describe(_ e: XCUIElementSnapshot) -> String {
        let label = e.label.isEmpty ? e.identifier : e.label
        return "\(e.elementType.name) “\(label.prefix(60))”"
    }

    private mutating func walk(_ e: XCUIElementSnapshot, ancestors: [XCUIElementSnapshot], screen: CGRect) {
        let inScroll = ancestors.contains { Self.scrolling.contains($0.elementType) }
        let f = e.frame
        let labelled = !(e.label.isEmpty && e.identifier.isEmpty)
        // Cut off by the screen's edge, where nothing scrolls it back into view.
        if labelled, Self.leaves.contains(e.elementType), f.width > 0, f.height > 0, !inScroll {
            let out = f.minX < screen.minX - 0.5 || f.maxX > screen.maxX + 0.5 || f.minY < screen.minY - 0.5 || f.maxY > screen.maxY + 0.5
            if out, f.intersects(screen) {
                findings.append(.init(rule: "layout.offscreen", message: "runs past the screen’s edge", element: describe(e), frame: f))
            }
        }
        // Siblings that sit on each other: text on text, text under a button, two buttons.
        let kids = e.children.filter { Self.leaves.contains($0.elementType) && $0.frame.width > 1 && $0.frame.height > 1 && !($0.label.isEmpty && $0.identifier.isEmpty) }
        for i in kids.indices {
            for j in kids.indices where j > i {
                let a = kids[i].frame, b = kids[j].frame
                let x = a.intersection(b)
                guard !x.isNull, x.width > 1, x.height > 1 else { continue }
                // One inside the other is a badge or an icon on purpose.
                if a.contains(b) || b.contains(a) { continue }
                // Accessibility frames include tap areas and frames stretched to a width, so on iOS this is
                // a lead for the critic, not a failure: "info." findings are shown, not failed on.
                findings.append(.init(rule: "info.overlap", message: "overlaps \(describe(kids[j])) by \(Int(x.width))×\(Int(x.height))pt", element: describe(kids[i]), frame: x))
            }
        }
        for c in e.children { walk(c, ancestors: ancestors + [e], screen: screen) }
    }

    private func find(_ e: XCUIElementSnapshot, _ match: (XCUIElementSnapshot) -> Bool) -> XCUIElementSnapshot? {
        if match(e) { return e }
        for c in e.children { if let f = find(c, match) { return f } }
        return nil
    }

    private func all(_ e: XCUIElementSnapshot) -> [XCUIElementSnapshot] { [e] + e.children.flatMap(all) }

    /// A sheet's measurements: how far its first content sits below its top edge, and how far in
    /// its text starts, so every sheet can be held to the same.
    private mutating func measureSheet(_ sheet: XCUIElementSnapshot) {
        let content = all(sheet).dropFirst().filter { Self.leaves.contains($0.elementType) && $0.frame.height > 1 && sheet.frame.intersects($0.frame) && $0.frame.minY >= sheet.frame.minY - 0.5 }
        guard let top = content.map { $0.frame.minY }.min(), let left = content.map { $0.frame.minX }.min() else { return }
        metrics["sheet.top"] = Double(top - sheet.frame.minY)
        metrics["sheet.left"] = Double(left - sheet.frame.minX)
        metrics["sheet.height"] = Double(sheet.frame.height)
        // Pushed off the bottom: a sheet taller than what's in it, or what's in it cut short.
        if let bottom = content.map { $0.frame.maxY }.max() { metrics["sheet.empty"] = Double(sheet.frame.maxY - bottom) }
    }
}
