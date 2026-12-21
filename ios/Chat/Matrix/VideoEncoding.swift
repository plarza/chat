import AVFoundation
import CoreMedia
import SvtAv1Enc

/// A video made AV1 for sending: decoded upright, SDR and at most 1080p on its short side, encoded
/// by SVT-AV1 (Apple's chips decode AV1 but none encodes it) at 10 bits, and written as MP4 with its
/// sound as it was. As the web app's video.ts.
///
/// 10 bits even for an 8-bit picture: at 8, a dark, smooth gradient (a wall at night) breaks into
/// blocks at any bitrate worth sending.
nonisolated enum VideoEncoding {
    struct Made {
        let url: URL
        let width: Int
        let height: Int
        let duration: Double
    }

    enum Failure: Error { case noVideo, encoder(String), writer(String) }

    /// The short side, at most: 1080p either way up.
    static let shortSide = 1080

    static func av1(_ source: URL, progress: @escaping @Sendable (Double) -> Void = { _ in }) async throws -> Made {
        let asset = AVURLAsset(url: source)
        guard let track = try await asset.loadTracks(withMediaType: .video).first else { throw Failure.noVideo }
        let (natural, transform, fps) = try await track.load(.naturalSize, .preferredTransform, .nominalFrameRate)
        let length = try await asset.load(.duration)
        let duration = length.seconds
        let turned = CGRect(origin: .zero, size: natural).applying(transform)
        let (w0, h0) = (turned.width, turned.height)
        guard duration.isFinite, duration > 0, w0.isFinite, h0.isFinite, w0 > 0, h0 > 0,
              turned.minX.isFinite, turned.minY.isFinite else { throw Failure.noVideo }
        let scale = min(1, CGFloat(shortSide) / min(w0, h0))
        // Even sides, as 4:2:0 needs.
        // Validate before allocating frame buffers. SVT rejects larger dimensions and rates.
        guard let halfWidth = Int(exactly: (w0 * scale / 2).rounded()),
              let halfHeight = Int(exactly: (h0 * scale / 2).rounded()),
              (1...8192).contains(halfWidth), (1...4352).contains(halfHeight) else { throw Failure.noVideo }
        let width = halfWidth * 2, height = halfHeight * 2

        // Decoded upright and to size by AVFoundation's own compositor.
        let composition = AVMutableVideoComposition()
        composition.renderSize = CGSize(width: width, height: height)
        // An iPhone's HDR (HLG) brought to the SDR the stream says it is.
        composition.colorPrimaries = AVVideoColorPrimaries_ITU_R_709_2
        composition.colorTransferFunction = AVVideoTransferFunction_ITU_R_709_2
        composition.colorYCbCrMatrix = AVVideoYCbCrMatrix_ITU_R_709_2
        let rate = fps > 0 ? fps : 30
        guard rate <= 240, let timescale = CMTimeScale(exactly: (rate * 1000).rounded()), timescale > 0 else { throw Failure.noVideo }
        composition.frameDuration = CMTime(value: 1000, timescale: timescale)
        let instruction = AVMutableVideoCompositionInstruction()
        instruction.timeRange = CMTimeRange(start: .zero, duration: length)
        let layer = AVMutableVideoCompositionLayerInstruction(assetTrack: track)
        // The track's own turn, moved back into view, then scaled.
        layer.setTransform(transform.concatenating(CGAffineTransform(translationX: -turned.minX, y: -turned.minY)).concatenating(CGAffineTransform(scaleX: scale, y: scale)), at: .zero)
        instruction.layerInstructions = [layer]
        composition.instructions = [instruction]

        let reader = try AVAssetReader(asset: asset)
        let frames = AVAssetReaderVideoCompositionOutput(videoTracks: [track], videoSettings: [kCVPixelBufferPixelFormatTypeKey as String: kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange])
        frames.videoComposition = composition
        frames.alwaysCopiesSampleData = false
        guard reader.canAdd(frames) else { throw Failure.noVideo }
        reader.add(frames)
        // The sound as it is (an iPhone's is AAC already).
        let audioTrack = try await asset.loadTracks(withMediaType: .audio).first
        let sound = audioTrack.map { AVAssetReaderTrackOutput(track: $0, outputSettings: nil) }
        if let sound {
            guard reader.canAdd(sound) else { throw Failure.writer("Unsupported audio input") }
            reader.add(sound)
        }

        let encoder = try Encoder(width: width, height: height, fps: Double(rate))
        defer { encoder.close() }

        let out = FileManager.default.temporaryDirectory.appending(path: "\(UUID().uuidString).mp4")
        var saved = false
        defer { if !saved { try? FileManager.default.removeItem(at: out) } }
        let writer = try AVAssetWriter(outputURL: out, fileType: .mp4)
        let videoIn = AVAssetWriterInput(mediaType: .video, outputSettings: nil, sourceFormatHint: try encoder.format())
        videoIn.expectsMediaDataInRealTime = false
        // Adding one the writer won't take raises rather than returns: asked first.
        guard writer.canAdd(videoIn) else { throw Failure.writer("MP4 won't take AV1") }
        writer.add(videoIn)
        var audioIn: AVAssetWriterInput?
        if let audioTrack, let hint = try await audioTrack.load(.formatDescriptions).first {
            let a = AVAssetWriterInput(mediaType: .audio, outputSettings: nil, sourceFormatHint: hint)
            a.expectsMediaDataInRealTime = false
            if writer.canAdd(a) {
                writer.add(a)
                audioIn = a
            }
        }

        guard sound == nil || audioIn != nil else { throw Failure.writer("MP4 won't take the audio track") }
        guard reader.startReading() else { throw Failure.writer(reader.error?.localizedDescription ?? "reader") }
        guard writer.startWriting() else { throw Failure.writer(writer.error?.localizedDescription ?? "writer") }
        writer.startSession(atSourceTime: .zero)

        // The sound goes in beside the pictures: the writer interleaves the two, and stops taking
        // pictures that run too far ahead of the sound.
        var heldSound: CMSampleBuffer?
        var soundDone = sound == nil || audioIn == nil
        func pumpSound(until t: CMTime) throws {
            guard let sound, let audioIn, !soundDone else { return }
            while audioIn.isReadyForMoreMediaData {
                guard let next = heldSound ?? sound.copyNextSampleBuffer() else { soundDone = true; audioIn.markAsFinished(); return }
                heldSound = nil
                // Held only when it's timed after `t`: an untimed one (an invalid time sorts after
                // everything, even +infinity) would otherwise be held for ever.
                let at = CMSampleBufferGetPresentationTimeStamp(next)
                if at.isValid, at > t { heldSound = next; return }
                guard audioIn.append(next) else { throw Failure.writer(writer.error?.localizedDescription ?? "audio") }
            }
        }

        // Pictures in, packets out, written as they come.
        func write(_ packets: [Encoder.Packet]) async throws {
            for p in packets {
                try pumpSound(until: p.pts + CMTime(value: 1, timescale: 2))
                while !videoIn.isReadyForMoreMediaData {
                    if writer.status == .failed { throw Failure.writer(writer.error?.localizedDescription ?? "failed") }
                    try pumpSound(until: .positiveInfinity)
                    try await Task.sleep(for: .milliseconds(5))
                }
                guard let sample = p.sample(format: try encoder.format()), videoIn.append(sample) else {
                    throw Failure.writer(writer.error?.localizedDescription ?? "append")
                }
            }
        }
        var hasFrame = false
        while let buffer = frames.copyNextSampleBuffer() {
            try Task.checkCancellation()
            guard let pixels = CMSampleBufferGetImageBuffer(buffer) else { throw Failure.noVideo }
            let pts = CMSampleBufferGetPresentationTimeStamp(buffer)
            guard pts.isNumeric else { throw Failure.noVideo }
            try encoder.send(pixels, pts: pts)
            hasFrame = true
            try await write(encoder.packets(done: false))
            if duration > 0 { progress(min(0.99, pts.seconds / duration)) }
        }
        guard hasFrame else { throw Failure.noVideo }
        try encoder.finish()
        try await write(encoder.packets(done: true))
        videoIn.markAsFinished()

        while !soundDone {
            if writer.status == .failed { throw Failure.writer(writer.error?.localizedDescription ?? "failed") }
            try pumpSound(until: .positiveInfinity)
            if !soundDone { try await Task.sleep(for: .milliseconds(5)) }
        }
        guard reader.status == .completed else { throw Failure.writer(reader.error?.localizedDescription ?? "incomplete input") }
        await writer.finishWriting()
        if writer.status != .completed { throw Failure.writer(writer.error?.localizedDescription ?? "finish") }
        saved = true
        progress(1)
        return Made(url: out, width: width, height: height, duration: duration)
    }

    /// SVT-AV1, a picture at a time.
    final class Encoder {
        struct Packet {
            let data: Data
            let pts: CMTime
            let key: Bool

            func sample(format: CMFormatDescription) -> CMSampleBuffer? {
                var block: CMBlockBuffer?
                let n = data.count
                guard CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: n, blockAllocator: nil, customBlockSource: nil, offsetToData: 0, dataLength: n, flags: 0, blockBufferOut: &block) == noErr, let block else { return nil }
                _ = data.withUnsafeBytes { CMBlockBufferReplaceDataBytes(with: $0.baseAddress!, blockBuffer: block, offsetIntoDestination: 0, dataLength: n) }
                var timing = CMSampleTimingInfo(duration: .invalid, presentationTimeStamp: pts, decodeTimeStamp: pts)
                var size = n
                var sample: CMSampleBuffer?
                guard CMSampleBufferCreateReady(allocator: nil, dataBuffer: block, formatDescription: format, sampleCount: 1, sampleTimingEntryCount: 1, sampleTimingArray: &timing, sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sample) == noErr, let sample else { return nil }
                if !key, let attachments = CMSampleBufferGetSampleAttachmentsArray(sample, createIfNecessary: true) as? [NSMutableDictionary] {
                    attachments.first?[kCMSampleAttachmentKey_NotSync] = true
                }
                return sample
            }
        }

        private var handle: UnsafeMutablePointer<EbComponentType>?
        private let width: Int, height: Int
        /// Times in, as the encoder's ticks (microseconds), back to CMTime out.
        private let scale: CMTimeScale = 1_000_000
        /// Planar 4:2:0, 10 bits in the low end of each 16.
        private var y: [UInt16], u: [UInt16], v: [UInt16]
        private var described: CMFormatDescription?

        init(width: Int, height: Int, fps: Double) throws {
            self.width = width
            self.height = height
            y = [UInt16](repeating: 0, count: width * height)
            u = [UInt16](repeating: 0, count: width * height / 4)
            v = u
            var config = EbSvtAv1EncConfiguration()
            var h: UnsafeMutablePointer<EbComponentType>?
            guard svt_av1_enc_init_handle(&h, &config) == EB_ErrorNone, let h else { throw Failure.encoder("init_handle") }
            defer { if handle == nil { svt_av1_enc_deinit_handle(h) } }
            let fpsNum = Int((fps * 1000).rounded())
            // A phone's: quick (preset 9: 10 and up are, SVT-AV1 says, for tools, with artefacts), tuned
            // for the eye rather than PSNR, crf 35, a key picture every 2 seconds, BT.709 as the
            // compositor made it.
            for (name, value) in [("width", "\(width)"), ("height", "\(height)"), ("fps-num", "\(fpsNum)"), ("fps-denom", "1000"),
                                  ("preset", "9"), ("tune", "0"), ("crf", "35"),
                                  ("keyint", "\(max(1, Int(fps * 2)))"), ("input-depth", "10"),
                                  ("color-primaries", "bt709"), ("transfer-characteristics", "bt709"), ("matrix-coefficients", "bt709"), ("color-range", "studio")] {
                guard svt_av1_enc_parse_parameter(&config, name, value) == EB_ErrorNone else { throw Failure.encoder("parameter \(name)") }
            }
            guard svt_av1_enc_set_parameter(h, &config) == EB_ErrorNone else { throw Failure.encoder("set_parameter") }
            guard svt_av1_enc_init(h) == EB_ErrorNone else { throw Failure.encoder("init") }
            handle = h
        }

        func close() {
            guard let handle else { return }
            svt_av1_enc_deinit(handle)
            svt_av1_enc_deinit_handle(handle)
            self.handle = nil
        }

        /// The MP4 sample description: AV1, with its sequence header as the av1C box says it.
        func format() throws -> CMFormatDescription {
            if let described { return described }
            guard let handle else { throw Failure.encoder("closed") }
            var header: UnsafeMutablePointer<EbBufferHeaderType>?
            guard svt_av1_enc_stream_header(handle, &header) == EB_ErrorNone, let header else { throw Failure.encoder("stream_header") }
            defer { svt_av1_enc_stream_header_release(header) }
            let obus = Data(bytes: header.pointee.p_buffer, count: Int(header.pointee.n_filled_len))
            let av1C = AV1Config.box(obus, tenBit: true)
            var fd: CMFormatDescription?
            let extensions: [CFString: Any] = [
                kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms: ["av1C": av1C] as CFDictionary,
                kCMFormatDescriptionExtension_ColorPrimaries: kCMFormatDescriptionColorPrimaries_ITU_R_709_2,
                kCMFormatDescriptionExtension_TransferFunction: kCMFormatDescriptionTransferFunction_ITU_R_709_2,
                kCMFormatDescriptionExtension_YCbCrMatrix: kCMFormatDescriptionYCbCrMatrix_ITU_R_709_2,
            ]
            guard CMVideoFormatDescriptionCreate(allocator: nil, codecType: kCMVideoCodecType_AV1, width: Int32(width), height: Int32(height), extensions: extensions as CFDictionary, formatDescriptionOut: &fd) == noErr, let fd else { throw Failure.encoder("format") }
            described = fd
            return fd
        }

        func send(_ pixels: CVPixelBuffer, pts: CMTime) throws {
            guard let handle else { throw Failure.encoder("closed") }
            guard CVPixelBufferGetPixelFormatType(pixels) == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange,
                  CVPixelBufferGetPlaneCount(pixels) == 2,
                  CVPixelBufferGetWidthOfPlane(pixels, 0) >= width,
                  CVPixelBufferGetHeightOfPlane(pixels, 0) >= height,
                  CVPixelBufferGetWidthOfPlane(pixels, 1) >= width / 2,
                  CVPixelBufferGetHeightOfPlane(pixels, 1) >= height / 2,
                  CVPixelBufferLockBaseAddress(pixels, .readOnly) == kCVReturnSuccess else { throw Failure.noVideo }
            defer { CVPixelBufferUnlockBaseAddress(pixels, .readOnly) }
            // 10-bit NV12 (each sample in the high 10 of 16) to planar 4:2:0 in the low 10, as SVT-AV1 takes it.
            let ys = CVPixelBufferGetBytesPerRowOfPlane(pixels, 0) / 2, cs = CVPixelBufferGetBytesPerRowOfPlane(pixels, 1) / 2
            guard let yp = CVPixelBufferGetBaseAddressOfPlane(pixels, 0)?.assumingMemoryBound(to: UInt16.self),
                  let cp = CVPixelBufferGetBaseAddressOfPlane(pixels, 1)?.assumingMemoryBound(to: UInt16.self) else { throw Failure.noVideo }
            y.withUnsafeMutableBufferPointer { dst in
                for row in 0..<height {
                    let src = yp + row * ys, out = dst.baseAddress! + row * width
                    for col in 0..<width { out[col] = src[col] >> 6 }
                }
            }
            let cw = width / 2, ch = height / 2
            u.withUnsafeMutableBufferPointer { ub in
                v.withUnsafeMutableBufferPointer { vb in
                    for row in 0..<ch {
                        let src = cp + row * cs
                        for col in 0..<cw {
                            ub[row * (width / 2) + col] = src[col * 2] >> 6
                            vb[row * (width / 2) + col] = src[col * 2 + 1] >> 6
                        }
                    }
                }
            }
            try y.withUnsafeMutableBufferPointer { yb in
                try u.withUnsafeMutableBufferPointer { ub in
                    try v.withUnsafeMutableBufferPointer { vb in
                        var io = EbSvtIOFormat(luma: UnsafeMutableRawPointer(yb.baseAddress!).assumingMemoryBound(to: UInt8.self),
                                               cb: UnsafeMutableRawPointer(ub.baseAddress!).assumingMemoryBound(to: UInt8.self),
                                               cr: UnsafeMutableRawPointer(vb.baseAddress!).assumingMemoryBound(to: UInt8.self),
                                               y_stride: UInt32(width), cr_stride: UInt32(width / 2), cb_stride: UInt32(width / 2))
                        try withUnsafeMutablePointer(to: &io) { iop in
                            var buffer = EbBufferHeaderType()
                            buffer.size = UInt32(MemoryLayout<EbBufferHeaderType>.size)
                            buffer.p_buffer = UnsafeMutableRawPointer(iop).assumingMemoryBound(to: UInt8.self)
                            buffer.n_filled_len = UInt32(width * height * 3)
                            buffer.pts = pts.convertScale(scale, method: .roundHalfAwayFromZero).value
                            buffer.pic_type = EB_AV1_INVALID_PICTURE
                            let r = svt_av1_enc_send_picture(handle, &buffer)
                            guard r == EB_ErrorNone || r == EB_NoErrorFrameSkipped else { throw Failure.encoder("send_picture \(r)") }
                        }
                    }
                }
            }
        }

        /// No more pictures.
        func finish() throws {
            guard let handle else { throw Failure.encoder("closed") }
            var buffer = EbBufferHeaderType()
            buffer.size = UInt32(MemoryLayout<EbBufferHeaderType>.size)
            buffer.flags = UInt32(EB_BUFFERFLAG_EOS)
            buffer.pic_type = EB_AV1_INVALID_PICTURE
            guard svt_av1_enc_send_picture(handle, &buffer) == EB_ErrorNone else { throw Failure.encoder("eos") }
        }

        /// What's ready (`done`: everything, waiting for it).
        func packets(done: Bool) throws -> [Packet] {
            guard let handle else { throw Failure.encoder("closed") }
            var out: [Packet] = []
            while true {
                var p: UnsafeMutablePointer<EbBufferHeaderType>?
                let r = svt_av1_enc_get_packet(handle, &p, done ? 1 : 0)
                if r == EB_NoErrorEmptyQueue { break }
                guard r == EB_ErrorNone, let p else { throw Failure.encoder("get_packet \(r)") }
                let eos = p.pointee.flags & UInt32(EB_BUFFERFLAG_EOS) != 0
                if p.pointee.n_filled_len > 0 {
                    out.append(Packet(data: Data(bytes: p.pointee.p_buffer, count: Int(p.pointee.n_filled_len)),
                                      pts: CMTime(value: p.pointee.pts, timescale: scale),
                                      key: p.pointee.pic_type == EB_AV1_KEY_PICTURE || p.pointee.pic_type == EB_AV1_INTRA_ONLY_PICTURE))
                }
                var released: UnsafeMutablePointer<EbBufferHeaderType>? = p
                svt_av1_enc_release_out_buffer(&released)
                if eos { break }
            }
            return out
        }
    }
}

