import 'dart:typed_data';

import 'package:opene87_watch/protocol/qix_frame.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('encodes the community bootstrap frame byte for byte', () {
    // qix_ble/battery.py: "9E B5 0B 29 01 00 80"
    expect(QixFrame(0x29, [0x80], 0x0B).encode(), [0x9E, 0xB5, 0x0B, 0x29, 0x01, 0x00, 0x80]);
  });

  test('round-trips lengths 0, 1, 255, 256, 491', () {
    for (final n in [0, 1, 255, 256, 491]) {
      final p = List<int>.generate(n, (i) => (i * 7) & 0xFF);
      final frames = QixStreamParser().feed(QixFrame(0xF4, p).encode());
      expect(frames.single.cmd, 0xF4);
      expect(frames.single.payload, p);
    }
  });

  test('reassembles fragments and skips garbage and bad checksums', () {
    final a = QixFrame(0xF8, List.filled(20, 1)).encode();
    final bad = QixFrame(0xF9, [1, 2, 3]).encode()..[1] ^= 0xFF;
    final b = QixFrame(0xFA, [0]).encode();
    final stream = Uint8List.fromList([0x00, 0x13, ...a, ...bad, 0x55, ...b]);
    final parser = QixStreamParser();
    final got = <QixFrame>[];
    for (final frag in fragment(stream, 7)) {
      got.addAll(parser.feed(frag));
    }
    expect(got.map((f) => f.cmd), [0xF8, 0xFA]);
  });

  test('fragment respects the ATT write size', () {
    final f = QixFrame(0xF4, List.filled(485, 9)).encode();
    final parts = fragment(f, 244);
    expect(parts.map((p) => p.length), [244, 244, 3]);
    expect(parts.expand((p) => p).toList(), f);
  });
}
