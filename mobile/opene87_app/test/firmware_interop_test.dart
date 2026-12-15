// Runs the Dart client against the REAL firmware protocol code
// (TEST-003-CLAUDE/firmware/core/dw_proto.c on the host flash simulator),
// through the same Qix byte stream as BLE. Build first: ../interop/build.sh
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:opene87_watch/ble/link.dart';
import 'package:opene87_watch/protocol/assets.dart';
import 'package:opene87_watch/protocol/dw_protocol.dart';
import 'package:opene87_watch/protocol/tz.dart';
import 'package:opene87_watch/session/watch_client.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;

class ProcessLink implements WatchLink {
  final Process p;
  @override
  final int maxWrite;
  final _rx = StreamController<Uint8List>.broadcast();
  final _acks = StreamController<void>.broadcast();
  ProcessLink(this.p, this.maxWrite) {
    p.stdout.transform(utf8.decoder).transform(const LineSplitter()).listen((l) {
      if (l.startsWith('N ')) {
        final h = l.substring(2);
        _rx.add(Uint8List.fromList(
            [for (var i = 0; i < h.length; i += 2) int.parse(h.substring(i, i + 2), radix: 16)]));
      } else if (l == '.') {
        _acks.add(null);
      }
    });
  }
  @override
  Stream<Uint8List> get notifications => _rx.stream;
  @override
  Future<void> write(Uint8List f) async {
    final ack = _acks.stream.first;
    p.stdin.writeln('W ${f.map((b) => b.toRadixString(16).padLeft(2, '0')).join()}');
    await ack;
  }

  @override
  Future<void> close() async {
    p.stdin.writeln('Q');
    await p.stdin.close();
  }
}

void main() {
  final bin = File('../build/fw_bridge');
  final skip = bin.existsSync() ? false : 'run ../interop/build.sh first';

  Future<(Process, ProcessLink, WatchClient)> start(int mw) async {
    final p = await Process.start(bin.path, []);
    final link = ProcessLink(p, mw);
    return (p, link, WatchClient(link, timeout: const Duration(seconds: 10)));
  }

  Future<String> finish(Process p, ProcessLink l) async {
    final err = p.stderr.transform(utf8.decoder).join();
    await l.close();
    expect(await p.exitCode, 0, reason: 'firmware sim exit (3 = write without erase)');
    return err;
  }

  test('handshake, time, settings, photo upload, wallpaper, delete — against dw_proto.c', () async {
    final (p, link, c) = await start(244);
    final h = await c.handshake();
    expect(h.protocol, DWP_VERSION_EXPECTED);
    expect(c.caps.bits, Caps.photo); // v1 firmware: EXT never needed

    final now = DateTime.utc(2026, 12, 12, 22, 40);
    await c.syncTime(now: now, offsetAt: (t) => watchOffsetMin(t, 120, DstRule.eu));
    var r = await c.refresh();
    expect(r.utc, closeTo(now.millisecondsSinceEpoch ~/ 1000, 2));
    expect([r.tzOffsetMin, r.dst], [120, DstRule.eu]);

    await c.applySettings(WatchSettings(brightnessIdx: 4, timeoutIdx: 2, face: WatchFace.analog));
    r = await c.refresh();
    expect([r.brightnessIdx, r.timeoutIdx, r.face], [4, 2, 1]);

    final im = img.Image(width: 300, height: 200);
    for (final px in im) {
      px
        ..r = px.x % 256
        ..g = px.y
        ..b = 90;
    }
    final blob = encodePhoto(im);
    final sw = Stopwatch()..start();
    await c.upload(0, blob);
    r = await c.refresh();
    expect(r.slotUsed(0), isTrue, reason: 'firmware accepted header + both CRCs');
    // ignore: avoid_print
    print('photo ${blob.length} B through dw_proto.c in ${sw.elapsedMilliseconds} ms');

    await c.applySettings(WatchSettings(face: WatchFace.photo, wallpaper: 0));
    expect((await c.refresh()).wallpaper, 0);

    await c.deleteSlot(0);
    r = await c.refresh();
    expect(r.slotUsed(0), isFalse);
    expect(r.wallpaper, 0xFF);
    // ignore: avoid_print
    print(await finish(p, link));
  }, skip: skip, timeout: const Timeout(Duration(minutes: 3)));

  test('half-size photo with 20-byte writes (minimum MTU)', () async {
    final (p, link, c) = await start(20);
    await c.handshake();
    final blob = encodePhoto(img.Image(width: 50, height: 50)..clear(img.ColorRgb8(255, 0, 0)), scale: 2);
    await c.upload(2, blob);
    expect((await c.refresh()).slotUsed(2), isTrue);
    await finish(p, link);
  }, skip: skip, timeout: const Timeout(Duration(minutes: 3)));

  test('firmware rejects a blob whose CRC does not match', () async {
    final (p, link, c) = await start(244);
    await c.handshake();
    final good = encodePhoto(img.Image(width: 10, height: 10), scale: 2);
    final bytes = Uint8List.fromList(good.bytes)..[500] ^= 0x5A;
    await expectLater(c.upload(1, _Fixed(bytes, good.crc)),
        throwsA(isA<WatchError>().having((e) => e.status, 'status', St.crc)));
    expect((await c.refresh()).slotUsed(1), isFalse);
    await finish(p, link);
  }, skip: skip, timeout: const Timeout(Duration(minutes: 3)));

  test('v1 firmware answers EXT (0xF7) with the stock 0xFF error', () async {
    final (p, link, c) = await start(244);
    await expectLater(c.ext(Ext.caps), throwsA(isA<WatchError>().having((e) => e.status, 's', St.unsupported)));
    await finish(p, link);
  }, skip: skip);

  test('invalid arguments are refused by the firmware', () async {
    final (p, link, c) = await start(244);
    final st = await c.request(Op.settings, Uint8List.fromList([9, 0, 0, 0xFF, 0, 5]));
    expect(st, [St.args]);
    final t = await c.request(Op.setTime, Req.setTime(1000, 0, DstRule.none));
    expect(t, [St.args], reason: 'time before 2024 is "not set"');
    await finish(p, link);
  }, skip: skip);
}

const DWP_VERSION_EXPECTED = 1; // ignore: constant_identifier_names

class _Fixed extends Blob {
  final int c;
  _Fixed(Uint8List b, this.c) : super(b, 'photo');
  @override
  int get crc => c;
}
