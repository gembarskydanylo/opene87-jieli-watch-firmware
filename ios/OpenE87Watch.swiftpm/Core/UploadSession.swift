import Foundation

/// Stop-and-wait photo upload, independent of CoreBluetooth so it can be tested.
/// begin -> data... (the watch answers each chunk with the next offset) -> end.
public struct UploadSession {
    public enum Phase: Equatable { case begin, data, end, done, failed(String) }

    public let slot: UInt8
    public let blob: [UInt8]
    public private(set) var phase: Phase = .begin
    public private(set) var offset = 0
    public private(set) var chunk = OpenE87Limits.maxChunk
    public private(set) var busyRetries = 0
    public private(set) var offsetResyncs = 0
    private var resyncsInRow = 0
    let preferredChunk: Int

    /// `preferredChunk` lets the caller keep one frame inside a single BLE write.
    public init(slot: UInt8, blob: [UInt8], preferredChunk: Int = OpenE87Limits.maxChunk) {
        self.slot = slot
        self.blob = blob
        self.preferredChunk = max(16, min(preferredChunk, OpenE87Limits.maxChunk))
    }

    public var progress: Double {
        switch phase {
        case .done: return 1
        case .begin, .failed: return 0
        default: return Double(offset) / Double(max(blob.count, 1))
        }
    }

    public var isFinished: Bool {
        if case .done = phase { return true }
        if case .failed = phase { return true }
        return false
    }

    /// The frame to send now (nil when finished).
    public func request() -> QixFrame? {
        switch phase {
        case .begin:
            return OpenE87Request.photoBegin(slot: slot, length: UInt32(blob.count),
                                           crc: CRC32.compute(blob))
        case .data:
            let n = min(chunk, blob.count - offset)
            return OpenE87Request.photoData(slot: slot, offset: UInt32(offset),
                                          bytes: blob[offset..<(offset + n)])
        case .end:
            return OpenE87Request.photoEnd(slot: slot)
        case .done, .failed:
            return nil
        }
    }

    /// Feeds one reply frame. Returns true if it belonged to this session.
    @discardableResult
    public mutating func handle(_ f: QixFrame) -> Bool {
        guard let first = f.payload.first else { return false }
        let expected: UInt8
        switch phase {
        case .begin: expected = OpenE87Cmd.photoBegin.reply
        case .data: expected = OpenE87Cmd.photoData.reply
        case .end: expected = OpenE87Cmd.photoEnd.reply
        default: return false
        }
        guard f.cmd == expected else { return false }
        // Busy: the watch's mailbox still held the previous request. Same frame again.
        if f.payload.count == 1 && first == OpenE87Status.state.rawValue {
            busyRetries += 1
            if busyRetries > 200 { phase = .failed("годинник не відповідає (зайнятий)") }
            return true
        }
        let st = OpenE87Status(rawValue: first) ?? .args
        switch phase {
        case .begin:
            guard st == .ok, f.payload.count >= 3 else { return fail(st) }
            let max = Int(f.payload[1]) | Int(f.payload[2]) << 8
            chunk = Swift.max(16, Swift.min(max, preferredChunk))
            offset = 0
            phase = .data
        case .data:
            guard f.payload.count >= 5 else { return fail(.args) }
            let next = Int(le32(f.payload, 1))
            if st == .offset {
                // The watch tells us where it is; continue from there (e.g. a lost reply).
                offsetResyncs += 1
                resyncsInRow += 1
                guard next <= blob.count, resyncsInRow <= 5 else { return fail(st) }
                offset = next
                return true
            }
            guard st == .ok, next > offset, next <= blob.count else { return fail(st) }
            offset = next
            resyncsInRow = 0
            if offset == blob.count { phase = .end }
        case .end:
            if st == .ok { phase = .done } else { return fail(st) }
        default:
            break
        }
        return true
    }

    private mutating func fail(_ st: OpenE87Status) -> Bool {
        phase = .failed(st.description)
        return true
    }
}
