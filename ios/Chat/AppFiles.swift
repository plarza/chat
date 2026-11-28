import UniformTypeIdentifiers
import WebKit

/// Serves the bundled web app (`web/` in the bundle) at `network.aza.chat://app/`.
///
/// A custom scheme rather than a loopback server: nothing listens on a port, it can't be
/// suspended out from under the page, and the origin never changes, so IndexedDB (the SDK's
/// state, crypto store and event cache) is always found again. Every path that isn't a file
/// is the SPA's `index.html`.
final class AppFiles: NSObject, WKURLSchemeHandler {
    static let scheme = "network.aza.chat"
    static let origin = URL(string: "\(scheme)://app/")!

    private let root = Bundle.main.resourceURL!.appending(path: "web", directoryHint: .isDirectory)

    func webView(_ webView: WKWebView, start task: any WKURLSchemeTask) {
        guard let url = task.request.url else { return task.didFailWithError(URLError(.badURL)) }
        let path = url.path(percentEncoded: false)
        var file = root.appending(path: path.hasPrefix("/") ? String(path.dropFirst()) : path)
        var isDir: ObjCBool = false
        if !FileManager.default.fileExists(atPath: file.path, isDirectory: &isDir) || isDir.boolValue {
            file = root.appending(path: "index.html")
        }
        do {
            // Mapped, not read: the SDK's wasm is ~50 MB and only its pages that are touched load.
            let data = try Data(contentsOf: file, options: .alwaysMapped)
            let type = Self.mimeType(file.pathExtension)
            let headers = [
                "Content-Type": type,
                "Content-Length": String(data.count),
                // Hashed bundles never change; everything else is checked each time (it's local).
                "Cache-Control": path.hasPrefix("/_app/immutable/") ? "max-age=31536000, immutable" : "no-cache",
                "Access-Control-Allow-Origin": "*",
            ]
            let response = HTTPURLResponse(url: url, statusCode: 200, httpVersion: "HTTP/1.1", headerFields: headers)!
            task.didReceive(response)
            task.didReceive(data)
            task.didFinish()
        } catch {
            task.didFailWithError(error)
        }
    }

    func webView(_ webView: WKWebView, stop task: any WKURLSchemeTask) {}

    static func mimeType(_ ext: String) -> String {
        switch ext.lowercased() {
        case "html": "text/html"
        case "js", "mjs": "text/javascript"
        case "css": "text/css"
        case "wasm": "application/wasm"
        case "json", "map": "application/json"
        case "webmanifest": "application/manifest+json"
        case "svg": "image/svg+xml"
        case "woff2": "font/woff2"
        default: UTType(filenameExtension: ext)?.preferredMIMEType ?? "application/octet-stream"
        }
    }
}
