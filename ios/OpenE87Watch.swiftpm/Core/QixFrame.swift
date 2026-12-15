import Foundation

/// Qix frame as used by the FD00 service of the badge firmware:
/// `[0x9E][sum][flags][cmd][len LE16][payload]`, sum = (bytes[2...]) & 0xFF.
/// The firmware reassembles frames from consecutive FD02 writes (1100-byte buffer),
/// so a frame may be split over several BLE writes.
public struct QixFrame: Equatable {
    public static let magic: UInt8 = 0x9E
    public static let headerLength = 6
    /// Longest frame either side sends (firmware RX buffer is 1100 bytes).
    public static let maxPayload = 1100 - 6

    public var flags: UInt8
    public var cmd: UInt8
    public var payload: [UInt8]

    public init(cmd: UInt8, payload: [UInt8] = [], flags: UInt8 = 0) {
        self.cmd = cmd
        self.payload = payload
        self.flags = flags
    }

    public func encode() -> [UInt8] {
        precondition(payload.count <= 0xFFFF)
        var body: [UInt8] = [flags, cmd, UInt8(payload.count & 0xFF), UInt8(payload.count >> 8)]
        body += payload
        let sum = body.reduce(UInt32(0)) { $0 + UInt32($1) }
        return [QixFrame.magic, UInt8(sum & 0xFF)] + body
    }
}

/// Collects notification bytes and returns complete frames (resyncs on a bad checksum
/// exactly like qix_ota_server_rx_feed in the firmware).
public struct QixStreamDecoder {
    private var buffer: [UInt8] = []
    public private(set) var droppedBytes = 0

    public init() {}

    public mutating func feed(_ bytes: [UInt8]) -> [QixFrame] {
        buffer += bytes
        var frames: [QixFrame] = []
        var i = 0
        while true {
            while i < buffer.count && buffer[i] != QixFrame.magic {
                i += 1
                droppedBytes += 1
            }
            if buffer.count - i < QixFrame.headerLength { break }
            let plen = Int(buffer[i + 4]) | Int(buffer[i + 5]) << 8
            if plen > QixFrame.maxPayload { // a 0x9E inside garbage, not a header
                i += 1
                droppedBytes += 1
                continue
            }
            let total = QixFrame.headerLength + plen
            if buffer.count - i < total { break }
            var sum: UInt32 = 0
            for k in (i + 2)..<(i + total) { sum += UInt32(buffer[k]) }
            if UInt8(sum & 0xFF) == buffer[i + 1] {
                frames.append(QixFrame(cmd: buffer[i + 3],
                                       payload: Array(buffer[(i + 6)..<(i + total)]),
                                       flags: buffer[i + 2]))
                i += total
            } else {
                i += 1
                droppedBytes += 1
            }
        }
        buffer.removeFirst(min(i, buffer.count))
        if buffer.count > 4096 { // garbage that never completes
            droppedBytes += buffer.count
            buffer.removeAll()
        }
        return frames
    }
}
