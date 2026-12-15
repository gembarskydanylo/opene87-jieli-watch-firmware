import 'package:opene87_watch/protocol/assets.dart';
import 'package:opene87_watch/protocol/bytes.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;

img.Image gradient(int w, int h, [int shift = 0]) {
  final im = img.Image(width: w, height: h);
  for (final p in im) {
    p
      ..r = (p.x + shift) % 256
      ..g = (p.y * 2) % 256
      ..b = 128;
  }
  return im;
}

void main() {
  test('circle packing matches the firmware sizes', () {
    // dw_photo_payload_len(360) in the C code = 203 560 (the dw_photo.h comment says 203 528).
    expect(circlePixels(360) * 2, 203560);
    expect(circlePixels(180) * 2, 50896);
    expect(circleX0(360, 0), greaterThan(150));
    expect(circleX0(360, 180), 0);
  });

  test('photo blob: header, sizes, CRC', () {
    final b = encodePhoto(gradient(640, 480));
    final r = ByteReader(b.bytes);
    expect(r.u32(), magicPhoto);
    expect(r.u8(), 1);
    expect(r.u8(), 1);
    expect(r.u16(), 360);
    final len = r.u32();
    expect(len, 203560);
    expect(r.u32(), crc32(b.bytes.sublist(16)));
    expect(b.length, 16 + 203560);
    expect(b.length, lessThanOrEqualTo(slotSize));
  });

  test('half-resolution photo', () {
    final b = encodePhoto(gradient(100, 300), scale: 2);
    expect(b.length, 16 + circlePixels(180) * 2);
  });

  test('RGB565 conversion', () {
    expect(rgb565(255, 255, 255), 0xFFFF);
    expect(rgb565(255, 0, 0), 0xF800);
    expect(rgb565(0, 255, 0), 0x07E0);
  });

  test('animation always fits one slot, drops frames evenly', () {
    final frames = [for (var i = 0; i < 40; i++) gradient(64, 64, i * 6)];
    final b = encodeAnimation(frames, frameMs: 50);
    final r = ByteReader(b.bytes);
    expect(r.u32(), magicAnim);
    r.u8();
    expect(r.u8(), 3);
    expect(r.u16(), 120);
    final n = r.u16();
    expect(n, (slotSize - 24 - 512) ~/ circlePixels(120));
    expect(r.u16(), greaterThan(50)); // slowed down to keep duration
    expect(b.length, lessThanOrEqualTo(slotSize));
    expect(b.length, 24 + 512 + n * circlePixels(120));
  });

  test('watchface descriptor', () {
    final b = encodeWatchface(items: faceDigitalBig);
    final r = ByteReader(b.bytes);
    expect(r.u32(), magicFace);
    r.u8();
    expect(r.u8(), FaceBackground.color.index);
    expect(r.u16(), faceDigitalBig.length);
    expect(r.u32(), 8 + 8 * faceDigitalBig.length);
    expect(() => encodeWatchface(items: const [FaceItem(FaceElement.date, 400, 0)]), throwsArgumentError);
    final e = encodeWatchface(items: faceAnalogMinimal, mode: FaceBackground.embedded, embedded: gradient(50, 50));
    expect(e.length, 16 + 8 + 8 * 3 + circlePixels(180) * 2);
  });
}
