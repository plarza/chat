// The pictures the demo's people send, drawn from the maths and physics they talk about.
// `swift src/lib/demo/make-images.swift` writes them to src/lib/demo/img/.
import AppKit
import CoreGraphics
import Foundation

let out = URL(fileURLWithPath: CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "src/lib/demo/img")
try? FileManager.default.createDirectory(at: out, withIntermediateDirectories: true)

func rgb(_ hex: UInt32) -> CGColor {
    CGColor(srgbRed: CGFloat(hex >> 16 & 255) / 255, green: CGFloat(hex >> 8 & 255) / 255, blue: CGFloat(hex & 255) / 255, alpha: 1)
}

func save(_ ctx: CGContext, _ name: String) {
    let image = ctx.makeImage()!
    let rep = NSBitmapImageRep(cgImage: image)
    try! rep.representation(using: .png, properties: [:])!.write(to: out.appending(path: name))
}

func canvas(_ w: Int, _ h: Int) -> CGContext {
    CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
              bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
}

// The Mandelbrot set, zoomed on Seahorse Valley.
do {
    let (w, h) = (1200, 800)
    let ctx = canvas(w, h)
    let data = ctx.data!.bindMemory(to: UInt8.self, capacity: w * h * 4)
    let (cx, cy, scale) = (-0.7453, 0.1127, 0.0065)
    for y in 0..<h {
        for x in 0..<w {
            let c = (re: cx + (Double(x) - Double(w) / 2) / Double(w) * scale * 1.5, im: cy + (Double(y) - Double(h) / 2) / Double(w) * scale * 1.5)
            var z = (re: 0.0, im: 0.0)
            var i = 0
            let limit = 500
            while i < limit && z.re * z.re + z.im * z.im < 64 {
                z = (z.re * z.re - z.im * z.im + c.re, 2 * z.re * z.im + c.im)
                i += 1
            }
            let p = (y * w + x) * 4
            if i == limit {
                data[p] = 8; data[p + 1] = 8; data[p + 2] = 20
            } else {
                let smooth = Double(i) + 1 - log2(log2(z.re * z.re + z.im * z.im) / 2)
                let t = smooth / 60
                data[p] = UInt8(max(0, min(255, 128 + 127 * cos(6.283 * (t + 0.0)))))
                data[p + 1] = UInt8(max(0, min(255, 128 + 127 * cos(6.283 * (t + 0.15)))))
                data[p + 2] = UInt8(max(0, min(255, 128 + 127 * cos(6.283 * (t + 0.3)))))
            }
            data[p + 3] = 255
        }
    }
    save(ctx, "mandelbrot.png")
}

// The Lorenz attractor, as a glowing trace on dark.
do {
    let (w, h) = (1200, 900)
    let ctx = canvas(w, h)
    ctx.setFillColor(rgb(0x0F0F14))
    ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
    var (x, y, z) = (0.1, 0.0, 0.0)
    let (s, r, b, dt) = (10.0, 28.0, 8.0 / 3.0, 0.004)
    ctx.setLineWidth(1.1)
    ctx.setLineCap(.round)
    var last: CGPoint?
    for i in 0..<60_000 {
        let (dx, dy, dz) = (s * (y - x), x * (r - z) - y, x * y - b * z)
        (x, y, z) = (x + dx * dt, y + dy * dt, z + dz * dt)
        let p = CGPoint(x: Double(w) / 2 + x * 20, y: 60 + z * 15)
        if let l = last, i > 100 {
            let t = Double(i) / 60_000
            ctx.setStrokeColor(CGColor(srgbRed: 0.35 + 0.6 * t, green: 0.4 + 0.2 * sin(t * 6), blue: 0.95 - 0.5 * t, alpha: 0.55))
            ctx.move(to: l)
            ctx.addLine(to: p)
            ctx.strokePath()
        }
        last = p
    }
    save(ctx, "lorenz.png")
}

// Two slits: the intensity pattern on the screen, under a single-slit envelope.
do {
    let (w, h) = (1200, 700)
    let ctx = canvas(w, h)
    let data = ctx.data!.bindMemory(to: UInt8.self, capacity: w * h * 4)
    for y in 0..<h {
        for x in 0..<w {
            let u = (Double(x) - Double(w) / 2) / Double(w) * 12
            let envelope = u == 0 ? 1 : pow(sin(u) / u, 2)
            let fringes = pow(cos(u * 5), 2)
            let fade = 1 - pow(abs(Double(y) - Double(h) / 2) / (Double(h) / 2), 6)
            let i = envelope * fringes * fade
            let p = (y * w + x) * 4
            data[p] = UInt8(min(255, 10 + 90 * i))
            data[p + 1] = UInt8(min(255, 12 + 230 * i))
            data[p + 2] = UInt8(min(255, 20 + 160 * i))
            data[p + 3] = 255
        }
    }
    save(ctx, "double-slit.png")
}
print("wrote images to \(out.path)")
