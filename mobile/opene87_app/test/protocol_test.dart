import 'package:opene87_watch/protocol/bytes.dart';
import 'package:opene87_watch/protocol/dw_protocol.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  test('opcodes match firmware/core/dw_proto.h', () {
    expect([Op.hello, Op.setTime, Op.settings, Op.photoBegin, Op.photoData, Op.photoEnd, Op.photoDel],
        [0xF0, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6]);
    expect(Op.replyOf(Op.photoDel), 0xFE);
  });

  test('SET_TIME is utc LE32, tz LE16 signed, dst', () {
    expect(Req.setTime(0x6A2BD8A0, -300, DstRule.us), [0xA0, 0xD8, 0x2B, 0x6A, 0xD4, 0xFE, 2]);
    expect(() => Req.setTime(0, 900, DstRule.none), throwsArgumentError);
  });

  test('SETTINGS validates like dw_proto.c', () {
    expect(Req.settings(WatchSettings(brightnessIdx: 4, timeoutIdx: 3, face: WatchFace.photo, wallpaper: 1, hour12: true, slideshowSec: 60)),
        [4, 3, 2, 1, 1, 60]);
    expect(() => Req.settings(WatchSettings(slideshowSec: 1)), throwsArgumentError);
    expect(() => Req.settings(WatchSettings(brightnessIdx: 5)), throwsArgumentError);
  });

  test('HELLO parse of a frame produced by the real firmware code', () {
    // Captured from interop/fw_bridge (dw_proto.c hello()).
    final hex = '01000300500003000002013c000101a0d82b6aff';
    final p = [for (var i = 0; i < hex.length; i += 2) int.parse(hex.substring(i, i + 2), radix: 16)];
    final h = HelloInfo.parse(p);
    expect(h.protocol, 1);
    expect(h.firmware, '0.3.0');
    expect(h.battery, 80);
    expect(h.slots, 3);
    expect(h.timeoutIdx, 1);
    expect(h.brightnessIdx, 2);
    expect(h.tzOffsetMin, 60);
    expect(h.dst, DstRule.eu);
    expect(h.timeValid, isTrue);
    expect(h.utc, 1781258400); // host sim RTC 2026-06-12 10:00 UTC
    expect(h.wallpaper, 0xFF);
  });

  test('PHOTO_BEGIN / DATA layout', () {
    expect(Req.photoBegin(2, 203544, 0xDEADBEEF), [2, 0x18, 0x1B, 0x03, 0x00, 0xEF, 0xBE, 0xAD, 0xDE]);
    expect(Req.photoData(1, 480, [7, 8]), [1, 0xE0, 0x01, 0, 0, 7, 8]);
  });

  test('CRC-32 check value', () {
    expect(crc32('123456789'.codeUnits), 0xCBF43926);
  });

  test('UTF-8 truncation never splits a character', () {
    final t = utf8Truncated('Привіт', 5);
    expect(t.length, 4);
    expect(String.fromCharCodes(t).isNotEmpty, isTrue);
  });

  test('EXT notification payload fits limits', () {
    final p = ExtPayload.notifyPost(
        id: 0x01020304, category: NotifyCategory.message, app: 'Signal', title: 'А' * 100, body: 'б' * 400);
    final r = ByteReader(p);
    expect(r.u32(), 0x01020304);
    expect(r.u8(), NotifyCategory.message.index);
    r.u8();
    r.bytes(r.u8());
    expect(r.u8(), lessThanOrEqualTo(ExtPayload.titleMax));
    r.pos += ExtPayload.titleMax;
    expect(r.u8(), lessThanOrEqualTo(ExtPayload.bodyMax));
    expect(p.length, lessThanOrEqualTo(480));
  });

  test('sleep schedule payload', () {
    expect(ExtPayload.sleepSchedule(enabled: true, startMin: 1380, endMin: 420, nightBrightnessIdx: 0),
        [1, 0x64, 0x05, 0xA4, 0x01, 0, 2]);
  });
}
