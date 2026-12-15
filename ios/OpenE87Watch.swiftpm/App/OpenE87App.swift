import SwiftUI

@main
struct OpenE87App: App {
    @StateObject private var link = WatchLink()

    var body: some Scene {
        WindowGroup {
            TabView {
                WatchView().tabItem { Label("Годинник", systemImage: "applewatch") }
                PhotoView().tabItem { Label("Фото", systemImage: "photo") }
                SettingsView().tabItem { Label("Налаштування", systemImage: "gearshape") }
                DiagnosticsView().tabItem { Label("Діагностика", systemImage: "antenna.radiowaves.left.and.right") }
            }
            .environmentObject(link)
            .alert("OpenE87", isPresented: Binding(get: { link.lastError != nil },
                                                       set: { if !$0 { link.lastError = nil } })) {
                Button("OK") { link.lastError = nil }
            } message: {
                Text(link.lastError ?? "")
            }
        }
    }
}

extension WatchLink.LinkState {
    var title: String {
        switch self {
        case .off: return "Bluetooth вимкнений"
        case .idle: return "Не підключено"
        case .scanning: return "Пошук…"
        case .connecting: return "Підключення…"
        case .connected: return "Підключено (лише читання)"
        case .ready: return "OpenE87 готовий"
        }
    }
    var color: Color {
        switch self {
        case .ready: return .green
        case .connected: return .blue
        case .connecting, .scanning: return .orange
        default: return .secondary
        }
    }
}

struct WatchView: View {
    @EnvironmentObject var link: WatchLink

    var body: some View {
        NavigationStack {
            List {
                Section {
                    HStack {
                        Circle().fill(link.state.color).frame(width: 12, height: 12)
                        Text(link.state.title)
                        Spacer()
                        if let r = link.rssi, link.state == .connected || link.state == .ready {
                            Text("\(r) dBm").foregroundStyle(.secondary).monospacedDigit()
                        }
                    }
                    if let s = link.status {
                        LabeledContent("Батарея", value: "\(s.battery)%\(s.charging ? " ⚡︎" : "")")
                        LabeledContent("Прошивка", value: "OpenE87 \(s.firmware)")
                        LabeledContent("Час на годиннику", value: s.timeValid ? watchTime(s) : "не встановлено")
                        LabeledContent("Фото", value: "\((0..<Int(s.slots)).filter(s.slotHasPhoto).count) з \(s.slots)")
                    }
                }
                if link.state == .ready {
                    Section {
                        Button("Синхронізувати час") { link.syncTime() }
                        Button("Оновити стан") { link.refreshStatus() }
                    }
                }
                Section("Годинник") {
                    Toggle("На годиннику OpenE87", isOn: $link.opene87Enabled)
                    Text("Увімкніть лише після встановлення прошивки OpenE87. Зі стандартною прошивкою E87 застосунок нічого не записує на годинник.")
                        .font(.footnote).foregroundStyle(.secondary)
                    Toggle("Час автоматично при підключенні", isOn: $link.autoTimeSync)
                    if link.rememberedID != nil {
                        Button("Відключити й забути", role: .destructive) { link.disconnect(forget: true) }
                    }
                }
                Section("Поруч") {
                    if link.found.isEmpty {
                        Text(link.state == .scanning ? "Шукаю E87…" : "Нічого не знайдено").foregroundStyle(.secondary)
                    }
                    ForEach(link.found.sorted { $0.rssi > $1.rssi }) { d in
                        Button {
                            link.connect(d.id)
                        } label: {
                            HStack {
                                VStack(alignment: .leading) {
                                    Text(d.name)
                                    Text(d.manufacturer.isEmpty ? d.id.uuidString : d.manufacturer)
                                        .font(.caption).foregroundStyle(.secondary)
                                }
                                Spacer()
                                Text("\(d.rssi) dBm").monospacedDigit().foregroundStyle(.secondary)
                                if d.id == link.rememberedID { Image(systemName: "checkmark") }
                            }
                        }
                    }
                    Button(link.state == .scanning ? "Зупинити пошук" : "Шукати") {
                        link.state == .scanning ? link.stopScan() : link.scan()
                    }
                }
            }
            .navigationTitle("OpenE87")
        }
    }

    private func watchTime(_ s: WatchStatus) -> String {
        let d = Date(timeIntervalSince1970: TimeInterval(s.utc))
        let drift = Int(d.timeIntervalSinceNow.rounded())
        let f = DateFormatter()
        f.dateStyle = .short
        f.timeStyle = .medium
        return f.string(from: d) + (abs(drift) > 2 ? " (\(drift > 0 ? "+" : "")\(drift) с)" : "")
    }
}

struct SettingsView: View {
    @EnvironmentObject var link: WatchLink
    @State private var s = WatchSettings()
    @State private var saved = false

    var body: some View {
        NavigationStack {
            Form {
                Picker("Циферблат", selection: $s.face) {
                    ForEach(WatchFace.allCases) { Text($0.title).tag($0) }
                }
                Picker("Фото на циферблаті", selection: $s.wallpaper) {
                    Text("Немає").tag(UInt8(0xFF))
                    ForEach(0..<OpenE87Limits.photoSlots, id: \.self) { i in
                        Text("Фото \(i + 1)").tag(UInt8(i))
                            .disabled(!(link.status?.slotHasPhoto(i) ?? false))
                    }
                }
                Picker("Яскравість", selection: $s.brightnessIndex) {
                    ForEach(0..<5, id: \.self) { Text("\(OpenE87Limits.brightnessLevels[$0])%").tag(UInt8($0)) }
                }
                Picker("Екран гасне через", selection: $s.timeoutIndex) {
                    ForEach(0..<4, id: \.self) { Text("\(OpenE87Limits.timeoutSeconds[$0]) с").tag(UInt8($0)) }
                }
                Toggle("12-годинний формат", isOn: $s.hour12)
                Stepper("Слайдшоу: \(s.slideshowSeconds) с", value: $s.slideshowSeconds, in: 2...60)
                Button(saved ? "Збережено ✓" : "Надіслати на годинник") {
                    link.apply(s) { ok in saved = ok }
                }
                .disabled(link.state != .ready)
            }
            .navigationTitle("Налаштування")
            .onAppear { if let st = link.status { s = WatchSettings(from: st) } }
            .onChange(of: s) { _, _ in saved = false }
        }
    }
}

struct DiagnosticsView: View {
    @EnvironmentObject var link: WatchLink

    var body: some View {
        NavigationStack {
            List {
                Section("З'єднання") {
                    LabeledContent("Стан", value: link.state.title)
                    LabeledContent("Пристрій", value: link.connectedName ?? "—")
                    LabeledContent("Ідентифікатор", value: link.rememberedID?.uuidString ?? "—")
                    LabeledContent("RSSI", value: link.rssi.map { "\($0) dBm" } ?? "—")
                }
                Section("GATT") {
                    if link.services.isEmpty { Text("—").foregroundStyle(.secondary) }
                    ForEach(link.services, id: \.self) { Text($0).font(.caption.monospaced()) }
                }
                Section("Журнал") {
                    ForEach(Array(link.log.enumerated().reversed()), id: \.offset) { _, line in
                        Text(line).font(.caption.monospaced())
                    }
                }
            }
            .navigationTitle("Діагностика")
            .toolbar {
                ShareLink(item: (link.log + ["", "GATT:"] + link.services).joined(separator: "\n"))
            }
        }
    }
}
