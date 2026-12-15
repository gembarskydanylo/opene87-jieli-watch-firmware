// Host tests for the iPhone app core (Core/*.swift), run on macOS by run.sh.
import CoreGraphics
import Foundation

var checks = 0
var failures = 0
func check(_ c: @autoclosure () -> Bool, _ what: String, line: Int = #line) {
    checks += 1
    if !c() { failures += 1; print("FAIL line \(line): \(what)") }
}

func hex(_ b: [UInt8]) -> String { b.map { String(format: "%02X", $0) }.joined(separator: " ") }

// MARK: Qix framing (vector from qix-ble tests/test_frame.py)
do {
    let f = QixFrame(cmd: 0xC0, payload: [1, 2, 3])
    check(f.encode() == [0x9E, 0xC9, 0x00, 0xC0, 0x03, 0x00, 1, 2, 3], "qix encode vector \(hex(f.encode()))")
    check(QixFrame(cmd: 0xA6).encode() == [0x9E, 0xA6, 0, 0xA6, 0, 0], "qix empty")
    var d = QixStreamDecoder()
    let a = QixFrame(cmd: 0xF8, payload: Array(0..<20)).encode()
    let b = QixFrame(cmd: 0xF9, payload: [0]).encode()
    var bad = QixFrame(cmd: 0xFA, payload: [9]).encode(); bad[1] ^= 0x55
    let stream = [0x00, 0x9E, 0x01] + a + bad + b // garbage, fake magic, frame, bad frame, frame
    var got: [QixFrame] = []
    for i in stride(from: 0, to: stream.count, by: 5) { got += d.feed(Array(stream[i..<min(i + 5, stream.count)])) }
    check(got.count == 2 && got[0].cmd == 0xF8 && got[0].payload == Array(0..<20) && got[1].cmd == 0xF9,
          "qix stream reassembly \(got.map { $0.cmd })")
    var big = QixStreamDecoder()
    let long = QixFrame(cmd: 0xF4, payload: [UInt8](repeating: 7, count: 485)).encode()
    check(big.feed(Array(long.prefix(100))).isEmpty && big.feed(Array(long.dropFirst(100))).count == 1, "long frame split")
}

// MARK: CRC and geometry
check(CRC32.compute(Array("123456789".utf8)) == 0xCBF4_3926, "crc32 check value")
check(PhotoBlob.payloadLength(360) == 203_560, "payload 360 = \(PhotoBlob.payloadLength(360))")
check(PhotoBlob.payloadLength(180) == 50_896, "payload 180 = \(PhotoBlob.payloadLength(180))")
check(PhotoBlob.x0(360, 179) == 0 && PhotoBlob.x0(360, 0) > 150, "x0 extremes")
check(PhotoBlob.headerLength + PhotoBlob.payloadLength(360) <= PhotoBlob.slotSize, "fits slot")
check(PhotoBlob.rgb565(255, 255, 255, x: 3, y: 3, dither: true) == 0xFFFF, "white saturates")
check(PhotoBlob.rgb565(0, 0, 0, x: 0, y: 0, dither: true) == 0, "black")
check(PhotoBlob.rgb565(255, 0, 0, x: 0, y: 0, dither: false) == 0xF800, "red")

// MARK: Requests (lengths match dw_proto.c checks)
check(OpenE87Request.setTime(utc: 1_797_111_519, offsetMinutes: 120, dst: .eu).payload ==
      [0xDF, 0xBE, 0x1D, 0x6B, 120, 0, 1], "set_time bytes")
check(OpenE87Request.setTime(utc: 1, offsetMinutes: -300, dst: .us).payload[4...5] == [0xD4, 0xFE], "negative tz")
check(OpenE87Request.settings(WatchSettings()).payload.count == 6, "settings len")
check(OpenE87Request.photoBegin(slot: 1, length: 5, crc: 6).payload.count == 9, "begin len")
check(OpenE87Cmd.photoData.reply == 0xFC && OpenE87Cmd.hello.reply == 0xF8, "reply opcodes")
var st = WatchSettings(); st.slideshowSeconds = 1
check(!st.isValid, "slideshow lower bound")

// MARK: Status block
do {
    var b = [UInt8](repeating: 0, count: 20)
    b[0] = 1; b[1] = 0; b[2] = 3; b[3] = 0; b[4] = 87; b[5] = 1; b[6] = 3; b[7] = 0b101
    b[11] = 0xD4; b[12] = 0xFE; b[13] = 2; b[14] = 1; b[15...18] = [0xDF, 0xBE, 0x1D, 0x6B]; b[19] = 2
    let s = WatchStatus(b)!
    check(s.firmware == "0.3.0" && s.battery == 87 && s.charging && s.slotHasPhoto(0) && !s.slotHasPhoto(1) &&
          s.slotHasPhoto(2) && s.tzOffsetMinutes == -300 && s.utc == 1_797_111_519 && s.wallpaper == 2, "status parse")
    check(WatchStatus(Array(b.prefix(19))) == nil, "short status rejected")
}

