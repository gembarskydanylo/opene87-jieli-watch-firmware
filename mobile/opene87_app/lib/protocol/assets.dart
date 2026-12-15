import 'dart:typed_data';

import 'package:image/image.dart' as img;

import 'bytes.dart';

/// Watch-side assets. All three share the same 3-slot transfer (F3..F6) and
/// are told apart by the magic in the first 4 bytes. Formats: §4 of
/// MOBILE-CROSSPLATFORM.md. DWPH is firmware v1; DWAN and DWFC need v2 caps.
const int slotSize = 0x32000; // DW_PHOTO_SLOT_SIZE
const int displayD = 360;

const int magicPhoto = 0x48505744; // 'DWPH'
const int magicAnim = 0x4E415744; // 'DWAN'
const int magicFace = 0x43465744; // 'DWFC'

/// First x inside the circle for row y, same search as dw_photo_x0().
int circleX0(int d, int y) {
  final dy = 2 * y + 1 - d;
  final lim = d * d - dy * dy;
  for (var x = 0; x < d ~/ 2; x++) {
    final dx = 2 * x + 1 - d;
    if (dx * dx <= lim) return x;
  }
  return d ~/ 2;
}

int circlePixels(int d) {
  var n = 0;
  for (var y = 0; y < d; y++) {
    n += d - 2 * circleX0(d, y);
  }
  return n;
}

int rgb565(int r, int g, int b) => ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);

/// Centre-crops [src] to a square and scales it to d x d.
img.Image squareFit(img.Image src, int d) {
  final s = src.width < src.height ? src.width : src.height;
  final crop = img.copyCrop(src,
      x: (src.width - s) ~/ 2, y: (src.height - s) ~/ 2, width: s, height: s);
  return img.copyResize(crop,
      width: d, height: d, interpolation: img.Interpolation.average);
}

/// Circle-packed RGB565 LE pixels of a d x d image.
Uint8List packRgb565(img.Image sq) {
  final d = sq.width;
  final out = ByteWriter();
  for (var y = 0; y < d; y++) {
    final x0 = circleX0(d, y);
    for (var x = x0; x < d - x0; x++) {
      final p = sq.getPixel(x, y);
      out.u16(rgb565(p.r.toInt(), p.g.toInt(), p.b.toInt()));
    }
  }
  return out.take();
}

Uint8List _hdr16(int magic, int b4, int b5, int u16v, Uint8List payload) =>
    (ByteWriter()
          ..u32(magic)
          ..u8(b4)
          ..u8(b5)
          ..u16(u16v)
          ..u32(payload.length)
          ..u32(crc32(payload)))
        .take();

class Blob {
  final Uint8List bytes;
  final String kind;
  Blob(this.bytes, this.kind);
  int get length => bytes.length;
  int get crc => crc32(bytes);
}

/// DWPH v1: `magic|ver=1|scale|D|payload_len|payload_crc` + packed RGB565.
/// scale 1 -> D=360 (203 560 B payload), scale 2 -> D=180 (~51 KB).
Blob encodePhoto(img.Image src, {int scale = 1}) {
  if (scale != 1 && scale != 2) throw ArgumentError('scale 1|2');
  final d = displayD ~/ scale;
  final payload = packRgb565(squareFit(src, d));
  final blob = Uint8List.fromList([..._hdr16(magicPhoto, 1, scale, d, payload), ...payload]);
  if (blob.length > slotSize) throw StateError('photo too large');
  return Blob(blob, 'photo');
}

/// Global 256-colour palette by popularity of 4-4-4 buckets, then nearest map.
class Palette {
  final List<int> rgb; // packed 0xRRGGBB, up to 256
  final Uint8List _bucketToIndex = Uint8List(4096);

  Palette._(this.rgb) {
    for (var b = 0; b < 4096; b++) {
      final r = ((b >> 8) & 0xF) * 17, g = ((b >> 4) & 0xF) * 17, bl = (b & 0xF) * 17;
      var best = 0, bestD = 1 << 30;
      for (var i = 0; i < rgb.length; i++) {
        final c = rgb[i];
        final dr = ((c >> 16) & 0xFF) - r, dg = ((c >> 8) & 0xFF) - g, db = (c & 0xFF) - bl;
        final dist = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (dist < bestD) {
          bestD = dist;
          best = i;
        }
      }
      _bucketToIndex[b] = best;
    }
  }

