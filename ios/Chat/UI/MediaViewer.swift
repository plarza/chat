import AVKit
import Photos
import SwiftUI

/// A photo or video from a message, as the viewer shows it.
nonisolated struct MediaItem: Identifiable, Hashable, Sendable {
    let id: String
    let media: MediaRef
    let thumb: MediaRef?
    let video: Bool
    let caption: String?
    let filename: String
    let sender: String
    let date: Date
    /// What the bubble shows, so the viewer opens on it at once.
    let preview: String

    static func from(_ e: TEvent, id: String) -> MediaItem? {
        switch e.content {
        case .image(let media, let thumb, let caption, let filename), .video(let media, let thumb, let caption, let filename):
            let video = if case .video = e.content { true } else { false }
            return MediaItem(id: id, media: media, thumb: thumb, video: video, caption: caption?.body, filename: filename,
                             sender: e.displayName, date: e.date, preview: Media.key(mxc: nil, json: (thumb ?? media).json, size: MessageRow.mediaSize(media: media, thumb: thumb).longest))
        default: return nil
        }
    }
}

/// Only the selected page owns a full-size download. The actions menu and
/// player receive the same value, so switching pages cannot share stale media.
private enum ViewerContent {
    case photo(UIImage)
    case movie(MediaFile, AVPlayer)
    case failed
}

/// Photos and videos full screen, swiping between every one in the chat: pinch or double-tap to
/// zoom, tap for the controls, drag down to close.
struct MediaViewer: View {
    let items: [MediaItem]
    @State var current: String
    @Environment(\.dismiss) private var dismiss
    @State private var chrome = true
    @State private var zoomed = false
    @State private var selected: (id: String, content: ViewerContent)?
    @State private var retry: Load?

    private var content: ViewerContent? {
        selected?.id == current ? selected?.content : nil
    }
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        let item = items.first { $0.id == current }
        TabView(selection: $current) {
            ForEach(items) { i in
                MediaPage(item: i, content: i.id == current ? content : nil,
                          chrome: $chrome, zoomed: i.id == current ? $zoomed : .constant(false)) {
                    retry = Load(id: i.id, request: UUID())
                }
                .tag(i.id)
            }
        }
        .tabViewStyle(.page(indexDisplayMode: .never))
        .background(.black)
        .ignoresSafeArea()
        .overlay(alignment: .top) { if chrome, let item { topBar(item).transition(chromeTransition(edge: -1)) } }
        .overlay(alignment: .bottom) {
            if chrome, let caption = item?.caption, !caption.isEmpty {
                Text(caption).font(.ui(size: 15)).foregroundStyle(.white).lineLimit(4)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, Spacing.margin).padding(.top, 16).padding(.bottom, 12)
                    .background(LinearGradient(colors: [.clear, .black.opacity(0.6)], startPoint: .top, endPoint: .bottom).ignoresSafeArea())
                    .transition(chromeTransition(edge: 1))
            }
        }
        .statusBarHidden(!chrome)
        .animation(.easeOut(duration: 0.22), value: chrome)
        .preferredColorScheme(.dark)
        .toasts()
        .onChange(of: current) { _, _ in
            retry = nil
            zoomed = false
            Haptics.selection()
        }
        .task(id: Load(id: current, request: retry?.id == current ? retry?.request : nil)) {
            let reload = retry?.id == current
            if case .movie(_, let player) = selected?.content { player.pause() }
            selected = nil
            guard let item else { return }
            let result: ViewerContent
            if item.video {
                if let file = await Media.shared.file(json: item.media.json, filename: item.filename, mimetype: "video/mp4", reload: reload) {
                    let asset = AVURLAsset(url: file.url)
                    if (try? await asset.load(.isPlayable)) == true {
                        result = .movie(file, AVPlayer(playerItem: AVPlayerItem(asset: asset)))
                    } else { result = .failed }
                } else { result = .failed }
            } else if let image = await Media.shared.image(json: item.media.json, size: nil, reload: reload) {
                result = .photo(image)
            } else { result = .failed }
            guard !Task.isCancelled, current == item.id else { return }
            selected = (item.id, result)
        }
    }

    private struct Load: Hashable {
        let id: String
        let request: UUID?
    }

    /// The controls drift a little toward their edge as they fade, rather than only blinking out.
    private func chromeTransition(edge: CGFloat) -> AnyTransition {
        reduceMotion ? .opacity : .opacity.combined(with: .offset(y: 12 * edge))
    }

    private func topBar(_ item: MediaItem) -> some View {
        HStack(spacing: 12) {
            Button { dismiss() } label: {
                Image(icon: "chevron-down").font(.system(size: 17, weight: .semibold))
                    .frame(width: 44, height: 44).contentShape(.circle)
            }
            .glassEffect(.regular.interactive(), in: .circle)
            .accessibilityLabel("Close")
            VStack(spacing: 1) {
                Text(item.sender).font(.ui(size: 15, weight: .semibold)).lineLimit(1)
                // Where you are among the chat's photos goes under the date, so the title stays centred.
                let place = items.firstIndex(of: item).flatMap { i in items.count > 1 ? " · \(i + 1) of \(items.count)" : nil } ?? ""
                // This year's photos leave the year out, so the line stays short enough for the count.
                let thisYear = Calendar.current.isDate(item.date, equalTo: .now, toGranularity: .year)
                let when = thisYear ? item.date.formatted(.dateTime.day().month(.abbreviated).hour().minute())
                    : item.date.formatted(date: .abbreviated, time: .shortened)
                Text(when + place).font(.ui(size: 12).monospacedDigit()).opacity(0.7).lineLimit(1)
            }
            .frame(maxWidth: .infinity)
            MediaActions(item: item, content: content).id(item.id)
        }
        .foregroundStyle(.white)
        .padding(.horizontal, Spacing.margin)
        .padding(.top, 4)
        .background(LinearGradient(colors: [.black.opacity(0.55), .clear], startPoint: .top, endPoint: .bottom).ignoresSafeArea().padding(.bottom, -30))
    }
}

