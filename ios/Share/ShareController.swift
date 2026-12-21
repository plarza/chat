import Intents
import UIKit
import UniformTypeIdentifiers

/// Chat in the share sheet, and the chats it suggests there: leaves what's shared for the app and
/// opens it, where it's in the message, ready to write with and send. The extension never opens the
/// store.
final class ShareController: UIViewController {
    private var started = false

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .systemBackground
        let spinner = UIActivityIndicatorView(style: .medium)
        spinner.center = CGPoint(x: view.bounds.midX, y: view.bounds.midY)
        spinner.autoresizingMask = [.flexibleTopMargin, .flexibleBottomMargin, .flexibleLeftMargin, .flexibleRightMargin]
        view.addSubview(spinner)
        spinner.startAnimating()
    }

    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        guard !started else { return }
        started = true
        Task { await handOver() }
    }

    private func handOver() async {
        guard let context = extensionContext else { return }
        let providers = context.inputItems.compactMap { $0 as? NSExtensionItem }.flatMap { $0.attachments ?? [] }
        var folder: URL?
        do {
            let target = try SharedItems.newFolder()
            folder = target
            var items = SharedItems(room: (context.intent as? INSendMessageIntent)?.conversationIdentifier, text: "", files: [], date: .now)
            var words: [String] = []
            for provider in providers {
                // A link or plain text goes in the message; anything else is a file.
                if provider.hasItemConformingToTypeIdentifier(UTType.url.identifier), !provider.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier),
                   !provider.hasItemConformingToTypeIdentifier(UTType.image.identifier), !provider.hasItemConformingToTypeIdentifier(UTType.movie.identifier) {
                    guard let url = await Self.url(provider) else { throw CocoaError(.fileReadUnknown) }
                    words.append(url.absoluteString)
                } else if provider.canLoadObject(ofClass: String.self), provider.suggestedName == nil,
                          !provider.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier) {
                    guard let text = await Self.text(provider) else { throw CocoaError(.fileReadUnknown) }
                    words.append(text)
                } else {
                    items.files.append(try await Self.file(provider, number: items.files.count + 1, into: target))
                }
            }
            items.text = words.joined(separator: "\n")
            guard !items.text.isEmpty || !items.files.isEmpty else { throw CocoaError(.fileReadUnknown) }
            try items.finish(in: target)
        } catch {
            if let folder { try? FileManager.default.removeItem(at: folder) }
            return fail("Chat couldn’t read what you shared.")
        }
        // If the app can't be opened from here, what's shared waits for it.
        guard await openApp() else { return fail("Open Chat to finish sending.") }
        context.completeRequest(returningItems: nil)
    }

    private func fail(_ message: String) {
        let alert = UIAlertController(title: nil, message: message, preferredStyle: .alert)
        alert.addAction(UIAlertAction(title: "OK", style: .default) { [weak self] _ in self?.extensionContext?.completeRequest(returningItems: nil) })
        present(alert, animated: true)
    }

    /// Extensions have no call for it: the app they run in is up the responder chain.
    private func openApp() async -> Bool {
        var responder: UIResponder? = self
        while let r = responder {
            if let app = r as? UIApplication { return await app.open(SharedItems.url) }
            responder = r.next
        }
        return false
    }

    private static func url(_ provider: NSItemProvider) async -> URL? {
        await withCheckedContinuation { done in _ = provider.loadObject(ofClass: URL.self) { url, _ in done.resume(returning: url) } }
    }

    private static func text(_ provider: NSItemProvider) async -> String? {
        await withCheckedContinuation { done in _ = provider.loadObject(ofClass: String.self) { text, _ in done.resume(returning: text) } }
    }

    /// Copies a file into the folder (never into memory: an extension has little), and says its name.
    private static func file(_ provider: NSItemProvider, number: Int, into folder: URL) async throws -> String {
        let types = provider.registeredTypeIdentifiers
        // The file's own type, rather than the link to it some apps list first.
        let type = types.first { UTType($0).map { $0.conforms(to: .data) && !$0.conforms(to: .url) } ?? false } ?? types.first ?? UTType.data.identifier
        let suggested = provider.suggestedName
        // A screenshot not saved yet is only an image in memory, with no file behind it.
        if let name = try? await copy(provider, type, suggested, number, folder) { return name }
        guard provider.canLoadObject(ofClass: UIImage.self) else { throw CocoaError(.fileReadUnknown) }
        let data: Data? = await withCheckedContinuation { done in
            _ = provider.loadObject(ofClass: UIImage.self) { image, _ in done.resume(returning: (image as? UIImage)?.pngData()) }
        }
        guard let data else { throw CocoaError(.fileReadUnknown) }
        let name = "\(number)-photo.png"
        try data.write(to: folder.appending(path: name))
        return name
    }

    private static func copy(_ provider: NSItemProvider, _ type: String, _ suggested: String?, _ number: Int, _ folder: URL) async throws -> String {
        try await withCheckedThrowingContinuation { done in
            _ = provider.loadFileRepresentation(forTypeIdentifier: type) { @Sendable url, error in
                guard let url else { return done.resume(throwing: error ?? CocoaError(.fileReadUnknown)) }
                do {
                    var name = suggested ?? url.lastPathComponent
                    if (name as NSString).pathExtension.isEmpty, !url.pathExtension.isEmpty { name += ".\(url.pathExtension)" }
                    // Numbered: two can have the same name.
                    name = "\(number)-" + name.replacingOccurrences(of: "/", with: "-")
                    try FileManager.default.copyItem(at: url, to: folder.appending(path: name))
                    done.resume(returning: name)
                } catch { done.resume(throwing: error) }
            }
        }
    }
}
