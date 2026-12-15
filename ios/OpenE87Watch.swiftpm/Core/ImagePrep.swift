import CoreGraphics
import Foundation
import ImageIO

/// Circular crop: the user pans/zooms a photo under a round mask; this renders exactly
/// that view into a D x D RGBA buffer (the watch shows a 360 px round panel).
public struct CropState: Equatable {
    /// 1 = the photo's short side fills the circle. Up to 4x.
    public var zoom: Double = 1
    /// Offset of the photo centre from the circle centre, in units of the circle diameter.
    public var offset: CGPoint = .zero

    public init(zoom: Double = 1, offset: CGPoint = .zero) {
        self.zoom = zoom
        self.offset = offset
    }

    /// Keeps the circle covered by the photo.
    public mutating func clamp(imageSize: CGSize) {
        zoom = min(max(zoom, 1), 4)
        let s = zoom / min(imageSize.width, imageSize.height)
        let w = imageSize.width * s, h = imageSize.height * s // in diameters
        let mx = max(0, (w - 1) / 2), my = max(0, (h - 1) / 2)
        offset.x = min(max(offset.x, -mx), mx)
        offset.y = min(max(offset.y, -my), my)
    }
}

public enum ImagePrep {
    /// Decodes and downsamples (keeps EXIF orientation) so a 48 MP photo never sits in RAM.
    public static func load(_ data: Data, maxPixel: Int = 1600) -> CGImage? {
        let opts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: maxPixel,
        ]
        guard let src = CGImageSourceCreateWithData(data as CFData, nil) else { return nil }
        return CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary)
    }

    /// Renders the crop into an sRGB RGBX buffer of d*d*4 bytes. Outside-circle pixels are
    /// rendered too (the encoder drops them).
    public static func render(_ image: CGImage, crop: CropState, diameter d: Int) -> [UInt8]? {
        var c = crop
        let size = CGSize(width: image.width, height: image.height)
        c.clamp(imageSize: size)
        var buf = [UInt8](repeating: 0, count: d * d * 4)
        let ok = buf.withUnsafeMutableBytes { raw -> Bool in
            guard let ctx = CGContext(data: raw.baseAddress, width: d, height: d, bitsPerComponent: 8,
                                      bytesPerRow: d * 4,
                                      space: CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB(),
                                      bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
            ctx.interpolationQuality = .high
            ctx.setFillColor(CGColor(red: 0, green: 0, blue: 0, alpha: 1))
            ctx.fill(CGRect(x: 0, y: 0, width: d, height: d))
            let s = c.zoom * Double(d) / min(size.width, size.height)
            let w = size.width * s, h = size.height * s
            // CoreGraphics has y up; offset.y is screen-down.
            let x = (Double(d) - w) / 2 + c.offset.x * Double(d)
            let y = (Double(d) - h) / 2 - c.offset.y * Double(d)
            ctx.draw(image, in: CGRect(x: x, y: y, width: w, height: h))
            return true
        }
        return ok ? buf : nil
    }

    /// Convenience: crop + encode. `small` uses the 180 px (pixel-doubled) format, ~51 KB.
    public static func blob(_ image: CGImage, crop: CropState, small: Bool = false) -> [UInt8]? {
        let d = small ? 180 : 360
        guard let rgba = render(image, crop: crop, diameter: d) else { return nil }
        return PhotoBlob.encode(rgba: rgba, diameter: d)
    }

    /// Decodes a blob back to an RGBX image for the on-phone preview (what the watch shows).
    public static func preview(_ blob: [UInt8]) -> CGImage? {
        guard PhotoBlob.validate(blob) else { return nil }
        let d = Int(blob[6]) | Int(blob[7]) << 8
        var out = [UInt8](repeating: 0, count: d * d * 4)
        var p = PhotoBlob.headerLength
        for y in 0..<d {
            let a = PhotoBlob.x0(d, y)
            for x in a..<(d - a) {
                let v = Int(blob[p]) | Int(blob[p + 1]) << 8
                p += 2
                let i = (y * d + x) * 4
                out[i] = UInt8((v >> 11) * 255 / 31)
                out[i + 1] = UInt8((v >> 5 & 63) * 255 / 63)
                out[i + 2] = UInt8((v & 31) * 255 / 31)
                out[i + 3] = 255
            }
        }
        guard let provider = CGDataProvider(data: Data(out) as CFData) else { return nil }
        return CGImage(width: d, height: d, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: d * 4,
                       space: CGColorSpaceCreateDeviceRGB(),
                       bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                       provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }
}