/// Share, save and copy, once the full file is here.
private struct MediaActions: View {
    let item: MediaItem
    let content: ViewerContent?

    var body: some View {
        Menu {
            switch content {
            case .photo(let image):
                ShareLink(item: Image(uiImage: image), preview: SharePreview(item.filename, image: Image(uiImage: image))) { Label("Share", icon: "share") }
                Button("Save to Photos", icon: "download") { PhotoLibrary.save(image) }
                Button("Copy", icon: "copy") { UIPasteboard.general.image = image; Haptics.tap(); toast("Copied") }
            case .movie(let file, _):
                Button("Save to Photos", icon: "download") { PhotoLibrary.saveVideo(file) }
            default: EmptyView()
            }
        } label: {
            Image(icon: "ellipsis").font(.system(size: 17, weight: .semibold))
                .frame(width: 44, height: 44).contentShape(.circle)
        }
        .glassEffect(.regular.interactive(), in: .circle)
        .accessibilityLabel("More")
        .disabled(!ready)
    }

    private var ready: Bool {
        switch content {
        case .movie, .photo: true
        default: false
        }
    }
}

/// Photos and videos into the photo library: from the viewer, or straight from a message's menu.
enum PhotoLibrary {
    static func save(_ image: UIImage) {
        PHPhotoLibrary.requestAuthorization(for: .addOnly) { status in
            guard status == .authorized || status == .limited else {
                Task { @MainActor in toast("Allow Chat to add to Photos in Settings", danger: true) }
                return
            }
            PHPhotoLibrary.shared().performChanges({ PHAssetChangeRequest.creationRequestForAsset(from: image) }) { ok, _ in
                Task { @MainActor in ok ? (Haptics.success(), toast("Saved")) : (Haptics.error(), toast("Couldn’t save", danger: true)) }
            }
        }
    }

    /// The full picture, fetched if it isn't here yet.
    static func save(json: String) async {
        guard let image = await Media.shared.image(json: json, size: nil) else { return toast("Couldn’t download the photo", danger: true) }
        save(image)
    }

    static func copy(json: String) async {
        guard let image = await Media.shared.image(json: json, size: nil) else { return toast("Couldn’t download the photo", danger: true) }
        UIPasteboard.general.image = image
        Haptics.tap()
        toast("Copied")
    }

    static func saveVideo(json: String, filename: String) async {
        toast("Saving…")
        guard let file = await Media.shared.file(json: json, filename: filename, mimetype: "video/mp4") else {
            toast("Couldn’t download the video", danger: true)
            return
        }
        saveVideo(file)
    }

    static func saveVideo(_ file: MediaFile) {
        let url = file.url
        guard UIVideoAtPathIsCompatibleWithSavedPhotosAlbum(file.url.path(percentEncoded: false)) else {
            toast("Couldn’t save this video", danger: true)
            return
        }
        PHPhotoLibrary.requestAuthorization(for: .addOnly) { status in
            guard status == .authorized || status == .limited else {
                Task { @MainActor in toast("Allow Chat to add to Photos in Settings", danger: true) }
                return
            }
            PHPhotoLibrary.shared().performChanges({ _ = PHAssetChangeRequest.creationRequestForAssetFromVideo(atFileURL: url) }) { ok, _ in
                _ = file
                Task { @MainActor in ok ? (Haptics.success(), toast("Saved")) : (Haptics.error(), toast("Couldn’t save", danger: true)) }
            }
        }
    }
}

