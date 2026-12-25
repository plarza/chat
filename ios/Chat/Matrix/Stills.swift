import ChatEngine
import Foundation
import ImageIO
import Network
import UniformTypeIdentifiers

/// Makes the small picture the engine keeps of every one in every chat, and says when they may be fetched.
nonisolated final class Stills: Shrinker {
    private static let network = NWPathMonitor()

    static func start() {
        shrinkWith(shrinker: Stills())
        network.pathUpdateHandler = { path in
            // On a connection he pays for by the gigabyte, only those the server makes small; with Low Data Mode, none.
            fetchPictures(allowed: path.isConstrained ? 0 : path.isExpensive ? 1 : 2)
        }
        network.start(queue: DispatchQueue(label: "stills", qos: .utility))
    }

    func shrink(picture: Data) -> Data? {
        let small: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true, kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceShouldCacheImmediately: true, kCGImageSourceThumbnailMaxPixelSize: 256,
        ]
        guard let source = CGImageSourceCreateWithData(picture as CFData, nil), let image = CGImageSourceCreateThumbnailAtIndex(source, 0, small as CFDictionary) else { return nil }
        let out = NSMutableData()
        // A sticker or a drawing without a ground keeps it so.
        let clear = ![.none, .noneSkipFirst, .noneSkipLast].contains(image.alphaInfo)
        guard let to = CGImageDestinationCreateWithData(out, (clear ? UTType.png : UTType.jpeg).identifier as CFString, 1, nil) else { return nil }
        CGImageDestinationAddImage(to, image, clear ? nil : [kCGImageDestinationLossyCompressionQuality: 0.5] as CFDictionary)
        return CGImageDestinationFinalize(to) ? out as Data : nil
    }
}
