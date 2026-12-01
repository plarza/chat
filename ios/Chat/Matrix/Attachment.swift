import AVFoundation
import Foundation
import UIKit
import UniformTypeIdentifiers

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

    /// A picture: at most 2560 a side, as a JPEG. A GIF stays as it is, so it keeps moving.
    @concurrent static func image(_ data: Data, filename: String = "photo.jpg") async -> Attachment? {
        guard let image = UIImage(data: data) else { return nil }
        let preview = await image.byPreparingThumbnail(ofSize: fill(image.size))
        if data.starts(with: Data("GIF8".utf8)) {
            let pixels = CGSize(width: image.size.width * image.scale, height: image.size.height * image.scale)
            return Attachment(kind: .image, data: data, filename: named(filename, "gif"), mimetype: "image/gif", size: pixels, preview: preview)
        }
        guard let jpeg = ImageData.jpeg(data, maxSide: 2560) else { return nil }
        return Attachment(kind: .image, data: jpeg.data, filename: named(filename, "jpg"), mimetype: "image/jpeg", size: jpeg.size, preview: preview)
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
            let asset = AVURLAsset(url: url)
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
