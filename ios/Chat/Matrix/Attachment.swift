import AVFoundation
import Foundation
import ImageIO
import UIKit
import UniformTypeIdentifiers
import CoreTransferable
import os

nonisolated private let log = Logger(subsystem: "network.aza.chat", category: "video")

/// A photo, video or file in the message you're writing, ready to send.
nonisolated struct Attachment: Identifiable, Sendable {
    enum Kind: Sendable { case image, video, audio, file }
    struct Thumb: Sendable { var data: Data; var size: CGSize }

    let id = UUID()
    var kind: Kind
    var data: Data
    var filename: String
    var mimetype: String
    var size: CGSize?
    var duration: TimeInterval?
    /// A photo made small, or a video's frame.
    var thumb: Thumb?
    /// A blur of it, shown until the thumbnail is there.
    var blurhash: String?
    /// What the composer shows.
    var preview: UIImage?

    /// A picture as it was picked, with what it says about itself, beside the small one above.
    struct Original: Sendable {
        var data: Data
        var filename: String
        var mimetype: String
        var size: CGSize
        var metadata: ImageEncoding.Metadata
    }
    var original: Original?
    /// The picture goes as it was picked, not made small (AVIF, at most 2560 a side, without its metadata).
    var sendOriginal = false
    /// The original goes without its metadata (EXIF, location, XMP): only the bytes about it change.
    var strip = false
    /// Keeps the picker's file available for conversion after its scope closes.
    var source: Movie?
    private var compatibleMP4 = false

    /// A picture: at most 2560 a side, as AVIF, without its metadata; the original is kept to go
    /// instead, if it's asked for. A GIF stays as it is, so it keeps moving.
    @concurrent static func image(_ data: Data, filename: String = "photo.jpg") async -> Attachment? {
        guard let image = UIImage(data: data) else { return nil }
        let preview = await image.byPreparingThumbnail(ofSize: fill(image.size))
        let pixels = CGSize(width: image.size.width * image.scale, height: image.size.height * image.scale)
        let source = CGImageSourceCreateWithData(data as CFData, nil).flatMap { CGImageSourceGetType($0) as String? }.flatMap { UTType($0) }
        let original = Original(data: data, filename: filename, mimetype: source?.preferredMIMEType ?? "image/jpeg", size: pixels, metadata: ImageEncoding.metadata(data))
        guard ImageEncoding.compressible(data), let small = ImageEncoding.encode(data, maxSide: ImageEncoding.photoSide) else {
            var out = Attachment(kind: .image, data: data, filename: filename, mimetype: original.mimetype, size: pixels, preview: preview)
            out.original = original
            out.sendOriginal = true
            return out
        }
        var out = Attachment(kind: .image, data: small.data, filename: named(filename, small.format.ext), mimetype: small.format.mimetype, size: small.size, preview: preview)
        out.original = original
        return out
    }

    /// Whether the original's metadata can be taken out without drawing it again.
    var canStrip: Bool { original.map { ImageEncoding.strip($0.data) != nil } ?? false }

    /// As it goes: the original (stripped, if asked), or the small one, as JPEG in a bridged chat
    /// (WhatsApp and the like take nothing else).
    @concurrent func ready(bridged: Bool, uploadLimit: Int?) async -> Attachment {
        if kind == .video {
            return await readyVideo(bridged: bridged, uploadLimit: uploadLimit)
        }
        guard kind == .image, let original else { return self }
        var out = self
        if sendOriginal {
            out.data = strip ? ImageEncoding.strip(original.data) ?? original.data : original.data
            out.filename = original.filename
            out.mimetype = original.mimetype
            out.size = original.size
        } else if bridged, mimetype == ImageEncoding.Format.avif.mimetype, let jpeg = ImageEncoding.encode(original.data, maxSide: ImageEncoding.photoSide, format: .jpeg) {
            out.data = jpeg.data
            out.filename = Self.named(original.filename, jpeg.format.ext)
            out.mimetype = jpeg.format.mimetype
            out.size = jpeg.size
        }
        let small = ImageEncoding.thumbnail(original.data)
        out.thumb = small.jpeg.map { Thumb(data: $0.data, size: $0.size) }
        out.blurhash = small.blurhash
        return out
    }

    /// Compatible MP4s can be uploaded unchanged. Defer any encoding until Send, when
    /// the destination and its upload limit are known. A discarded draft costs no encode.
    private func readyVideo(bridged: Bool, uploadLimit: Int?) async -> Attachment {
        guard !sendOriginal, !bridged, let source,
              !compatibleMP4 || data.count > (uploadLimit ?? 100 * 1024 * 1024) else { return self }
        let made: VideoEncoding.Made
        do { made = try await VideoEncoding.av1(source.url) }
        catch {
            log.error("AV1 failed: \(String(describing: error), privacy: .public)")
            return self
        }
        defer { try? FileManager.default.removeItem(at: made.url) }
        guard let data = try? Data(contentsOf: made.url, options: .mappedIfSafe),
              !data.isEmpty, data.count < self.data.count else { return self }
        var out = self
        out.data = data
        out.mimetype = "video/mp4"
        out.filename = Self.named(filename, "mp4")
        out.size = CGSize(width: made.width, height: made.height)
        return out
    }

    /// A file, as the kind it is.
    @concurrent static func file(_ url: URL, filename: String? = nil, movie: Movie? = nil) async -> Attachment? {
        let name = filename ?? url.lastPathComponent
        let type = UTType(filenameExtension: (name as NSString).pathExtension)
        // Mapped, not read: a video can be bigger than memory has room for. The mapping outlives the file.
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe) else { return nil }
        // SVG and the like, which UIImage can't draw, go as files.
        if type?.conforms(to: .image) == true, let image = await image(data, filename: name) { return image }
        var out = Attachment(kind: .file, data: data, filename: name, mimetype: type?.preferredMIMEType ?? "application/octet-stream")
        if type?.conforms(to: .audio) == true {
            out.kind = .audio
            out.duration = try? await AVURLAsset(url: url).load(.duration).seconds
        } else if type?.conforms(to: .movie) == true {
            out.kind = .video
            // Photos already handed us an owned copy. A file from Files or Share
            // needs its own lifetime, even after the provider releases the URL.
            out.source = movie ?? (try? Movie(copying: url))
            let asset = AVURLAsset(url: out.source?.url ?? url)
            out.duration = try? await asset.load(.duration).seconds
            if let video = try? await asset.loadTracks(withMediaType: .video).first {
                if let (natural, transform) = try? await video.load(.naturalSize, .preferredTransform) {
                    let size = CGRect(origin: .zero, size: natural).applying(transform).size
                    if size.width > 0, size.height > 0 { out.size = size }
                }
                if type == .mpeg4Movie {
                    out.compatibleMP4 = await isCompatible(asset, video: video)
                }
            }
            // Decode to thumbnail size and encode the frame once, retaining the
            // original display dimensions above for the timeline.
            let frames = AVAssetImageGenerator(asset: asset)
            frames.appliesPreferredTrackTransform = true
            frames.maximumSize = CGSize(width: 800, height: 800)
            if let frame = try? await frames.image(at: .zero).image {
                let image = UIImage(cgImage: frame)
                if out.size == nil { out.size = image.size }
                if let jpeg = image.jpegData(compressionQuality: 0.85) { out.thumb = Thumb(data: jpeg, size: image.size) }
                out.preview = await image.byPreparingThumbnail(ofSize: fill(image.size))
            }
        }
        if out.duration?.isFinite == false { out.duration = nil }
        return out
    }

    private static func isCompatible(_ asset: AVAsset, video: AVAssetTrack) async -> Bool {
        guard let format = try? await video.load(.formatDescriptions).first, format.mediaSubType == .h264,
              let audio = try? await asset.loadTracks(withMediaType: .audio) else { return false }
        guard let track = audio.first else { return true }
        return (try? await track.load(.formatDescriptions).first?.mediaSubType.rawValue) == kAudioFormatMPEG4AAC
    }

    private static func named(_ name: String, _ ext: String) -> String { (name as NSString).deletingPathExtension + "." + ext }

    /// Big enough to fill the composer's tile.
    private static func fill(_ size: CGSize) -> CGSize {
        let scale = min(1, 216 / max(1, min(size.width, size.height)))
        return CGSize(width: max(1, size.width * scale), height: max(1, size.height * scale))
    }
}

/// A video borrowed from a picker or the share extension, owned for the life of the draft.
nonisolated final class Movie: Transferable {
    let url: URL

    init(copying source: URL) throws {
        let ext = source.pathExtension.isEmpty ? "mov" : source.pathExtension
        url = FileManager.default.temporaryDirectory.appending(path: "\(UUID().uuidString).\(ext)")
        try FileManager.default.copyItem(at: source, to: url)
    }

    deinit { try? FileManager.default.removeItem(at: url) }

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .movie) { SentTransferredFile($0.url) } importing: { received in
            try Movie(copying: received.file)
        }
    }
}
