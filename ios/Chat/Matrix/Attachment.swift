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
    /// A video's frame.
    var thumb: Thumb?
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
    /// A video's file, which is made AV1 from the moment it's picked (VideoEncoding).
    var source: URL?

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
    func ready(bridged: Bool) -> Attachment {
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
        return out
    }

    /// As it goes, for a video: made AV1, unless the original's asked for or the chat is bridged
    /// (WhatsApp and the like can't play it). As it was picked if making it fails.
    func readyVideo(bridged: Bool) async -> Attachment {
        guard kind == .video, !sendOriginal, !bridged, let made = await Videos.shared.made(id),
              let data = try? Data(contentsOf: made.url, options: .mappedIfSafe), data.count < self.data.count else { return self }
        var out = self
        out.data = data
        out.mimetype = "video/mp4"
        out.filename = Self.named(filename, "mp4")
        out.size = CGSize(width: made.width, height: made.height)
        return out
    }

    /// A file, as the kind it is.
    @concurrent static func file(_ url: URL, filename: String? = nil) async -> Attachment? {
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
            // A copy of its own: a picker's file can be gone (or out of reach) by the time it's made AV1.
            let copy = FileManager.default.temporaryDirectory.appending(path: "\(UUID().uuidString).\((name as NSString).pathExtension)")
            let own = (try? FileManager.default.copyItem(at: url, to: copy)) != nil ? copy : url
            out.source = own
            Videos.shared.start(out.id, own)
            let asset = AVURLAsset(url: own)
            out.duration = try? await asset.load(.duration).seconds
            let frames = AVAssetImageGenerator(asset: asset)
            frames.appliesPreferredTrackTransform = true
            if let frame = try? await frames.image(at: .zero).image {
                let image = UIImage(cgImage: frame)
                out.size = image.size
                if let jpeg = image.jpegData(compressionQuality: 0.9).flatMap({ ImageData.jpeg($0, maxSide: 800) }) { out.thumb = Thumb(data: jpeg.data, size: jpeg.size) }
                out.preview = await image.byPreparingThumbnail(ofSize: fill(image.size))
            }
        }
        if out.duration?.isFinite == false { out.duration = nil }
        return out
    }

    private static func named(_ name: String, _ ext: String) -> String { (name as NSString).deletingPathExtension + "." + ext }

    /// Big enough to fill the composer's tile.
    private static func fill(_ size: CGSize) -> CGSize {
        let scale = min(1, 216 / max(1, min(size.width, size.height)))
        return CGSize(width: max(1, size.width * scale), height: max(1, size.height * scale))
    }
}

/// Videos being made AV1, by the attachment they're for: started when picked, awaited when sent.
actor Videos {
    static let shared = Videos()
    private var tasks: [UUID: Task<VideoEncoding.Made?, Never>] = [:]

    nonisolated func start(_ id: UUID, _ url: URL) {
        Task { await begin(id, url) }
    }

    private func begin(_ id: UUID, _ url: URL) {
        guard tasks[id] == nil else { return }
        tasks[id] = Task.detached(priority: .utility) {
            do { return try await VideoEncoding.av1(url) } catch {
                log.error("AV1 failed: \(String(describing: error), privacy: .public)")
                return nil
            }
        }
    }

    func made(_ id: UUID) async -> VideoEncoding.Made? {
        await tasks[id]?.value
    }
}

/// A video from the photo library, as a file of its own.
struct Movie: Transferable {
    let url: URL
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .movie) { SentTransferredFile($0.url) } importing: { received in
            let copy = FileManager.default.temporaryDirectory.appending(path: "\(UUID().uuidString).\(received.file.pathExtension.isEmpty ? "mov" : received.file.pathExtension)")
            try FileManager.default.copyItem(at: received.file, to: copy)
            return Movie(url: copy)
        }
    }
}
