import 'dart:typed_data';

import 'package:opene87_watch/protocol/assets.dart';
import 'package:opene87_watch/protocol/dw_protocol.dart';
import 'package:opene87_watch/protocol/tz.dart';
import 'package:opene87_watch/session/fake_watch.dart';
import 'package:opene87_watch/session/watch_client.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;

img.Image solid(int r, int g, int b) => img.Image(width: 40, height: 40)..clear(img.ColorRgb8(r, g, b));

void main() {
  test('v1 firmware: handshake gives photo-only caps, EXT not sent', () async {
    final w = FakeWatch(protocol: 1, capsBits: Caps.photo);
    final c = WatchClient(w);
    final h = await c.handshake();
    expect(h.protocol, 1);
    expect(c.caps.has(Caps.animation), isFalse);
    expect(w.received.where((f) => f.cmd == Op.ext), isEmpty);
    await expectLater(c.findWatch(true), throwsA(isA<WatchError>()));
  });

  test('v2 firmware: caps read through EXT', () async {
    final c = WatchClient(FakeWatch());
    await c.handshake();
    expect(c.caps.has(Caps.notifications), isTrue);
    expect(c.caps.maxChunk, 480);
  });

  test('time sync sends phone time and a zone the firmware can represent', () async {
    final w = FakeWatch();
    final c = WatchClient(w);
    await c.handshake();
    final now = DateTime.utc(2026, 12, 12, 22, 33);
    final tz = await c.syncTime(now: now, offsetAt: (t) => watchOffsetMin(t, 120, DstRule.eu));
    expect(tz.rule, DstRule.eu);
    expect(w.utc, now.millisecondsSinceEpoch ~/ 1000);
    expect(w.tzOffset, 120);
    expect(w.dst, DstRule.eu.index);
  });

  test('settings: brightness, sleep timeout, face', () async {
    final w = FakeWatch();
    final c = WatchClient(w);
    await c.handshake();
    await c.applySettings(WatchSettings(brightnessIdx: 4, timeoutIdx: 3, face: WatchFace.analog, hour12: true));
    expect([w.brightness, w.timeout, w.face, w.hour12], [4, 3, 1, 1]);
    // wallpaper on an empty slot is refused by the watch
    await expectLater(c.applySettings(WatchSettings(wallpaper: 1)), throwsA(isA<WatchError>()));
  });

  for (final mw in [20, 182, 244]) {
    test('full 360 px photo upload with $mw-byte writes', () async {
      final w = FakeWatch(maxWrite: mw);
      final c = WatchClient(w);
      await c.handshake();
      final blob = encodePhoto(solid(200, 10, 10));
      var last = 0;
      await c.upload(1, blob, onProgress: (s, t) => last = s);
      expect(last, blob.length);
      expect(w.slots[1], blob.bytes);
      final h = await c.refresh();
      expect(h.slotUsed(1), isTrue);
    });
  }

  test('busy replies are retried, offset mismatch is resynchronised', () async {
    final w = FakeWatch();
    final c = WatchClient(w, busyDelay: Duration.zero);
    await c.handshake();
    w.busyReplies = 3;
    w.skewNextOffset = 1;
    final blob = encodePhoto(solid(0, 0, 255), scale: 2);
    await c.upload(0, blob);
    expect(w.slots[0], blob.bytes);
  });

  test('corrupted data is rejected with CRC error and the slot stays empty', () async {
    final w = FakeWatch();
    final c = WatchClient(w);
    await c.handshake();
    final good = encodePhoto(solid(1, 2, 3), scale: 2);
    final bad = Blob(Uint8List.fromList(good.bytes), 'photo');
    final crc = good.crc;
    final tampered = _BlobWithCrc(bad.bytes..[100] ^= 0xFF, crc);
    await expectLater(c.upload(2, tampered), throwsA(isA<WatchError>().having((e) => e.status, 'status', St.crc)));
    expect(w.slots[2], isNull);
  });

  test('animations and watchfaces need v2 caps', () async {
    final v1 = WatchClient(FakeWatch(protocol: 1, capsBits: Caps.photo));
    await v1.handshake();
    final anim = encodeAnimation([solid(1, 1, 1), solid(200, 200, 200)]);
    await expectLater(v1.upload(0, anim), throwsA(isA<WatchError>()));

    final w = FakeWatch();
    final v2 = WatchClient(w);
    await v2.handshake();
    await v2.upload(0, anim);
    await v2.upload(1, encodeWatchface(items: faceDigitalBig));
    await v2.setActive(2, 1);
    expect(w.active[2], 1);
  });

  test('timeout when the watch stops answering', () async {
    final w = FakeWatch();
    final c = WatchClient(w, timeout: const Duration(milliseconds: 50));
    await c.handshake();
    w.dropReplies = true;
    await expectLater(c.refresh(), throwsA(isA<WatchError>()));
  });

  test('stock firmware answer 0xFF is reported as unsupported', () async {
    final w = FakeWatch(protocol: 1, capsBits: Caps.photo);
    final c = WatchClient(w);
    await expectLater(c.ext(Ext.caps), throwsA(isA<WatchError>().having((e) => e.status, 's', St.unsupported)));
  });

  test('watch events (music button) reach listeners', () async {
    final w = FakeWatch();
    final c = WatchClient(w);
    await c.handshake();
    final ev = c.events.first;
    w.emitEvent(Ext.evMusicCmd, [MusicCmd.next.index]);
    final e = await ev;
    expect(e.sub, Ext.evMusicCmd);
    expect(e.payload, [MusicCmd.next.index]);
  });

  test('notifications and music state are forwarded with v2', () async {
    final w = FakeWatch();
    final c = WatchClient(w);
    await c.handshake();
    await c.postNotification(ExtPayload.notifyPost(
        id: 7, category: NotifyCategory.message, app: 'Signal', title: 'Оля', body: 'Привіт!'));
    await c.musicState(ExtPayload.musicState(
        state: 1, volumePct: 40, positionSec: 10, durationSec: 200, title: 'Пісня', artist: 'Гурт'));
    await c.sleepSchedule(ExtPayload.sleepSchedule(enabled: true, startMin: 1380, endMin: 420, nightBrightnessIdx: 0));
    expect(w.notificationsShown, hasLength(1));
    expect(w.lastMusic![0], 1);
    expect(w.lastSleep, hasLength(7));
  });
}

class _BlobWithCrc extends Blob {
  final int fixedCrc;
  _BlobWithCrc(Uint8List b, this.fixedCrc) : super(b, 'photo');
  @override
  int get crc => fixedCrc;
}