/// One photo (zoomable) or video in the viewer.
private struct MediaPage: View {
    let item: MediaItem
    let content: ViewerContent?
    @Binding var chrome: Bool
    @Binding var zoomed: Bool
    let retry: () -> Void

    var body: some View {
        switch content {
        case .movie(_, let player):
            VideoPlayer(player: player)
                .onAppear { player.play() }
                .onDisappear { player.pause() }
        case .photo(let image):
            ZoomableImage(image: image, zoomed: $zoomed) { chrome.toggle() }
        default:
            ZStack {
                ZoomableImage(image: Media.shared.cached(item.preview), zoomed: $zoomed) { chrome.toggle() }
                if case .failed = content {
                    Button("Retry", action: retry).buttonStyle(.glass)
                } else {
                    ProgressView().tint(.white).controlSize(.large)
                }
            }
        }
    }
}

/// UIKit's zooming: pinch and pan with the system's feel, double-tap to zoom where you tapped.
struct ZoomableImage: UIViewRepresentable {
    let image: UIImage?
    @Binding var zoomed: Bool
    var onTap: () -> Void

    func makeUIView(context: Context) -> ZoomView { ZoomView() }

    func updateUIView(_ view: ZoomView, context: Context) {
        view.set(image)
        view.onTap = onTap
        view.onZoom = { z in if zoomed != z { zoomed = z } }
        if !zoomed, view.zoomScale > 1 { view.setZoomScale(1, animated: true) }
    }
}

final class ZoomView: UIScrollView, UIScrollViewDelegate {
    private let imageView = UIImageView()
    var onTap: () -> Void = {}
    var onZoom: (Bool) -> Void = { _ in }

    override init(frame: CGRect) {
        super.init(frame: frame)
        delegate = self
        showsVerticalScrollIndicator = false
        showsHorizontalScrollIndicator = false
        contentInsetAdjustmentBehavior = .never
        decelerationRate = .fast
        maximumZoomScale = 5
        bouncesZoom = true
        isScrollEnabled = false
        imageView.contentMode = .scaleAspectFit
        imageView.isUserInteractionEnabled = true
        addSubview(imageView)
        let double = UITapGestureRecognizer(target: self, action: #selector(doubleTap(_:)))
        double.numberOfTapsRequired = 2
        addGestureRecognizer(double)
        let single = UITapGestureRecognizer(target: self, action: #selector(singleTap))
        single.require(toFail: double)
        addGestureRecognizer(single)
    }

    required init?(coder: NSCoder) { fatalError() }

    func set(_ image: UIImage?) {
        guard image !== imageView.image else { return }
        imageView.image = image
        setNeedsLayout()
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        guard let image = imageView.image, bounds.width > 0, image.size.width > 0 else { return }
        if zoomScale <= minimumZoomScale + 0.001 {
            let fit = AVMakeRect(aspectRatio: image.size, insideRect: CGRect(origin: .zero, size: bounds.size)).size
            if imageView.frame.size != fit {
                imageView.frame = CGRect(origin: .zero, size: fit)
                contentSize = fit
            }
        }
        center()
    }

    private func center() {
        let dx = max(0, (bounds.width - contentSize.width) / 2)
        let dy = max(0, (bounds.height - contentSize.height) / 2)
        contentInset = UIEdgeInsets(top: dy, left: dx, bottom: dy, right: dx)
    }

    func viewForZooming(in scrollView: UIScrollView) -> UIView? { imageView }

    func scrollViewDidZoom(_ scrollView: UIScrollView) {
        center()
        let z = zoomScale > minimumZoomScale + 0.01
        isScrollEnabled = z
        onZoom(z)
    }

    @objc private func singleTap() { onTap() }

    @objc private func doubleTap(_ g: UITapGestureRecognizer) {
        if zoomScale > minimumZoomScale + 0.01 {
            setZoomScale(minimumZoomScale, animated: true)
        } else {
            let p = g.location(in: imageView)
            let scale: CGFloat = 2.5
            let size = CGSize(width: bounds.width / scale, height: bounds.height / scale)
            zoom(to: CGRect(x: p.x - size.width / 2, y: p.y - size.height / 2, width: size.width, height: size.height), animated: true)
        }
        Haptics.tap()
    }
}
