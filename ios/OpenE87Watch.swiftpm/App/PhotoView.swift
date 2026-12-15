import PhotosUI
import SwiftUI

struct PhotoView: View {
    @EnvironmentObject var link: WatchLink
    @State private var item: PhotosPickerItem?
    @State private var image: CGImage?
    @State private var crop = CropState()
    @State private var dragStart: CGPoint?
    @State private var zoomStart: Double?
    @State private var slot: UInt8 = 0
    @State private var small = false
    @State private var setAsFace = true
    @State private var preview: CGImage?
    @State private var message = ""

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    PhotosPicker(selection: $item, matching: .images) {
                        Label(image == nil ? "Вибрати фото" : "Інше фото", systemImage: "photo.on.rectangle")
                    }
                    if let image {
                        cropper(image).frame(maxWidth: .infinity).listRowInsets(EdgeInsets())
                        Text("Пересувайте та збільшуйте фото пальцями. Годинник покаже лише коло.")
                            .font(.footnote).foregroundStyle(.secondary)
                    }
                }
                if image != nil {
                    Section("Куди") {
                        Picker("Слот", selection: $slot) {
                            ForEach(0..<OpenE87Limits.photoSlots, id: \.self) { i in
                                Text(slotTitle(i)).tag(UInt8(i))
                            }
                        }
                        Toggle("Зробити циферблатом", isOn: $setAsFace)
                        Toggle("Швидко (180 px, ~51 КБ)", isOn: $small)
                    }
                    Section {
                        if let u = link.upload, !u.isFinished {
                            ProgressView(value: u.progress) {
                                Text("Передаю… \(Int(u.progress * 100))%")
                            }
                            Button("Скасувати", role: .destructive) { link.cancelUpload() }
                        } else {
                            Button("Надіслати на годинник") { send() }
                                .disabled(link.state != .ready)
                        }
                        if !message.isEmpty { Text(message).foregroundStyle(.secondary) }
                        if let preview {
                            HStack {
                                Text("Так виглядатиме на годиннику")
                                Spacer()
                                Image(decorative: preview, scale: 1).resizable()
                                    .frame(width: 90, height: 90).clipShape(Circle())
                            }
                        }
                    }
                }
                if let s = link.status, s.validMask != 0 {
                    Section("На годиннику") {
                        ForEach(0..<Int(s.slots), id: \.self) { i in
                            if s.slotHasPhoto(i) {
                                HStack {
                                    Text("Фото \(i + 1)\(s.wallpaper == i ? " (циферблат)" : "")")
                                    Spacer()
                                    Button("Видалити", role: .destructive) { link.deletePhoto(slot: UInt8(i)) }
                                }
                            }
                        }
                    }
                }
            }
            .navigationTitle("Фото")
            .onChange(of: item) { _, newItem in load(newItem) }
        }
    }

    private func slotTitle(_ i: Int) -> String {
        "Фото \(i + 1)" + ((link.status?.slotHasPhoto(i) ?? false) ? " — замінити" : "")
    }

    private func cropper(_ img: CGImage) -> some View {
        GeometryReader { geo in
            let d = min(geo.size.width, geo.size.height) - 32
            let size = CGSize(width: img.width, height: img.height)
            let s = crop.zoom * d / min(size.width, size.height)
            ZStack {
                Color.black
                Image(decorative: img, scale: 1)
                    .resizable()
                    .frame(width: size.width * s, height: size.height * s)
                    .offset(x: crop.offset.x * d, y: crop.offset.y * d)
                Rectangle().fill(.black.opacity(0.6))
                    .mask(Rectangle().overlay(Circle().frame(width: d, height: d).blendMode(.destinationOut)))
                Circle().stroke(.white, lineWidth: 2).frame(width: d, height: d)
            }
            .clipped()
            .contentShape(Rectangle())
            .gesture(DragGesture().onChanged { v in
                let start = dragStart ?? crop.offset
                dragStart = start
                crop.offset = CGPoint(x: start.x + v.translation.width / d, y: start.y + v.translation.height / d)
                crop.clamp(imageSize: size)
            }.onEnded { _ in dragStart = nil; preview = nil })
            .simultaneousGesture(MagnificationGesture().onChanged { m in
                let start = zoomStart ?? crop.zoom
                zoomStart = start
                crop.zoom = start * m
                crop.clamp(imageSize: size)
            }.onEnded { _ in zoomStart = nil; preview = nil })
        }
        .aspectRatio(1, contentMode: .fit)
    }

    private func load(_ newItem: PhotosPickerItem?) {
        guard let newItem else { return }
        Task {
            guard let data = try? await newItem.loadTransferable(type: Data.self),
                  let img = ImagePrep.load(data) else {
                message = "Не вдалося відкрити фото"
                return
            }
            image = img
            crop = CropState()
            preview = nil
            message = ""
            if let s = link.status, let free = (0..<Int(s.slots)).first(where: { !s.slotHasPhoto($0) }) {
                slot = UInt8(free)
            }
        }
    }

    private func send() {
        guard let image, let blob = ImagePrep.blob(image, crop: crop, small: small) else { return }
        preview = ImagePrep.preview(blob)
        message = "\(blob.count / 1024) КБ"
        let target = slot
        link.sendPhoto(blob, slot: target) { r in
            switch r {
            case .success:
                message = "Готово: фото \(target + 1)"
                if setAsFace, let st = link.status {
                    var s = WatchSettings(from: st)
                    s.face = .photo
                    s.wallpaper = target
                    link.apply(s)
                }
            case .failure(let e):
                message = "Помилка: \(e)"
            }
        }
    }
}
