import 'dart:typed_data';

/// Little-endian byte builder/reader used by every OpenE87 message.
class ByteWriter {
  final BytesBuilder _b = BytesBuilder(copy: false);
  void u8(int v) => _b.addByte(v & 0xFF);
  void u16(int v) {
    u8(v);
    u8(v >> 8);
  }

  void i16(int v) => u16(v & 0xFFFF);
  void u32(int v) {
    u16(v & 0xFFFF);
    u16((v >> 16) & 0xFFFF);
  }

  void bytes(List<int> v) => _b.add(v);
  int get length => _b.length;
  Uint8List take() => _b.takeBytes();
}

class ByteReader {
  final Uint8List data;
  int pos = 0;
  ByteReader(List<int> d) : data = Uint8List.fromList(d);
  int get remaining => data.length - pos;
  int u8() => data[pos++];
  int u16() => u8() | (u8() << 8);
  int i16() {
    final v = u16();
    return v >= 0x8000 ? v - 0x10000 : v;
  }

  int u32() => u16() | (u16() << 16);
  Uint8List bytes(int n) {
    final r = Uint8List.sublistView(data, pos, pos + n);
    pos += n;
    return r;
  }
}

/// CRC-32/IEEE (zlib), identical to dw_crc32() in firmware/core/dw_photo.c.
final Uint32List _crcTable = () {
  final t = Uint32List(256);
  for (var n = 0; n < 256; n++) {
    var c = n;
    for (var k = 0; k < 8; k++) {
      c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
    }
    t[n] = c;
  }
  return t;
}();

int crc32(List<int> data, [int crc = 0]) {
  var c = (~crc) & 0xFFFFFFFF;
  for (final b in data) {
    c = _crcTable[(c ^ b) & 0xFF] ^ (c >> 8);
  }
  return (~c) & 0xFFFFFFFF;
}

/// UTF-8 text truncated to at most [maxBytes] without splitting a code point.
Uint8List utf8Truncated(String s, int maxBytes) {
  final out = BytesBuilder();
  for (final rune in s.runes) {
    final enc = _utf8Rune(rune);
    if (out.length + enc.length > maxBytes) break;
    out.add(enc);
  }
  return out.takeBytes();
}

List<int> _utf8Rune(int r) {
  if (r < 0x80) return [r];
  if (r < 0x800) return [0xC0 | (r >> 6), 0x80 | (r & 0x3F)];
  if (r < 0x10000) {
    return [0xE0 | (r >> 12), 0x80 | ((r >> 6) & 0x3F), 0x80 | (r & 0x3F)];
  }
  return [
    0xF0 | (r >> 18),
    0x80 | ((r >> 12) & 0x3F),
    0x80 | ((r >> 6) & 0x3F),
    0x80 | (r & 0x3F)
  ];
}