/// The av1C box's contents (AV1 in ISOBMFF, section 2.3), from the stream's sequence header OBU.
nonisolated enum AV1Config {
    /// `tenBit`: as the encoder was told, which is what the sequence header's colour config says.
    static func box(_ obus: Data, tenBit: Bool) -> Data {
        var profile: UInt8 = 0, level: UInt8 = 0, tier: UInt8 = 0, high = false, twelve = false, mono = false
        var subX = true, subY = true, position: UInt8 = 0
        if let seq = sequenceHeader(obus) {
            var r = Bits(seq)
            profile = UInt8(r.read(3))
            let still = r.read(1), reduced = r.read(1)
            _ = still
            if reduced == 1 {
                level = UInt8(r.read(5))
            } else {
                let timing = r.read(1)
                var decoderModel = 0
                if timing == 1 {
                    r.skip(32); r.skip(32)
                    if r.read(1) == 1 { _ = r.uvlc() }
                    decoderModel = r.read(1)
                    if decoderModel == 1 { r.skip(5); r.skip(32); r.skip(5); r.skip(5) }
                }
                let delayPresent = r.read(1)
                let points = r.read(5) + 1
                for i in 0..<points {
                    r.skip(12)
                    let l = r.read(5)
                    var t = 0
                    if l > 7 { t = r.read(1) }
                    if i == 0 { level = UInt8(l); tier = UInt8(t) }
                    if decoderModel == 1, r.read(1) == 1 { r.skip(5 * 3) } // approximate: not used by SVT's defaults
                    if delayPresent == 1, r.read(1) == 1 { r.skip(4) }
                }
            }
            // Past frame sizes and tools to the colour config: main profile 4:2:0, so only the depth differs.
            high = tenBit; twelve = false; mono = false; subX = true; subY = true; position = 0
        }
        var out = Data([0x81, (profile << 5) | (level & 0x1f)])
        out.append((tier << 7) | (high ? 0x40 : 0) | (twelve ? 0x20 : 0) | (mono ? 0x10 : 0) | (subX ? 0x08 : 0) | (subY ? 0x04 : 0) | (position & 0x03))
        out.append(0) // no initial presentation delay
        out.append(obus)
        return out
    }

    /// The first sequence header OBU's payload.
    private static func sequenceHeader(_ data: Data) -> Data? {
        let b = [UInt8](data)
        var i = 0
        while i < b.count {
            let header = b[i]
            let type = (header >> 3) & 0x0f, ext = header & 0x04 != 0, hasSize = header & 0x02 != 0
            i += 1 + (ext ? 1 : 0)
            var size = b.count - i
            if hasSize {
                size = 0
                var shift = 0
                while i < b.count {
                    let byte = b[i]; i += 1
                    size |= Int(byte & 0x7f) << shift
                    shift += 7
                    if byte & 0x80 == 0 { break }
                }
            }
            if type == 1 { return Data(b[i..<min(b.count, i + size)]) }
            i += size
        }
        return nil
    }

    private struct Bits {
        let b: [UInt8]
        var pos = 0
        init(_ d: Data) { b = [UInt8](d) }
        mutating func read(_ n: Int) -> Int {
            var v = 0
            for _ in 0..<n {
                let byte = pos / 8 < b.count ? b[pos / 8] : 0
                v = (v << 1) | Int((byte >> (7 - UInt8(pos % 8))) & 1)
                pos += 1
            }
            return v
        }
        mutating func skip(_ n: Int) { pos += n }
        mutating func uvlc() -> Int {
            var zeros = 0
            while read(1) == 0, zeros < 32 { zeros += 1 }
            return zeros >= 32 ? 0 : read(zeros) + (1 << zeros) - 1
        }
    }
}