  static int _bucket(int r, int g, int b) => ((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4);

  factory Palette.build(List<img.Image> frames) {
    final hist = List<int>.filled(4096, 0);
    final sumR = List<int>.filled(4096, 0), sumG = List<int>.filled(4096, 0), sumB = List<int>.filled(4096, 0);
    for (final f in frames) {
      for (final p in f) {
        final r = p.r.toInt(), g = p.g.toInt(), b = p.b.toInt();
        final k = _bucket(r, g, b);
        hist[k]++;
        sumR[k] += r;
        sumG[k] += g;
        sumB[k] += b;
      }
    }
    final order = List<int>.generate(4096, (i) => i)..sort((a, b) => hist[b].compareTo(hist[a]));
    final colors = <int>[];
    for (final k in order) {
      if (hist[k] == 0 || colors.length == 256) break;
      final n = hist[k];
      colors.add(((sumR[k] ~/ n) << 16) | ((sumG[k] ~/ n) << 8) | (sumB[k] ~/ n));
    }
    if (colors.isEmpty) colors.add(0);
    return Palette._(colors);
  }

  int index(int r, int g, int b) => _bucketToIndex[_bucket(r, g, b)];
}

/// DWAN v1 (24-byte header):
/// `magic|ver=1|scale|D u16|frames u16|frame_ms u16|loops u8|rsv u8|rsv u16|payload_len u32|payload_crc u32`
/// payload = 256 x RGB565 palette (512 B) + frames of circle-packed u8 indices.
/// D*scale must be 360; scale 2 (D=180) or 3 (D=120).
Blob encodeAnimation(List<img.Image> frames,
    {int scale = 3, int frameMs = 100, int loops = 0}) {
  if (scale != 2 && scale != 3) throw ArgumentError('scale 2|3');
  if (frames.isEmpty) throw ArgumentError('no frames');
  final d = displayD ~/ scale;
  final perFrame = circlePixels(d);
  final maxFrames = (slotSize - 24 - 512) ~/ perFrame;
  // Drop frames evenly so the animation fits one slot.
  var picked = frames;
  var ms = frameMs;
  if (frames.length > maxFrames) {
    picked = [for (var i = 0; i < maxFrames; i++) frames[i * frames.length ~/ maxFrames]];
    ms = (frameMs * frames.length / maxFrames).round();
  }
  final sq = [for (final f in picked) squareFit(f, d)];
  final pal = Palette.build(sq);
  final w = ByteWriter();
  for (var i = 0; i < 256; i++) {
    final c = i < pal.rgb.length ? pal.rgb[i] : 0;
    w.u16(rgb565((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
  }
  for (final f in sq) {
    for (var y = 0; y < d; y++) {
      final x0 = circleX0(d, y);
      for (var x = x0; x < d - x0; x++) {
        final p = f.getPixel(x, y);
        w.u8(pal.index(p.r.toInt(), p.g.toInt(), p.b.toInt()));
      }
    }
  }
  final payload = w.take();
  final hdr = (ByteWriter()
        ..u32(magicAnim)
        ..u8(1)
        ..u8(scale)
        ..u16(d)
        ..u16(sq.length)
        ..u16(ms.clamp(20, 10000))
        ..u8(loops)
        ..u8(0)
        ..u16(0)
        ..u32(payload.length)
        ..u32(crc32(payload)))
      .take();
  return Blob(Uint8List.fromList([...hdr, ...payload]), 'animation');
}

/// Decodes GIF/PNG/JPEG/WebP bytes into frames (GIF/WebP may be animated).
List<img.Image> decodeFrames(Uint8List bytes) {
  final a = img.decodeImage(bytes);
  if (a == null) throw const FormatException('Непідтримуваний формат зображення');
  return a.frames.isEmpty ? [a] : a.frames;
}

enum FaceElement { none, timeDigital, timeAnalog, date, weekday, battery, secondsRing }

class FaceItem {
  final FaceElement type;
  final int x, y; // centre, 0..359
  final int size; // 0 small .. 3 huge
  final bool accent;
  final bool hour12, seconds;
  const FaceItem(this.type, this.x, this.y,
      {this.size = 1, this.accent = false, this.hour12 = false, this.seconds = false});
}

enum FaceBackground { color, photoSlot, embedded }

/// DWFC v1 = declarative description (no code runs on the watch):
/// header `magic|ver=1|bg_mode|items u16|payload_len|payload_crc`, payload
/// `bg RGB565|accent RGB565|text RGB565|bg_slot u8|rsv u8` + 8 B per item
/// `type|x u16|y u16|size|flags(bit0 accent, bit1 12h, bit2 seconds)|rsv`
/// + for bg_mode=embedded a D=180 packed RGB565 image.
Blob encodeWatchface({
  required List<FaceItem> items,
  int bg = 0x000000,
  int accent = 0xFFB000,
  int text = 0xFFFFFF,
  FaceBackground mode = FaceBackground.color,
  int bgSlot = 0xFF,
  img.Image? embedded,
}) {
  if (items.isEmpty || items.length > 16) throw ArgumentError('1..16 items');
  int c(int v) => rgb565((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
  final w = ByteWriter()
    ..u16(c(bg))
    ..u16(c(accent))
    ..u16(c(text))
    ..u8(bgSlot)
    ..u8(0);
  for (final it in items) {
    if (it.x < 0 || it.x >= displayD || it.y < 0 || it.y >= displayD || it.size > 3) {
      throw ArgumentError('item out of range');
    }
    w
      ..u8(it.type.index)
      ..u16(it.x)
      ..u16(it.y)
      ..u8(it.size)
      ..u8((it.accent ? 1 : 0) | (it.hour12 ? 2 : 0) | (it.seconds ? 4 : 0))
      ..u8(0);
  }
  if (mode == FaceBackground.embedded) {
    if (embedded == null) throw ArgumentError('embedded image required');
    w.bytes(packRgb565(squareFit(embedded, 180)));
  }
  final payload = w.take();
  final hdr = _hdr16(magicFace, 1, mode.index, items.length, payload);
  return Blob(Uint8List.fromList([...hdr, ...payload]), 'watchface');
}

/// Built-in face presets offered by the app.
final faceDigitalBig = [
  const FaceItem(FaceElement.timeDigital, 180, 165, size: 3),
  const FaceItem(FaceElement.date, 180, 240, size: 1, accent: true),
  const FaceItem(FaceElement.battery, 180, 60, size: 0),
];
final faceAnalogMinimal = [
  const FaceItem(FaceElement.timeAnalog, 180, 180, size: 3),
  const FaceItem(FaceElement.weekday, 180, 250, size: 0, accent: true),
  const FaceItem(FaceElement.secondsRing, 180, 180, size: 3, accent: true),
];
