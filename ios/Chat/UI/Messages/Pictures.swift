import AzaList
import AzaMedia
import ImageIO
import SwiftUI
import UIKit

/// The pictures in drawn rows, by the names MessageLayout gives them: people, photos, custom emoji.
/// The engine fetches and decrypts them and keeps its own encrypted copies, so nothing here is written
/// to the disk; AzaMedia decodes them to the size they're shown at and keeps those in memory.
@MainActor enum Pictures {
    private static var made: (client: ObjectIdentifier, pipeline: MediaPipeline)?

    /// One for each signed-in account, so nobody sees another's.
    static var pipeline: MediaPipeline? {
        guard let client = Media.shared.client else { made = nil; return nil }
        if let made, made.client == ObjectIdentifier(client) { return made.pipeline }
        let new = MediaPipeline(.init())
        made = (ObjectIdentifier(client), new)
        return new
    }

    static let list = ListImages(cached: cached, load: load)

    private static func parts(_ id: String) -> (kind: Substring, rest: Substring) {
        let at = id.firstIndex(of: ":") ?? id.endIndex
        return (id[..<at], id[at...].dropFirst())
    }

    static func item(_ id: String, _ pixels: CGSize) -> AzaMedia.MediaItem? {
        let (kind, rest) = parts(id)
        guard let client = Media.shared.client else { return nil }
        switch kind {
        case "avatar", "emote":
            // `mxc|person|name`: the server keeps a few sizes, asked for as they are.
            let mxc = String(rest.prefix { $0 != "|" })
            guard mxc.hasPrefix("mxc://") else { return nil }
            let longest = max(pixels.width, pixels.height), size = [32, 64, 96, 128, 256, 640].first { CGFloat($0) >= longest } ?? 1024
            return .sealed(id: "\(mxc)#\(size)", stores: false) { try await client.media(mxc, size: size).data }
        case "media":
            let json = String(rest), size = Int(max(pixels.width, pixels.height).rounded(.up)), bucket = [320, 640, 1024].first { $0 >= size } ?? 2048
            return .sealed(id: "\(json)#\(bucket)", stores: false) {
                do { return try await client.media(json, size: bucket).data } catch {
                    // Some servers can't make a thumbnail of what the phone can show.
                    guard let status = (error as? ChatError)?.status, [400, 404, 415, 501].contains(status) else { throw error }
                    return try await client.media(json).data
                }
            }
        default: return nil
        }
    }

    private static func target(_ id: String, _ pixels: CGSize) -> Target { Target(pixels, scale: 1, id.hasPrefix("emote:") ? .fit : .fill) }

    static func cached(_ id: String, _ pixels: CGSize) -> Any? {
        // There in the frame its row is: a photo never pops out of nothing.
        if id.hasPrefix("still:") { return still(id) }
        if let item = item(id, pixels) { return pipeline?.cached(item, target(id, pixels))?.contents }
        return id.hasPrefix("avatar:") ? initial(id, pixels) : nil
    }

    /// The small picture that's kept of every one in every chat; the blur sent with it, in the minutes before it's here.
    private static func still(_ id: String) -> CGImage? {
        if let hit = stills.object(forKey: id as NSString) { return hit }
        let parts = id.dropFirst(6).split(separator: "\n", maxSplits: 1, omittingEmptySubsequences: false)
        if parts.count == 2, !parts[1].isEmpty, let data = Media.shared.client?.now({ try $0.preview(source: String(parts[1])) }) ?? nil,
           let source = CGImageSourceCreateWithData(data as CFData, nil), let image = CGImageSourceCreateImageAtIndex(source, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary) {
            stills.setObject(image, forKey: id as NSString)
            return image
        }
        return parts.first.flatMap { $0.isEmpty ? nil : Preview.blurHash(String($0)).image }
    }
    /// 256 of them are 48 MB at most.
    private static let stills: NSCache<NSString, CGImage> = { let c = NSCache<NSString, CGImage>(); c.countLimit = 256; return c }()

    static func load(_ id: String, _ pixels: CGSize) async -> Any? {
        if let item = item(id, pixels), let pipeline, let picture = try? await pipeline.picture(item, target(id, pixels)) { return picture.contents }
        return id.hasPrefix("avatar:") ? initial(id, pixels) : nil
    }

    /// The picture a message shows, if it's in memory: what the viewer opens with.
    static func shown(_ media: MediaRef?) -> UIImage? {
        guard let media, let pipeline else { return nil }
        let size = MessageLayout.mediaSize(media, nil, width: 280), scale = UIScreen.main.scale, id = "media:\(media.json)"
        let pixels = CGSize(width: size.width * scale, height: size.height * scale)
        return item(id, pixels).flatMap { pipeline.cached($0, target(id, pixels)) }.map { UIImage(cgImage: $0.image) }
    }

    // MARK: No picture

    private static let initials: NSCache<NSString, CGImage> = { let c = NSCache<NSString, CGImage>(); c.countLimit = 512; return c }()

    /// The first letter of their name on a colour of theirs, as `Avatar` draws it.
    private static func initial(_ id: String, _ pixels: CGSize) -> CGImage? {
        let fields = parts(id).rest.split(separator: "|", maxSplits: 2, omittingEmptySubsequences: false)
        guard fields.count == 3 else { return nil }
        let dark = UITraitCollection.current.userInterfaceStyle == .dark, letter = Avatar.initial(String(fields[2])), key = "\(fields[1])|\(letter)|\(pixels.width)|\(dark)" as NSString
        if let hit = initials.object(forKey: key) { return hit }
        let tint = Avatar.tint(String(fields[1])), format = UIGraphicsImageRendererFormat()
        format.scale = 1
        let image = UIGraphicsImageRenderer(size: pixels, format: format).image { c in
            UIColor(dark ? tint.mix(with: .black, by: 0.62) : tint.mix(with: .white, by: 0.8)).setFill()
            c.fill(CGRect(origin: .zero, size: pixels))
            let base = UIFont.systemFont(ofSize: pixels.height * 0.42, weight: .semibold), font = base.fontDescriptor.withDesign(.rounded).map { UIFont(descriptor: $0, size: 0) } ?? base
            let text = NSAttributedString(string: letter, attributes: [.font: font, .foregroundColor: UIColor(dark ? tint : tint.mix(with: .black, by: 0.4))]), size = text.size()
            text.draw(at: CGPoint(x: (pixels.width - size.width) / 2, y: (pixels.height - size.height) / 2))
        }.cgImage
        if let image { initials.setObject(image, forKey: key) }
        return image
    }
}
