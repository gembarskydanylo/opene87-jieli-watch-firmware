import Foundation

/// "DWPH" photo blob, byte-identical to firmware/core/dw_photo.c:
/// 16-byte header + rows of in-circle RGB565 LE pixels.
public enum PhotoBlob {
    public static let magic: UInt32 = 0x4850_5744
    public static let headerLength = 16
    public static let slotSize = 0x32000

    /// First pixel inside the circle in row y: smallest x with (2x+1-D)^2 + (2y+1-D)^2 <= D^2.
    public static func x0(_ d: Int, _ y: Int) -> Int {
        let dy = 2 * y + 1 - d
        let lim = d * d - dy * dy
        for x in 0..<(d / 2) {
            let dx = 2 * x + 1 - d
            if dx * dx <= lim { return x }
        }
        return d / 2
    }

    public static func payloadLength(_ d: Int) -> Int {
        (0..<d).reduce(0) { $0 + 2 * (d - 2 * x0(d, $1)) }
    }

    /// 4x4 Bayer matrix, 0...15.
    static let bayer: [[Int]] = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]

    public static func rgb565(_ r: Int, _ g: Int, _ b: Int, x: Int, y: Int, dither: Bool) -> UInt16 {
        let t = dither ? bayer[y & 3][x & 3] : 0
        let r5 = min(31, (r + (t >> 1)) >> 3)
        let g6 = min(63, (g + (t >> 2)) >> 2)
        let b5 = min(31, (b + (t >> 1)) >> 3)
        return UInt16(r5 << 11 | g6 << 5 | b5)
    }

    /// Builds a blob from a D x D RGBA8 (or RGBX8) buffer, bytesPerRow = 4*D.
    /// scale 1 -> D must be 360; scale 2 -> D must be 180 (shown pixel-doubled).
    public static func encode(rgba: [UInt8], diameter d: Int, dither: Bool = true) -> [UInt8] {
        precondition(d == 360 || d == 180)
        precondition(rgba.count >= d * d * 4)
        var payload = [UInt8]()
        payload.reserveCapacity(payloadLength(d))
        for y in 0..<d {
            let a = x0(d, y)
            for x in a..<(d - a) {
                let i = (y * d + x) * 4
                let v = rgb565(Int(rgba[i]), Int(rgba[i + 1]), Int(rgba[i + 2]), x: x, y: y, dither: dither)
                payload.append(UInt8(v & 0xFF))
                payload.append(UInt8(v >> 8))
            }
        }
        return header(diameter: d, payload: payload) + payload
    }

    public static func header(diameter d: Int, payload: [UInt8]) -> [UInt8] {
        let scale: UInt8 = d == 360 ? 1 : 2
        return putLE32(magic) + [1, scale, UInt8(d & 0xFF), UInt8(d >> 8)] +
            putLE32(UInt32(payload.count)) + putLE32(CRC32.compute(payload))
    }

    /// The same checks dw_photo_hdr_valid() makes on the watch.
    public static func validate(_ blob: [UInt8]) -> Bool {
        guard blob.count >= headerLength, le32(blob, 0) == magic, blob[4] == 1 else { return false }
        let scale = blob[5]
        let d = Int(blob[6]) | Int(blob[7]) << 8
        guard (scale == 1 && d == 360) || (scale == 2 && d == 180) else { return false }
        let len = Int(le32(blob, 8))
        guard len == payloadLength(d), headerLength + len <= slotSize, blob.count == headerLength + len else { return false }
        return CRC32.compute(blob[headerLength...]) == le32(blob, 12)
    }
}

public enum CRC32 {
    static let table: [UInt32] = (0..<256).map { n -> UInt32 in
        var c = UInt32(n)
        for _ in 0..<8 { c = c & 1 != 0 ? 0xEDB8_8320 ^ (c >> 1) : c >> 1 }
        return c
    }

    public static func compute<S: Sequence>(_ data: S, crc: UInt32 = 0) -> UInt32 where S.Element == UInt8 {
        var c = ~crc
        for b in data { c = table[Int((c ^ UInt32(b)) & 0xFF)] ^ (c >> 8) }
        return ~c
    }
}