// MARK: Time zones
do {
    let winter = Date(timeIntervalSince1970: 1_797_111_519) // 2026-12-12
    let summer = Date(timeIntervalSince1970: 1_783_000_000) // 2026-07-02
    for (id, off, rule) in [("Europe/Kyiv", 120, DSTRule.eu), ("Europe/Brussels", 60, .eu), ("Europe/London", 0, .eu),
                            ("America/New_York", -300, .us), ("America/Los_Angeles", -480, .us),
                            ("Asia/Tokyo", 540, .none), ("UTC", 0, .none), ("America/Phoenix", -420, .none)] {
        let tz = TimeZone(identifier: id)!
        for d in [winter, summer] {
            let r = watchTimeZone(tz, at: d)
            check(r.offsetMinutes == off && r.dst == rule, "\(id) \(d): \(r)")
        }
    }
    let syd = watchTimeZone(TimeZone(identifier: "Australia/Sydney")!, at: winter)
    check(syd.offsetMinutes == 660 && syd.dst == .none, "Sydney summer = current offset, no rule: \(syd)")
}

// MARK: Upload state machine against a simulated watch
struct FakeWatch {
    var next = 0, len = 0, busyEvery = 0, n = 0, dropEvery = 0, stored: [UInt8] = []
    var crc: UInt32 = 0
    mutating func reply(_ f: QixFrame) -> QixFrame? {
        n += 1
        if busyEvery > 0 && n % busyEvery == 0 { return QixFrame(cmd: f.cmd | 8, payload: [7]) }
        let p = f.payload
        switch f.cmd {
        case 0xF3:
            len = Int(le32(p, 1)); crc = le32(p, 5); next = 0; stored = []
            return QixFrame(cmd: 0xFB, payload: [0, 0xE0, 0x01])
        case 0xF4:
            let off = Int(le32(p, 1))
            if off != next { return QixFrame(cmd: 0xFC, payload: [3] + putLE32(UInt32(next))) }
            stored += p[5...]; next += p.count - 5
            let r = QixFrame(cmd: 0xFC, payload: [0] + putLE32(UInt32(next)))
            if dropEvery > 0 && n % dropEvery == 0 { return nil } // reply lost, phone resends
            return r
        case 0xF5:
            return QixFrame(cmd: 0xFD, payload: [next == len && CRC32.compute(stored) == crc ? 0 : 5])
        default: return nil
        }
    }
}

func runUpload(_ blob: [UInt8], watch w: inout FakeWatch, chunk: Int) -> UploadSession {
    var u = UploadSession(slot: 0, blob: blob, preferredChunk: chunk)
    var guardCount = 0
    while !u.isFinished && guardCount < 100_000 {
        guardCount += 1
        guard let req = u.request() else { break }
        if let r = w.reply(req) { u.handle(r) } // nil = timeout -> same request again
    }
    return u
}

do {
    let rgba = (0..<(180 * 180)).flatMap { i -> [UInt8] in [UInt8(i % 180), UInt8(i / 180), 77, 255] }
    let blob = PhotoBlob.encode(rgba: rgba, diameter: 180)
    check(PhotoBlob.validate(blob), "blob 180 validates")
    var w = FakeWatch()
    var u = runUpload(blob, watch: &w, chunk: 480)
    check(u.phase == .done && w.stored == blob, "upload plain")
    w = FakeWatch(busyEvery: 7)
    u = runUpload(blob, watch: &w, chunk: 170)
    check(u.phase == .done && w.stored == blob && u.busyRetries > 0 && u.chunk == 170, "upload busy + small MTU")
    w = FakeWatch(dropEvery: 5)
    u = runUpload(blob, watch: &w, chunk: 480)
    check(u.phase == .done && w.stored == blob && u.offsetResyncs > 0, "upload with lost replies (resync \(u.offsetResyncs))")
    var u2 = UploadSession(slot: 2, blob: blob)
    _ = u2.handle(QixFrame(cmd: 0xFB, payload: [2, 0, 0]))
    check(u2.phase == .failed(OpenE87Status.slot.description), "begin error")
    var u3 = UploadSession(slot: 0, blob: blob)
    check(!u3.handle(QixFrame(cmd: 0xF9, payload: [0])), "foreign reply ignored")
    var corrupt = blob; corrupt[100] ^= 1
    check(!PhotoBlob.validate(corrupt), "corrupt blob rejected")
}

