#if DEBUG
import WebKit

/// Debug builds only: the page's console goes to `Documents/console.log`, and a script written to
/// `Documents/eval.js` is run in the page (as an async function body) with its result written
/// to `Documents/eval.out`. Drives the app from a Mac without Web Inspector.
enum DebugHarness {
    static let docs = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]

    static let consoleScript = """
    (() => {
      for (const level of ['log', 'info', 'warn', 'error']) {
        const orig = console[level];
        console[level] = (...args) => {
          try { window.webkit.messageHandlers.debug.postMessage(level + ' ' + args.map((a) => a instanceof Error ? a.stack || a.message : typeof a === 'object' ? JSON.stringify(a) : String(a)).join(' ')); } catch {}
          orig.apply(console, args);
        };
      }
      addEventListener('error', (e) => console.error('uncaught', e.message, e.filename + ':' + e.lineno));
      addEventListener('unhandledrejection', (e) => console.error('unhandled', e.reason?.stack || String(e.reason)));
    })();
    """

    final class Logger: NSObject, WKScriptMessageHandler {
        func userContentController(_ c: WKUserContentController, didReceive message: WKScriptMessage) {
            append("\(Date().formatted(.iso8601.time(includingFractionalSeconds: true))) \(message.body)\n")
        }
    }

    static func append(_ line: String) {
        let url = docs.appending(path: "console.log")
        if let h = try? FileHandle(forWritingTo: url) {
            h.seekToEndOfFile()
            h.write(Data(line.utf8))
            try? h.close()
        } else {
            try? Data(line.utf8).write(to: url)
        }
    }

    static func install(_ config: WKWebViewConfiguration) {
        try? FileManager.default.removeItem(at: docs.appending(path: "console.log"))
        config.userContentController.addUserScript(WKUserScript(source: consoleScript, injectionTime: .atDocumentStart, forMainFrameOnly: true))
        config.userContentController.add(Logger(), name: "debug")
    }

    static func poll(_ webView: WKWebView) {
        Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { _ in
            MainActor.assumeIsolated {
                let input = docs.appending(path: "eval.js")
                guard let js = try? String(contentsOf: input, encoding: .utf8) else { return }
                try? FileManager.default.removeItem(at: input)
                Task { @MainActor in
                    let out: String
                    do {
                        let value = try await webView.callAsyncJavaScript(js, contentWorld: .page)
                        out = "ok " + String(describing: value ?? "undefined")
                    } catch {
                        out = "error \(error)"
                    }
                    try? Data(out.utf8).write(to: docs.appending(path: "eval.out"))
                }
            }
        }
    }
}
#endif
