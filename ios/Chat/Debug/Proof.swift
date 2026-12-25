#if DEBUG || CHAT_PROOF
import SwiftUI
import UIKit

/// The history proved in the app itself: opens chats, throws and drags them end to end, and looks at every frame before it's
/// shown. Started with `-proof "<a short chat's id> <a long one's> <its pages>"`, and `-signIn "<server> <name> <password>"` for
/// an app that's new; what it finds is in Documents/proof.json and the log.
@MainActor final class Proof {
    private static var running: Proof?
    static func start(_ model: AppModel) {
        signIn(model)
        guard running == nil, let ids = UserDefaults.standard.string(forKey: "proof")?.split(separator: " ").map(String.init), ids.count == 3 else { return }
        let p = Proof(); running = p
        Task { await p.run(model, short: ids[0], long: ids[1], pages: Int(ids[2]) ?? 0) }
    }

    private var link: CADisplayLink?
    private var each: (() -> Void)?
    private var woke = 0.0, spent: [Double] = [], out: [String: Any] = [:]

    // MARK: Looking

    private func scroll() -> UIScrollView? {
        func find(_ v: UIView) -> UIScrollView? {
            if let s = v as? UIScrollView, String(describing: type(of: s)) == "ListScroll", s.window != nil { return s }
            for c in v.subviews.reversed() { if let s = find(c) { return s } }
            return nil
        }
        return UIApplication.shared.connectedScenes.compactMap { ($0 as? UIWindowScene)?.keyWindow }.first.flatMap(find)
    }

    private struct Look { var gap = 0.0, bare = 0, waiting = 0, rows = 0 }
    /// What's between the bars: points without a row, rows without a drawing, pictures without anything in them.
    private func look(_ s: UIScrollView) -> Look {
        guard let canvas = s.subviews.first(where: { String(describing: type(of: $0)) == "Canvas" }) else { return Look(gap: 9999) }
        let i = s.contentInset, from = max(s.contentOffset.y + i.top, 0), to = min(s.contentOffset.y + s.bounds.height - i.bottom, s.contentSize.height)
        let rows = (canvas.layer.sublayers ?? []).filter { String(describing: type(of: $0)) == "RowLayer" && !$0.isHidden && $0.frame.maxY > from && $0.frame.minY < to }.sorted { $0.frame.minY < $1.frame.minY }
        var l = Look(rows: rows.count), at = from
        for r in rows {
            // A list has a margin over its first row and under its last.
            if at < 24 { at = max(at, min(r.frame.minY, 24)) }
            if r.frame.minY > at + 0.5 { l.gap += r.frame.minY - at }
            at = max(at, r.frame.maxY)
            let body = r.sublayers?.first { ($0.sublayers?.isEmpty == false) }
            if body == nil { l.bare += 1 }
            for p in body?.sublayers ?? [] where p.cornerRadius > 0 && p.masksToBounds && p.contents == nil && p.backgroundColor == nil { l.waiting += 1 }
        }
        if to - at > 24 { l.gap += to - at }
        return l
    }

    // MARK: Frames

    private func frames(_ name: String, _ step: @escaping (Int) -> Bool) async {
        spent = []
        var n = 0, gaps = 0, bare = 0, waiting = 0, fewest = Int.max, late = 0, last = 0.0
        await withCheckedContinuation { (done: CheckedContinuation<Void, Never>) in
            each = { [self] in
                guard let s = scroll() else { return }
                if last > 0, let l = link, l.timestamp - last > l.duration * 1.5 { late += 1 }
                last = link?.timestamp ?? 0
                let go = step(n)
                let l = look(s)
                if l.gap > 0 { gaps += 1; if gaps <= 4 { NSLog("PROOF \(name): a gap of \(l.gap) at \(s.contentOffset.y) of \(s.contentSize.height), frame \(n)") } }
                bare += l.bare; waiting += l.waiting; fewest = min(fewest, l.rows); n += 1
                if !go { each = nil; done.resume() }
            }
        }
        try? await Task.sleep(for: .milliseconds(100))
        let all = spent.sorted(), at = { (f: Double) in all.isEmpty ? 0 : (all[min(all.count - 1, Int(Double(all.count) * f))] * 1e5).rounded() / 100 }
        tell(name, ["frames": n, "frames with a gap": gaps, "rows not drawn": bare, "pictures with nothing": waiting, "fewest rows": fewest, "late frames": late,
                    "main thread ms, middle": at(0.5), "slowest 1 %": at(0.99), "worst": at(1)])
    }

