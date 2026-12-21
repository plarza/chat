import ImageIO
import SwiftUI
import UIKit

/// A moving picture (GIF, animated WebP or PNG), played by ImageIO while it's on screen. With
/// Reduce Motion on it holds its first frame.
struct AnimatedImage: UIViewRepresentable {
    let data: Data
    var fill = true

    func makeUIView(context: Context) -> Player { Player() }

    func updateUIView(_ view: Player, context: Context) {
        view.imageView.contentMode = fill ? .scaleAspectFill : .scaleAspectFit
        view.data = data
    }

    func sizeThatFits(_ proposal: ProposedViewSize, uiView: Player, context: Context) -> CGSize? {
        proposal.replacingUnspecifiedDimensions()
    }

    final class Player: UIView {
        let imageView = UIImageView()
        /// Which playing the frames belong to: a new file or leaving the screen ends the last one.
        private var run = UUID()

        var data: Data? {
            didSet { if data != oldValue { restart() } }
        }

        override init(frame: CGRect) {
            super.init(frame: frame)
            clipsToBounds = true
            imageView.clipsToBounds = true
            imageView.frame = bounds
            imageView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
            addSubview(imageView)
            NotificationCenter.default.addObserver(self, selector: #selector(restart), name: UIAccessibility.reduceMotionStatusDidChangeNotification, object: nil)
        }

        required init?(coder: NSCoder) { fatalError() }

        override var intrinsicContentSize: CGSize { CGSize(width: UIView.noIntrinsicMetric, height: UIView.noIntrinsicMetric) }

        override func didMoveToWindow() {
            super.didMoveToWindow()
            restart()
        }

        @objc private func restart() {
            let current = UUID()
            run = current
            guard let data else { imageView.image = nil; return }
            guard window != nil, !UIAccessibility.isReduceMotionEnabled else {
                if imageView.image == nil || UIAccessibility.isReduceMotionEnabled { imageView.image = UIImage(data: data) }
                return
            }
            // ImageIO calls back on the main queue, a frame at a time.
            CGAnimateImageDataWithBlock(data as CFData, nil) { [weak self] _, frame, stop in
                let playing = MainActor.assumeIsolated { () -> Bool in
                    guard let self, self.run == current else { return false }
                    self.imageView.image = UIImage(cgImage: frame)
                    return true
                }
                if !playing { stop.pointee = true }
            }
        }
    }
}

extension Media {
    // NSCache is thread-safe.
    nonisolated(unsafe) private static let originals: NSCache<NSString, NSData> = {
        let c = NSCache<NSString, NSData>()
        c.totalCostLimit = 48 * 1024 * 1024
        return c
    }()

    func cachedOriginal(json: String) -> Data? { Self.originals.object(forKey: json as NSString) as Data? }

    /// The whole file of a moving picture: a thumbnail would hold only its first frame.
    func original(json: String) async -> Data? {
        if let hit = cachedOriginal(json: json) { return hit }
        await awake()
        guard let client, let data = await Self.patiently({ try await client.media(json).data }) else { return nil }
        Self.originals.setObject(data as NSData, forKey: json as NSString, cost: data.count)
        return data
    }
}

/// A message's moving picture, once its file is here; until then, nothing over the still below it.
struct AnimatedMedia: View {
    let json: String
    @State private var data: Data?

    init(json: String) {
        self.json = json
        _data = State(initialValue: Media.shared.cachedOriginal(json: json))
    }

    var body: some View {
        ZStack {
            if let data { AnimatedImage(data: data) }
        }
        .task(id: json) {
            if data == nil, let loaded = await Media.shared.original(json: json), !Task.isCancelled { data = loaded }
        }
    }
}

/// A GIF from Klipy, in the picker.
struct RemoteGif<Placeholder: View>: View {
    let url: URL
    var fill = true
    @ViewBuilder var placeholder: () -> Placeholder
    @State private var data: Data?

    init(url: URL, fill: Bool = true, @ViewBuilder placeholder: @escaping () -> Placeholder) {
        self.url = url
        self.fill = fill
        self.placeholder = placeholder
        _data = State(initialValue: Gifs.cached(url))
    }

    var body: some View {
        ZStack {
            if let data { AnimatedImage(data: data, fill: fill) } else { placeholder() }
        }
        .task(id: url) {
            data = Gifs.cached(url)
            if data == nil, let loaded = try? await Gifs.data(url), !Task.isCancelled { data = loaded }
        }
    }
}
