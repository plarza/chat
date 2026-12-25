import ChatEngine
import CoreGraphics
import Foundation
import ImageIO
import UniformTypeIdentifiers

/// Pictures before they're sent, as the web app's src/lib/client/image.ts has them: made small
/// (AVIF, or JPEG where AVIF won't be shown), read for what they say about themselves (EXIF), and
/// stripped of it without touching a pixel.
nonisolated enum ImageEncoding {
    enum Format: Sendable {
        case avif, jpeg
        var type: String { self == .avif ? "public.avif" : UTType.jpeg.identifier }
        var mimetype: String { self == .avif ? "image/avif" : "image/jpeg" }
        var ext: String { self == .avif ? "avif" : "jpg" }
        /// About the same size from each as the web's (libavif at 62, a canvas's JPEG at 0.85).
        var quality: CGFloat { self == .avif ? 0.6 : 0.85 }
    }

    struct Encoded: Sendable {
        let data: Data
        let size: CGSize
        let format: Format
    }

    /// Photos sent in a message: at most this a side.
    static let photoSide: CGFloat = 2560
    /// The JPEG beside each: what a chat and a grid show, so neither decodes the photo itself.
    static let thumbSide: CGFloat = 1024
    /// A profile picture opened full size; a banner across a wide card.
    static let avatarSide: CGFloat = 800
    static let bannerSide: CGFloat = 1600

    /// The picture at most `maxSide` a side, upright, with none of its metadata: only its pixels
    /// are drawn again.
    static func encode(_ data: Data, maxSide: CGFloat, format: Format = .avif, quality: CGFloat? = nil) -> Encoded? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        let options: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: Int(maxSide),
            kCGImageSourceShouldCacheImmediately: true,
        ]
        guard let image = CGImageSourceCreateThumbnailAtIndex(source, 0, options as CFDictionary) else { return nil }
        let out = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(out, format.type as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(destination, image, [kCGImageDestinationLossyCompressionQuality: quality ?? format.quality] as CFDictionary)
        guard CGImageDestinationFinalize(destination) else { return nil }
        return Encoded(data: out as Data, size: CGSize(width: image.width, height: image.height), format: format)
    }

    /// The small JPEG that goes with a photo, and a blur of it for until that's here. No thumbnail for
    /// a photo that's hardly larger.
    static func thumbnail(_ data: Data) -> (jpeg: Encoded?, blurhash: String?) {
        let side = CGImageSourceCreateWithData(data as CFData, nil).flatMap { CGImageSourceCopyPropertiesAtIndex($0, 0, nil) as? [CFString: Any] }
            .map { max($0[kCGImagePropertyPixelWidth] as? CGFloat ?? 0, $0[kCGImagePropertyPixelHeight] as? CGFloat ?? 0) } ?? 0
        let jpeg = side > thumbSide ? encode(data, maxSide: thumbSide, format: .jpeg, quality: 0.7) : nil
        guard let small = encode(jpeg?.data ?? data, maxSide: 32, format: .jpeg),
              let source = CGImageSourceCreateWithData(small.data as CFData, nil), let image = CGImageSourceCreateImageAtIndex(source, 0, nil),
              let space = CGColorSpace(name: CGColorSpace.sRGB) else { return (jpeg, nil) }
        var pixels = Data(count: image.width * image.height * 4)
        let drawn = pixels.withUnsafeMutableBytes { bytes in
            guard let context = CGContext(data: bytes.baseAddress, width: image.width, height: image.height, bitsPerComponent: 8, bytesPerRow: image.width * 4,
                                          space: space, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
            context.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
            return true
        }
        return (jpeg, drawn ? ChatEngine.blurhash(rgba: pixels, width: UInt32(image.width), height: UInt32(image.height)) : nil)
    }

    /// Whether a picture can be made small: one that isn't moving (a GIF keeps moving as it is).
    static func compressible(_ data: Data) -> Bool {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil), let type = CGImageSourceGetType(source) as String? else { return false }
        return CGImageSourceGetCount(source) == 1 && type != UTType.gif.identifier
    }

    /// The file without its EXIF, GPS, XMP and IPTC, its picture's bytes as they were: only the
    /// orientation stays, so it isn't shown on its side. Nil for a kind that can't be done so.
    static func strip(_ data: Data) -> Data? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil), let type = CGImageSourceGetType(source) else { return nil }
        let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any]
        let kept = CGImageMetadataCreateMutable()
        if let orientation = props?[kCGImagePropertyOrientation] {
            CGImageMetadataSetValueMatchingImageProperty(kept, kCGImagePropertyTIFFDictionary, kCGImagePropertyOrientation, orientation as CFTypeRef)
        }
        let out = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(out, type, 1, nil) else { return nil }
        let options: [CFString: Any] = [
            kCGImageDestinationMetadata: kept,
            kCGImageDestinationMergeMetadata: false,
            kCGImageMetadataShouldExcludeXMP: true,
            kCGImageMetadataShouldExcludeGPS: true,
        ]
        var error: Unmanaged<CFError>?
        guard CGImageDestinationCopyImageSource(destination, source, options as CFDictionary, &error) else { return nil }
        return out as Data
    }

    /// What a picture says about itself.
    struct Metadata: Sendable, Equatable {
        var camera: String?
        var lens: String?
        var taken: String?
        var exposure: String?
        var location: (latitude: Double, longitude: Double)?
        var software: String?
        /// Every tag, as it's written, by group.
        var all: [(key: String, value: String)] = []

        static func == (a: Metadata, b: Metadata) -> Bool { a.all.map(\.key) == b.all.map(\.key) && a.all.map(\.value) == b.all.map(\.value) }
    }

    /// A lens as it reads beside the camera and Exposure: without what they say already (the
    /// camera's name, the focal length and aperture). "iPhone 17 Pro back triple camera 6.86mm
    /// f/1.78" is "Back triple camera". As image.ts's lensName.
    static func lensName(_ lens: String, model: String?) -> String {
        var s = lens
        if let model, s.lowercased().hasPrefix(model.lowercased() + " ") { s = String(s.dropFirst(model.count + 1)) }
        // A loose focal length and aperture are Exposure's to say (a mounted lens's "24-70mm f/2.8L"
        // is its name, and stays).
        s = s.replacingOccurrences(of: #"\s+\d+(?:\.\d+)?\s?mm(?=\s|$)"#, with: "", options: .regularExpression)
        s = s.replacingOccurrences(of: #"\s+[fƒ]/\d+(?:\.\d+)?(?=\s|$)"#, with: "", options: .regularExpression)
        s = s.trimmingCharacters(in: .whitespaces)
        return s.isEmpty ? lens : s.prefix(1).uppercased() + s.dropFirst()
    }

    /// What made the file: a bare version from a phone's camera ("27.2") is its system's, named.
    static func softwareName(_ software: String, make: String?, model: String?) -> String {
        let v = software.trimmingCharacters(in: .whitespaces)
        guard make == "Apple", v.range(of: #"^\d+(\.\d+)*$"#, options: .regularExpression) != nil else { return software }
        if model?.hasPrefix("iPad") == true { return "iPadOS \(v)" }
        if model?.hasPrefix("iPhone") == true { return "iOS \(v)" }
        return software
    }

    static func metadata(_ data: Data) -> Metadata {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil),
              let props = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any] else { return Metadata() }
        let tiff = props[kCGImagePropertyTIFFDictionary] as? [CFString: Any] ?? [:]
        let exif = props[kCGImagePropertyExifDictionary] as? [CFString: Any] ?? [:]
        let gps = props[kCGImagePropertyGPSDictionary] as? [CFString: Any] ?? [:]
        var m = Metadata()
        let make = tiff[kCGImagePropertyTIFFMake] as? String, model = tiff[kCGImagePropertyTIFFModel] as? String
        if make != nil || model != nil {
            m.camera = [make, model].compactMap { $0 }.joined(separator: " ")
            if let make, let model, model.hasPrefix(make) { m.camera = model }
        }
        m.lens = (exif[kCGImagePropertyExifLensModel] as? String).map { lensName($0, model: model) }
        m.software = (tiff[kCGImagePropertyTIFFSoftware] as? String).map { softwareName($0, make: make, model: model) }
        if let t = exif[kCGImagePropertyExifDateTimeOriginal] as? String {
            let f = DateFormatter()
            f.dateFormat = "yyyy:MM:dd HH:mm:ss"
            f.locale = Locale(identifier: "en_US_POSIX")
            m.taken = f.date(from: t).map { $0.formatted(date: .abbreviated, time: .shortened) } ?? t
        }
        var exposure: [String] = []
        if let t = exif[kCGImagePropertyExifExposureTime] as? Double { exposure.append(t >= 1 ? "\(t) s" : "1/\(Int((1 / t).rounded())) s") }
        if let f = exif[kCGImagePropertyExifFNumber] as? Double { exposure.append("ƒ/\(f.formatted(.number.precision(.fractionLength(0...2))))") }
        if let iso = (exif[kCGImagePropertyExifISOSpeedRatings] as? [Int])?.first { exposure.append("ISO \(iso)") }
        // As a camera says it: the 35 mm equivalent (24 mm for an iPhone's main camera), not the sensor's own.
        if let fl = exif[kCGImagePropertyExifFocalLenIn35mmFilm] as? Int, fl > 0 { exposure.append("\(fl) mm") }
        else if let fl = exif[kCGImagePropertyExifFocalLength] as? Double { exposure.append("\(Int(fl.rounded())) mm") }
        if !exposure.isEmpty { m.exposure = exposure.joined(separator: " · ") }
        if let lat = gps[kCGImagePropertyGPSLatitude] as? Double, let lon = gps[kCGImagePropertyGPSLongitude] as? Double {
            let south = (gps[kCGImagePropertyGPSLatitudeRef] as? String) == "S", west = (gps[kCGImagePropertyGPSLongitudeRef] as? String) == "W"
            m.location = (south ? -lat : lat, west ? -lon : lon)
        }
        for (group, values) in [("TIFF", tiff), ("Exif", exif), ("GPS", gps)] {
            for (k, v) in values.sorted(by: { ($0.key as String) < ($1.key as String) }) {
                m.all.append(("\(group) \(k as String)", String(describing: v).replacingOccurrences(of: "\n", with: " ").prefix(200).description))
            }
        }
        return m
    }
}