// MARK: Image crop
func solidImage(width: Int, height: Int, left: (UInt8, UInt8, UInt8), right: (UInt8, UInt8, UInt8)) -> CGImage {
    var px = [UInt8](repeating: 255, count: width * height * 4)
    for y in 0..<height { for x in 0..<width {
        let c = x < width / 2 ? left : right
        let i = (y * width + x) * 4
        px[i] = c.0; px[i + 1] = c.1; px[i + 2] = c.2
    } }
    let ctx = CGContext(data: &px, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                        space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    return ctx.makeImage()!
}
do {
    let img = solidImage(width: 800, height: 400, left: (255, 0, 0), right: (0, 0, 255))
    let r = ImagePrep.render(img, crop: CropState(), diameter: 360)!
    let px = { (x: Int, y: Int) -> [UInt8] in Array(r[((y * 360 + x) * 4)..<((y * 360 + x) * 4 + 3)]) }
    check(px(90, 180)[0] > 240 && px(90, 180)[2] < 15, "left half red \(px(90, 180))")
    check(px(270, 180)[2] > 240 && px(270, 180)[0] < 15, "right half blue \(px(270, 180))")
    // Pan fully right: the image's left (red) part fills the circle.
    var c = CropState(zoom: 1, offset: CGPoint(x: 5, y: 0))
    c.clamp(imageSize: CGSize(width: 800, height: 400))
    check(abs(c.offset.x - 0.5) < 1e-9 && c.offset.y == 0, "clamp offset \(c.offset)")
    let r2 = ImagePrep.render(img, crop: c, diameter: 360)!
    check(r2[(180 * 360 + 300) * 4] > 240, "panned shows red at right side")
    let blob = ImagePrep.blob(img, crop: CropState(), small: false)!
    check(PhotoBlob.validate(blob) && blob.count == 16 + 203_560, "image -> blob")
    let back = ImagePrep.preview(blob)!
    check(back.width == 360, "preview decodes")
    var z = CropState(zoom: 9); z.clamp(imageSize: CGSize(width: 10, height: 10))
    check(z.zoom == 4, "zoom clamp")
}

// MARK: Interop files for the C firmware harness
let args = CommandLine.arguments
if args.count == 3 && args[1] == "gen" {
    let dir = URL(fileURLWithPath: args[2])
    // Plain gradient without dithering, so the C side can recompute every pixel.
    let rgba360 = (0..<(360 * 360)).flatMap { i -> [UInt8] in
        let x = i % 360, y = i / 360
        return [UInt8(x & 255), UInt8(y & 255), UInt8((x + y) & 255), 255]
    }
    let big = PhotoBlob.encode(rgba: rgba360, diameter: 360, dither: false)
    let rgba180 = (0..<(180 * 180)).flatMap { i -> [UInt8] in [UInt8(i % 180), 0, UInt8(i / 180), 255] }
    let small = PhotoBlob.encode(rgba: rgba180, diameter: 180, dither: false)
    var frames: [UInt8] = OpenE87Request.hello().encode()
    frames += OpenE87Request.setTime(utc: 1_797_111_519, offsetMinutes: 120, dst: .eu).encode()
    for (slot, blob) in [(UInt8(0), big), (UInt8(1), small)] {
        // The phone runs stop-and-wait; replies are all OK here, so offsets are known.
        var u = UploadSession(slot: slot, blob: blob, preferredChunk: slot == 0 ? 480 : 233)
        var fw = FakeWatch()
        while let req = u.request() {
            frames += req.encode()
            u.handle(fw.reply(req)!)
        }
    }
    var s = WatchSettings(); s.face = .photo; s.wallpaper = 0; s.brightnessIndex = 3
    frames += OpenE87Request.settings(s).encode()
    frames += OpenE87Request.photoDelete(slot: 1).encode()
    frames += OpenE87Request.hello().encode()
    try! Data(frames).write(to: dir.appendingPathComponent("frames.bin"))
    try! Data(big).write(to: dir.appendingPathComponent("blob360.bin"))
    try! Data(small).write(to: dir.appendingPathComponent("blob180.bin"))
    try! Data(PhotoBlob.encode(rgba: rgba360, diameter: 360, dither: true))
        .write(to: dir.appendingPathComponent("blob360d.bin"))
    print("gen: \(frames.count) bytes of frames")
} else if args.count == 3 && args[1] == "check" {
    let dir = URL(fileURLWithPath: args[2])
    let raw = [UInt8](try! Data(contentsOf: dir.appendingPathComponent("replies.bin")))
    var d = QixStreamDecoder()
    let replies = d.feed(raw)
    let nonStatus = replies.filter { $0.cmd != 0xF8 }
    check(nonStatus.allSatisfy { $0.payload.first == 0 }, "all firmware replies OK")
    check(replies.first?.cmd == 0xF8 && replies.last?.cmd == 0xF8, "hello first and last")
    if let last = replies.last, let s = WatchStatus(last.payload) {
        check(s.protocolVersion == 1 && s.validMask == 0b001 && s.wallpaper == 0 && s.face == 2 &&
              s.brightnessIndex == 3 && s.tzOffsetMinutes == 120 && s.dstRule == 1 && s.timeValid &&
              s.utc >= 1_797_111_519, "final status from firmware \(s)")
    } else { check(false, "final status") }
    check(d.droppedBytes == 0, "no garbage in reply stream")
    print("check: \(replies.count) replies from the firmware")
}

print(failures == 0 ? "ALL IOS CORE TESTS PASS (\(checks) checks)" : "\(failures) of \(checks) checks FAILED")
exit(failures == 0 ? 0 : 1)
