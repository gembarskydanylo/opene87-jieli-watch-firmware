import CoreBluetooth
import Foundation

/// CoreBluetooth side: finds the E87, keeps it connected, and talks the OpenE87 protocol
/// over the Qix FD00 service (write FD02, notify FD01).
///
/// Safety: nothing is ever written to the watch unless the user switched on
/// "OpenE87 on the watch" for this device AND the watch answered HELLO with a valid
/// OpenE87 status block. On the stock E87 firmware the app only scans, connects and reads
/// the GATT layout for diagnostics.
final class WatchLink: NSObject, ObservableObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    struct Found: Identifiable, Equatable {
        let id: UUID
        var name: String
        var rssi: Int
        var manufacturer: String
        var lastSeen: Date
    }

    enum LinkState: Equatable { case off, idle, scanning, connecting, connected, ready }

    // The Qix service is 128-bit (qix-ble: C2E6FD00-E966-1000-8000-BEF9C223DF6A). Only the
    // advertisement carries the bare 16-bit 0xFD00. TEST-004 fix: TEST-003 used the 16-bit
    // form here, which CoreBluetooth expands to 0000FD00-0000-1000-8000-00805F9B34FB and
    // would never match the GATT service.
    static let qixService = CBUUID(string: "C2E6FD00-E966-1000-8000-BEF9C223DF6A")
    static let qixNotify = CBUUID(string: "C2E6FD01-E966-1000-8000-BEF9C223DF6A")
    static let qixWrite = CBUUID(string: "C2E6FD02-E966-1000-8000-BEF9C223DF6A")
    /// Same rule as the Flutter app (OpenE87Gatt.namePrefix): only a device that advertises
    /// a name starting with "OpenE87" ever receives a write (CCCD or Qix). Stock E87 firmware
    /// advertises its config name and is therefore read-only for the app.
    static let opene87NamePrefix = "OpenE87"
    static func isOpenE87Name(_ n: String) -> Bool { n.hasPrefix(opene87NamePrefix) }
    static let companyID: UInt16 = 0x6DB3

    @Published private(set) var state: LinkState = .off
    @Published private(set) var found: [Found] = []
    @Published private(set) var status: WatchStatus?
    @Published private(set) var services: [String] = []
    @Published private(set) var rssi: Int?
    @Published private(set) var log: [String] = []
    @Published private(set) var upload: UploadSession?
    @Published var lastError: String?
    @Published var opene87Enabled: Bool {
        didSet {
            UserDefaults.standard.set(opene87Enabled, forKey: "opene87Enabled")
            if opene87Enabled, state == .connected { startOpenE87() }
        }
    }
    @Published var autoTimeSync: Bool {
        didSet { UserDefaults.standard.set(autoTimeSync, forKey: "autoTimeSync") }
    }

    private var central: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var writeChar: CBCharacteristic?
    private var notifyChar: CBCharacteristic?
    private var decoder = QixStreamDecoder()
    private var userDisconnect = false

    // One request in flight (the watch has a single mailbox).
    private struct Pending {
        let frame: QixFrame
        let reply: UInt8
        let done: (Result<QixFrame, Error>) -> Void
        var attempts: Int
    }
    private var queue: [Pending] = []
    private var inFlight: Pending?
    private var timer: Timer?
    private var outBytes: [UInt8] = []
    private var uploadDone: ((Result<Void, Error>) -> Void)?

    var rememberedID: UUID? {
        get { UserDefaults.standard.string(forKey: "watchID").flatMap(UUID.init(uuidString:)) }
        set { UserDefaults.standard.set(newValue?.uuidString, forKey: "watchID") }
    }

    var connectedName: String? { peripheral?.name }

    /// Advertised local name of the remembered watch, saved when the user picked it.
    private var rememberedName: String {
        get { UserDefaults.standard.string(forKey: "watchName") ?? "" }
        set { UserDefaults.standard.set(newValue, forKey: "watchName") }
    }

    override init() {
        opene87Enabled = UserDefaults.standard.bool(forKey: "opene87Enabled")
        autoTimeSync = UserDefaults.standard.object(forKey: "autoTimeSync") as? Bool ?? true
        super.init()
        central = CBCentralManager(delegate: self, queue: .main,
                                   options: [CBCentralManagerOptionShowPowerAlertKey: true])
    }

    // MARK: - Public actions

    func scan() {
        guard central.state == .poweredOn else { lastError = "Bluetooth вимкнений або немає дозволу"; return }
        found.removeAll()
        central.scanForPeripherals(withServices: nil, options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        state = peripheral == nil ? .scanning : state
        note("Пошук E87…")
    }

    func stopScan() {
        central.stopScan()
        if state == .scanning { state = .idle }
    }

    func connect(_ id: UUID) {
        guard let p = central.retrievePeripherals(withIdentifiers: [id]).first else { return }
        stopScan()
        rememberedID = id
        rememberedName = found.first { $0.id == id }?.name ?? ""
        userDisconnect = false
        attach(p)
    }

    func disconnect(forget: Bool) {
        userDisconnect = true
        if forget { rememberedID = nil }
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        reset()
        peripheral = nil
        state = .idle
    }

    func refreshStatus() {
        send(OpenE87Request.hello(), reply: OpenE87Cmd.hello.reply) { [weak self] r in
            guard let self else { return }
            if case .success(let f) = r, let s = WatchStatus(f.payload) { self.status = s }
        }
    }

    func syncTime(_ done: ((Bool) -> Void)? = nil) {
        let now = Date()
        let tz = watchTimeZone(.current, at: now)
        let utc = UInt32(now.timeIntervalSince1970.rounded())
        send(OpenE87Request.setTime(utc: utc, offsetMinutes: tz.offsetMinutes, dst: tz.dst),
             reply: OpenE87Cmd.setTime.reply) { [weak self] r in
            let ok = self?.check(r, "Час") ?? false
            if ok { self?.note("Час надіслано: \(TimeZone.current.identifier), DST \(tz.dst)") ; self?.refreshStatus() }
            done?(ok)
        }
    }

    func apply(_ s: WatchSettings, _ done: ((Bool) -> Void)? = nil) {
        guard s.isValid else { lastError = "Неправильні налаштування"; return }
        send(OpenE87Request.settings(s), reply: OpenE87Cmd.settings.reply) { [weak self] r in
            let ok = self?.check(r, "Налаштування") ?? false
            if ok { self?.refreshStatus() }
            done?(ok)
        }
    }

    func deletePhoto(slot: UInt8) {
        send(OpenE87Request.photoDelete(slot: slot), reply: OpenE87Cmd.photoDelete.reply) { [weak self] r in
            if self?.check(r, "Видалення") == true { self?.refreshStatus() }
        }
    }

    func sendPhoto(_ blob: [UInt8], slot: UInt8, done: @escaping (Result<Void, Error>) -> Void) {
        guard state == .ready, upload == nil || upload!.isFinished else {
            done(.failure(LinkError.notReady)); return
        }
        guard PhotoBlob.validate(blob) else { done(.failure(OpenE87Status.header)); return }
        let maxWrite = writeLength()
        // Keep one data frame (6 + 5 + chunk) inside one BLE write when the MTU allows.
        let chunk = maxWrite >= 64 ? maxWrite - 11 : OpenE87Limits.maxChunk
        upload = UploadSession(slot: slot, blob: blob, preferredChunk: chunk)
        uploadDone = done
        note("Фото → слот \(slot + 1): \(blob.count) Б, блок \(min(chunk, OpenE87Limits.maxChunk)) Б")
        stepUpload()
    }

    func cancelUpload() {
        upload = nil
        uploadDone?(.failure(LinkError.cancelled))
        uploadDone = nil
    }

    enum LinkError: Error, CustomStringConvertible {
        case notReady, timeout, cancelled, notOpenE87
        var description: String {
            switch self {
            case .notReady: return "годинник не готовий"
            case .timeout: return "годинник не відповів"
            case .cancelled: return "скасовано"
            case .notOpenE87: return "на годиннику не OpenE87"
            }
        }
    }

    // MARK: - Upload driver

    private func stepUpload() {
        guard var u = upload else { return }
        if u.isFinished {
            switch u.phase {
            case .done:
                note("Фото записано за \(u.busyRetries) повторів зайнятості")
                uploadDone?(.success(()))
                refreshStatus()
            case .failed(let why):
                note("Фото: помилка — \(why)")
                lastError = "Фото не передано: \(why)"
                uploadDone?(.failure(OpenE87Status.state))
            default: break
            }
            uploadDone = nil
            return
        }
        guard let frame = u.request() else { return }
        let reply = frame.cmd | 0x08
        let busyBefore = u.busyRetries
        send(frame, reply: reply) { [weak self] r in
            guard let self, self.upload != nil else { return }
            switch r {
            case .success(let f):
                u.handle(f)
                self.upload = u
                // The watch was busy: give its UI loop a moment before the same frame again.
                let delay = u.busyRetries > busyBefore ? 0.05 : 0
                DispatchQueue.main.asyncAfter(deadline: .now() + delay) { self.stepUpload() }
            case .failure(let e):
                self.upload = nil
                self.lastError = "Фото не передано: \(e)"
                self.uploadDone?(.failure(e))
                self.uploadDone = nil
            }
        }
    }

    // MARK: - Request queue

    private func send(_ f: QixFrame, reply: UInt8, done: @escaping (Result<QixFrame, Error>) -> Void) {
        guard state == .ready || (f.cmd == OpenE87Cmd.hello.rawValue && state == .connected) else {
            done(.failure(LinkError.notReady)); return
        }
        queue.append(Pending(frame: f, reply: reply, done: done, attempts: 0))
        pump()
    }

    private func pump() {
        guard inFlight == nil, !queue.isEmpty else { return }
        var p = queue.removeFirst()
        p.attempts += 1
        inFlight = p
        transmit(p.frame.encode())
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 2.5, repeats: false) { [weak self] _ in self?.timedOut() }
    }

    private func timedOut() {
        guard let p = inFlight else { return }
        inFlight = nil
        if p.attempts < 3 {
            note("Немає відповіді на 0x\(String(p.frame.cmd, radix: 16)), повтор \(p.attempts)")
            queue.insert(p, at: 0)
            pump()
        } else {
            p.done(.failure(LinkError.timeout))
            pump()
        }
    }

    private func complete(with f: QixFrame) {
        guard let p = inFlight, f.cmd == p.reply else {
            note("Кадр 0x\(String(f.cmd, radix: 16)) без запиту (\(f.payload.count) Б)")
            return
        }
        timer?.invalidate()
        inFlight = nil
        p.done(.success(f))
        pump()
    }

    private func writeLength() -> Int {
        guard let p = peripheral, let c = writeChar else { return 20 }
        let type: CBCharacteristicWriteType = c.properties.contains(.writeWithoutResponse) ? .withoutResponse : .withResponse
        return max(20, min(p.maximumWriteValueLength(for: type), 509))
    }

    private func transmit(_ bytes: [UInt8]) {
        outBytes += bytes
        drain()
    }

    private func drain() {
        guard let p = peripheral, let c = writeChar else { outBytes.removeAll(); return }
        let noResp = c.properties.contains(.writeWithoutResponse)
        let n = writeLength()
        while !outBytes.isEmpty {
            if noResp && !p.canSendWriteWithoutResponse { return } // resumed in peripheralIsReady
            let part = Array(outBytes.prefix(n))
            outBytes.removeFirst(part.count)
            p.writeValue(Data(part), for: c, type: noResp ? .withoutResponse : .withResponse)
        }
    }

    private func check(_ r: Result<QixFrame, Error>, _ what: String) -> Bool {
        switch r {
        case .success(let f):
            let st = OpenE87Status(rawValue: f.payload.first ?? 0xFF) ?? .args
            if st == .ok { return true }
            lastError = "\(what): \(st)"
        case .failure(let e):
            lastError = "\(what): \(e)"
        }
        return false
    }

    // MARK: - Connection

    private func attach(_ p: CBPeripheral) {
        reset()
        peripheral = p
        p.delegate = self
        state = .connecting
        note("Підключення до \(p.name ?? p.identifier.uuidString)…")
        central.connect(p, options: nil) // no timeout on iOS: also serves as auto-reconnect
    }

    private func reset() {
        timer?.invalidate()
        inFlight?.done(.failure(LinkError.notReady))
        queue.forEach { $0.done(.failure(LinkError.notReady)) }
        queue.removeAll()
        inFlight = nil
        outBytes.removeAll()
        decoder = QixStreamDecoder()
        writeChar = nil
        notifyChar = nil
        services = []
        status = nil
        if upload != nil { cancelUpload() }
    }

    private func startOpenE87() {
        guard WatchLink.isOpenE87Name(rememberedName) else {
            if opene87Enabled { note("«\(rememberedName)» — не прошивка OpenE87, запис заборонено") }
            return
        }
        guard opene87Enabled, let p = peripheral, let n = notifyChar, writeChar != nil else {
            if opene87Enabled && state == .connected && services.count > 0 && writeChar == nil {
                lastError = "Сервіс FD00 не знайдено: на годиннику не прошивка OpenE87"
            }
            return
        }
        if !n.isNotifying { p.setNotifyValue(true, for: n); return } // continues in didUpdateNotificationState
        send(OpenE87Request.hello(), reply: OpenE87Cmd.hello.reply) { [weak self] r in
            guard let self else { return }
            guard case .success(let f) = r, let s = WatchStatus(f.payload),
                  s.protocolVersion == OpenE87Limits.protocolVersion else {
                self.lastError = "Годинник не відповів як OpenE87"
                self.note("HELLO без правильної відповіді — запис вимкнено")
                return
            }
            self.status = s
            self.state = .ready
            self.note("OpenE87 \(s.firmware), батарея \(s.battery)%")
            if self.autoTimeSync { self.syncTime() }
        }
    }

    func centralManagerDidUpdateState(_ c: CBCentralManager) {
        if c.state == .poweredOn {
            state = .idle
            if let id = rememberedID, let p = c.retrievePeripherals(withIdentifiers: [id]).first {
                attach(p)
            } else {
                scan()
            }
        } else {
            reset()
            state = .off
            note("Bluetooth: стан \(c.state.rawValue)")
        }
    }

    func centralManager(_ c: CBCentralManager, didDiscover p: CBPeripheral,
                        advertisementData ad: [String: Any], rssi: NSNumber) {
        let name = ad[CBAdvertisementDataLocalNameKey] as? String ?? p.name ?? ""
        var company = ""
        if let m = ad[CBAdvertisementDataManufacturerDataKey] as? Data, m.count >= 2 {
            let id = UInt16(m[m.startIndex]) | UInt16(m[m.startIndex + 1]) << 8
            company = String(format: "0x%04X", id)
            if id != WatchLink.companyID && name != "E87" { return }
        } else if name != "E87" && !name.uppercased().contains("OPENE87") {
            return
        }
        let r = rssi.intValue == 127 ? -100 : rssi.intValue
        if let i = found.firstIndex(where: { $0.id == p.identifier }) {
            found[i].rssi = r
            found[i].lastSeen = Date()
            if !name.isEmpty { found[i].name = name }
        } else {
            found.append(Found(id: p.identifier, name: name.isEmpty ? "E87?" : name, rssi: r,
                               manufacturer: company, lastSeen: Date()))
            note("Знайдено \(name) \(company) RSSI \(r)")
        }
    }

    func centralManager(_ c: CBCentralManager, didConnect p: CBPeripheral) {
        state = .connected
        note("Підключено")
        p.readRSSI()
        p.discoverServices(nil)
    }

    func centralManager(_ c: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        note("Не вдалося підключитися: \(error?.localizedDescription ?? "?")")
        if !userDisconnect { attach(p) }
    }

    func centralManager(_ c: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        note("Відключено\(error.map { ": \($0.localizedDescription)" } ?? "")")
        if userDisconnect || p.identifier != peripheral?.identifier { return }
        attach(p) // waits until the watch is back in range
    }

    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        for s in p.services ?? [] { p.discoverCharacteristics(nil, for: s) }
    }

    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor s: CBService, error: Error?) {
        let chars = (s.characteristics ?? []).map { "\($0.uuid.uuidString)[\(props($0.properties))]" }
        services.append("\(s.uuid.uuidString): \(chars.joined(separator: " "))")
        if s.uuid == WatchLink.qixService {
            writeChar = s.characteristics?.first { $0.uuid == WatchLink.qixWrite }
            notifyChar = s.characteristics?.first { $0.uuid == WatchLink.qixNotify }
            note("FD00 знайдено, запис \(writeLength()) Б")
            startOpenE87()
        }
    }

    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        if c.uuid == WatchLink.qixNotify && c.isNotifying { startOpenE87() }
    }

    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        guard c.uuid == WatchLink.qixNotify, let v = c.value else { return }
        for f in decoder.feed([UInt8](v)) { complete(with: f) }
    }

    func peripheralIsReady(toSendWriteWithoutResponse p: CBPeripheral) { drain() }

    func peripheral(_ p: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        if let error { note("Помилка запису: \(error.localizedDescription)") }
    }

    func peripheral(_ p: CBPeripheral, didReadRSSI RSSI: NSNumber, error: Error?) {
        rssi = RSSI.intValue
        if state != .idle && state != .off {
            DispatchQueue.main.asyncAfter(deadline: .now() + 5) { [weak p] in p?.readRSSI() }
        }
    }

    private func props(_ p: CBCharacteristicProperties) -> String {
        var s = ""
        if p.contains(.read) { s += "R" }
        if p.contains(.write) { s += "W" }
        if p.contains(.writeWithoutResponse) { s += "w" }
        if p.contains(.notify) { s += "N" }
        if p.contains(.indicate) { s += "I" }
        return s
    }

    private func note(_ s: String) {
        let t = DateFormatter.localizedString(from: Date(), dateStyle: .none, timeStyle: .medium)
        log.append("\(t) \(s)")
        if log.count > 400 { log.removeFirst(log.count - 400) }
    }
}