    private func tell(_ name: String, _ found: [String: Any]) {
        out[name] = found
        NSLog("PROOF \(name): \(found.sorted { $0.key < $1.key }.map { "\($0.key) \($0.value)" }.joined(separator: ", "))")
        if let d = try? JSONSerialization.data(withJSONObject: out, options: [.prettyPrinted, .sortedKeys]) { try? d.write(to: .documentsDirectory.appending(path: "proof.json")) }
    }

    // MARK: The proof

    /// How long from the tap until the frame that shows the chat's rows.
    private func open(_ model: AppModel, _ id: String) async -> Double {
        let from = CACurrentMediaTime()
        model.open(id)
        while true {
            if let s = scroll(), s.bounds.height > 0, look(s).rows > 0 { break }
            await Task.yield()
            if CACurrentMediaTime() - from > 8 { return .infinity }
        }
        let took = CACurrentMediaTime() - from
        try? await Task.sleep(for: .milliseconds(900))
        return took * 1000
    }

    private func run(_ model: AppModel, short: String, long: String, pages: Int) async {
        while model.session.client == nil { try? await Task.sleep(for: .milliseconds(100)) }
        let began = CACurrentMediaTime()
        await until(model, long, pages, "all of it on the device, s", since: began) { $0 != 2 }
        await until(model, long, pages - 2, "all pages made, s", since: began) { $0 == 1 }
        try? await Task.sleep(for: .seconds(2))
        let l = CADisplayLink(target: self, selector: #selector(tick)); l.preferredFrameRateRange = .init(minimum: 60, maximum: 120, preferred: 120); l.add(to: .main, forMode: .common); link = l
        // The main thread's work, from when it wakes until it sleeps.
        let watch = CFRunLoopObserverCreateWithHandler(nil, CFRunLoopActivity.afterWaiting.rawValue | CFRunLoopActivity.beforeWaiting.rawValue, true, 0) { [self] _, a in
            MainActor.assumeIsolated { if a == .afterWaiting { woke = CACurrentMediaTime() } else if woke > 0 { spent.append(CACurrentMediaTime() - woke); woke = 0 } }
        }
        CFRunLoopAddObserver(CFRunLoopGetMain(), watch, .commonModes)
        var times: [String: [Double]] = ["a short chat": [], "a long chat": []]
        for _ in 0..<6 {
            times["a short chat"]!.append(await open(model, short)); model.path = []; try? await Task.sleep(for: .milliseconds(700))
            times["a long chat"]!.append(await open(model, long)); model.path = []; try? await Task.sleep(for: .milliseconds(700))
        }
        tell("opening, ms", times.mapValues { $0.map { ($0 * 10).rounded() / 10 } })
        _ = await open(model, long)
        guard let s = scroll() else { return tell("failed", ["no list": true]) }
        let top = -s.contentInset.top
        func end() -> Double { s.contentSize.height + s.contentInset.bottom - s.bounds.height }
        tell("the chat", ["points": Int(s.contentSize.height)])
        await frames("a throw, 24 pages back") { n in s.contentOffset.y = max(top, s.contentOffset.y - min(400, Double(n) * 4)); return n < 900 && s.contentOffset.y > top }
        await frames("faster than any finger") { _ in s.contentOffset.y = max(top, s.contentOffset.y - 6000); return s.contentOffset.y > top && CACurrentMediaTime() < .infinity && self.count(600) }
        let from = s.contentOffset.y
        await frames("the scroller, to the first day") { n in s.contentOffset.y = top + (from - top) * max(0, 1 - Double(n) / 480); return n < 480 }
        tell("at the first day", ["offset": s.contentOffset.y - top])
        await frames("the scroller, to today") { n in s.contentOffset.y = top + (end() - top) * min(1, Double(n) / 480); return n < 480 }
        await frames("anywhere at once") { n in s.contentOffset.y = top + (end() - top) * Double((n * 7919) % 997) / 997; return n < 480 }
        await frames("resting") { _ in self.count(120) }
        for (name, n) in [("a jump two years back", 600_000), ("a jump to the first day", 12), ("a jump to last week", 1_044_000)] {
            await frames(name) { i in if i == 2 { model.jumps = [long: "$fiveyear-\(n)"] }; return i < 150 }
        }
        s.contentOffset.y = end()
        try? await Task.sleep(for: .milliseconds(600))
        await arriving(s, "messages arriving")
        if let field = Self.field(in: s.window) { field.becomeFirstResponder(); try? await Task.sleep(for: .seconds(1)); await arriving(s, "messages arriving over the keyboard") }
        tell("done", ["memory MB": Self.memory()])
    }
    /// Waits until this many of a chat's pages are as asked, and says how long that took.
    private func until(_ model: AppModel, _ room: String, _ pages: Int, _ what: String, since: Double, _ ok: (Int) -> Bool) async {
        while true {
            let rows = model.session.client?.now({ try $0.pageTable(room: room, below: .max, only: nil) })?.update.changes.first?.rows
            if let rows, rows.map({ ok($0.int(1)) ? 1 : 0 }).reduce(0, +) >= pages { break }
            if CACurrentMediaTime() - since > 400 { return tell(what, ["too long": rows.map { $0.count } ?? 0]) }
            try? await Task.sleep(for: .milliseconds(500))
        }
        tell(what, ["s": ((CACurrentMediaTime() - since) * 10).rounded() / 10, "memory MB": Self.memory()])
    }

    private static func signIn(_ model: AppModel) {
        guard let how = UserDefaults.standard.string(forKey: "signIn")?.split(separator: " ").map(String.init), how.count == 3 else { return }
        Task {
            try? await Task.sleep(for: .seconds(1))
            guard model.session.client == nil else { return }
            do { _ = try await model.session.discover(server: how[0]); try await model.session.signInPassword(user: how[1], password: how[2]) } catch { NSLog("PROOF couldn't sign in: \(error)") }
        }
    }

    private static func field(in v: UIView?) -> UITextView? {
        guard let v else { return nil }
        if let t = v as? UITextView, t.isEditable { return t }
        return v.subviews.lazy.compactMap(field).first
    }

    /// Asks the demo's server for messages, and follows every row that's on screen: each has to go one way, without a jump.
    private func arriving(_ s: UIScrollView, _ name: String) async {
        guard let canvas = s.subviews.first(where: { String(describing: type(of: $0)) == "Canvas" }), let at = UserDefaults.standard.string(forKey: "say").flatMap(URL.init) else { return }
        var was: [ObjectIdentifier: Double] = [:], most = 0.0, back = 0.0, path: [Double] = [], n = 0
        for i in 0..<3 {
            Task { try? await Task.sleep(for: .milliseconds(200 + i * 1200)); var r = URLRequest(url: at); r.httpMethod = "POST"; r.httpBody = Data(#"{"room":"fiveyear","who":"mira","text":"Message \#(i), just now"}"#.utf8); _ = try? await URLSession.shared.data(for: r) }
        }
        await frames(name) { _ in
            let up = s.layer.presentation()?.bounds.minY ?? s.contentOffset.y
            var now: [ObjectIdentifier: Double] = [:], moved: [Double] = []
            for r in canvas.layer.sublayers ?? [] where !r.isHidden {
                guard let p = r.presentation() else { continue }
                let y = p.frame.minY - up
                now[ObjectIdentifier(r)] = y
                if let before = was[ObjectIdentifier(r)] { moved.append(y - before) }
            }
            was = now
            let step = moved.sorted()[safe: moved.count / 2] ?? 0
            most = max(most, abs(step)); back = max(back, step); path.append((step * 10).rounded() / 10); n += 1
            return n < 300
        }
        tell(name + ", rows", ["largest step": most, "largest step back": back, "steps": path.filter { $0 != 0 }.map(\.description).joined(separator: " ")])
    }

    private var counted = 0
    private func count(_ most: Int) -> Bool { counted += 1; if counted >= most { counted = 0; return false }; return true }

    private static func memory() -> Int {
        var info = task_vm_info_data_t(), size = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<natural_t>.size)
        let r = withUnsafeMutablePointer(to: &info) { $0.withMemoryRebound(to: integer_t.self, capacity: Int(size)) { task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &size) } }
        return r == KERN_SUCCESS ? Int(info.phys_footprint / 1_048_576) : 0
    }
    @objc private func tick() { each?() }
}
private extension Array { subscript(safe i: Int) -> Element? { indices.contains(i) ? self[i] : nil } }
#endif
