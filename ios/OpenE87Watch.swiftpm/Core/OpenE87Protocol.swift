import Foundation

/// OpenE87 phone protocol (firmware/core/dw_proto.h). Requests are Qix commands 0xF0...0xF6,
/// the watch answers with the same opcode | 0x08. One request at a time: the firmware
/// keeps a single mailbox and answers "busy" (1 byte, status 7) while it is full.
public enum OpenE87Cmd: UInt8, CaseIterable {
    case hello = 0xF0, setTime, settings, photoBegin, photoData, photoEnd, photoDelete
    public var reply: UInt8 { rawValue | 0x08 }
}

public enum OpenE87Status: UInt8, Error, CustomStringConvertible {
    case ok = 0, args, slot, offset, flash, crc, header, state

    public var description: String {
        switch self {
        case .ok: return "OK"
        case .args: return "неправильні параметри"
        case .slot: return "немає такого слота"
        case .offset: return "неочікуваний зсув"
        case .flash: return "помилка запису у flash"
        case .crc: return "контрольна сума не збіглася"
        case .header: return "пошкоджений заголовок фото"
        case .state: return "годинник зайнятий або не чекає цих даних"
        }
    }
}

public enum OpenE87Limits {
    public static let protocolVersion: UInt8 = 1
    public static let maxChunk = 480
    public static let photoSlots = 3
    public static let brightnessLevels = [10, 30, 50, 75, 100]
    public static let timeoutSeconds = [10, 15, 30, 60]
    public static let minValidUTC: UInt32 = 1_704_067_200 // 2024-01-01
}

public enum WatchFace: UInt8, CaseIterable, Identifiable {
    case digital = 0, analog, photo
    public var id: UInt8 { rawValue }
    public var title: String {
        switch self {
        case .digital: return "Цифровий"
        case .analog: return "Стрілки"
        case .photo: return "Фото"
        }
    }
}

public enum DSTRule: UInt8 { case none = 0, eu, us }

/// Reply to HELLO (opcode 0xF8), 20 bytes.
public struct WatchStatus: Equatable {
    public var protocolVersion: UInt8
    public var firmware: String
    public var battery: UInt8
    public var charging: Bool
    public var slots: UInt8
    public var validMask: UInt8
    public var face: UInt8
    public var brightnessIndex: UInt8
    public var timeoutIndex: UInt8
    public var tzOffsetMinutes: Int16
    public var dstRule: UInt8
    public var timeValid: Bool
    public var utc: UInt32
    public var wallpaper: UInt8 // 0xFF = none

    public init?(_ b: [UInt8]) {
        guard b.count >= 20 else { return nil }
        protocolVersion = b[0]
        firmware = "\(b[1]).\(b[2]).\(b[3])"
        battery = b[4]
        charging = b[5] != 0
        slots = b[6]
        validMask = b[7]
        face = b[8]
        brightnessIndex = b[9]
        timeoutIndex = b[10]
        tzOffsetMinutes = Int16(bitPattern: UInt16(b[11]) | UInt16(b[12]) << 8)
        dstRule = b[13]
        timeValid = b[14] != 0
        utc = le32(b, 15)
        wallpaper = b[19]
    }

    public func slotHasPhoto(_ slot: Int) -> Bool { validMask >> slot & 1 == 1 }
}

public struct WatchSettings: Equatable {
    public var brightnessIndex: UInt8 = 2
    public var timeoutIndex: UInt8 = 1
    public var face: WatchFace = .digital
    public var wallpaper: UInt8 = 0xFF
    public var hour12 = false
    public var slideshowSeconds: UInt8 = 5

    public init() {}

    public init(from s: WatchStatus) {
        brightnessIndex = min(s.brightnessIndex, 4)
        timeoutIndex = min(s.timeoutIndex, 3)
        face = WatchFace(rawValue: s.face) ?? .digital
        wallpaper = s.wallpaper
    }

    public var isValid: Bool {
        brightnessIndex < 5 && timeoutIndex < 4 && (2...60).contains(slideshowSeconds) &&
            (wallpaper == 0xFF || Int(wallpaper) < OpenE87Limits.photoSlots)
    }
}

/// Builders for every request; they mirror the length checks in dw_proto.c.
public enum OpenE87Request {
    public static func hello() -> QixFrame { QixFrame(cmd: OpenE87Cmd.hello.rawValue) }

    public static func setTime(utc: UInt32, offsetMinutes: Int16, dst: DSTRule) -> QixFrame {
        let o = UInt16(bitPattern: offsetMinutes)
        return QixFrame(cmd: OpenE87Cmd.setTime.rawValue,
                        payload: putLE32(utc) + [UInt8(o & 0xFF), UInt8(o >> 8), dst.rawValue])
    }

    public static func settings(_ s: WatchSettings) -> QixFrame {
        QixFrame(cmd: OpenE87Cmd.settings.rawValue,
                 payload: [s.brightnessIndex, s.timeoutIndex, s.face.rawValue, s.wallpaper,
                           s.hour12 ? 1 : 0, s.slideshowSeconds])
    }

    public static func photoBegin(slot: UInt8, length: UInt32, crc: UInt32) -> QixFrame {
        QixFrame(cmd: OpenE87Cmd.photoBegin.rawValue, payload: [slot] + putLE32(length) + putLE32(crc))
    }

    public static func photoData(slot: UInt8, offset: UInt32, bytes: ArraySlice<UInt8>) -> QixFrame {
        QixFrame(cmd: OpenE87Cmd.photoData.rawValue, payload: [slot] + putLE32(offset) + Array(bytes))
    }

    public static func photoEnd(slot: UInt8) -> QixFrame { QixFrame(cmd: OpenE87Cmd.photoEnd.rawValue, payload: [slot]) }
    public static func photoDelete(slot: UInt8) -> QixFrame { QixFrame(cmd: OpenE87Cmd.photoDelete.rawValue, payload: [slot]) }
}

/// Maps a phone time zone to the watch model: standard offset + DST rule.
/// The watch only knows the EU and US rules; other zones that observe DST get the
/// current offset and must be synced again after the change (the app does this on connect).
public func watchTimeZone(_ tz: TimeZone, at date: Date) -> (offsetMinutes: Int16, dst: DSTRule) {
    let dstNow = tz.daylightSavingTimeOffset(for: date)
    let standard = (tz.secondsFromGMT(for: date) - Int(dstNow)) / 60
    let id = tz.identifier
    let observes = tz.nextDaylightSavingTimeTransition(after: date) != nil
    if observes && id.hasPrefix("Europe/") && !["Europe/Moscow", "Europe/Minsk", "Europe/Istanbul"].contains(id) {
        return (Int16(standard), .eu)
    }
    if observes && id.hasPrefix("America/") && !id.hasPrefix("America/Santiago") &&
        !id.hasPrefix("America/Asuncion") && !id.hasPrefix("America/Havana") {
        return (Int16(standard), .us)
    }
    return (Int16(tz.secondsFromGMT(for: date) / 60), .none)
}

func putLE32(_ v: UInt32) -> [UInt8] {
    [UInt8(v & 0xFF), UInt8(v >> 8 & 0xFF), UInt8(v >> 16 & 0xFF), UInt8(v >> 24)]
}

func le32(_ b: [UInt8], _ i: Int) -> UInt32 {
    UInt32(b[i]) | UInt32(b[i + 1]) << 8 | UInt32(b[i + 2]) << 16 | UInt32(b[i + 3]) << 24
}
