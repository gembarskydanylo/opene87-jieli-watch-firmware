import 'dart:typed_data';

import 'bytes.dart';

/// OpenE87 phone protocol. v1 mirrors firmware/core/dw_proto.h (TEST-003-CLAUDE)
/// byte for byte; v2 adds one envelope opcode (0xF7, "EXT") so the v1 opcodes
/// and the stock Qix table stay untouched. See MOBILE-CROSSPLATFORM.md §3.
class Op {
  static const hello = 0xF0;
  static const setTime = 0xF1;
  static const settings = 0xF2;
  static const photoBegin = 0xF3;
  static const photoData = 0xF4;
  static const photoEnd = 0xF5;
  static const photoDel = 0xF6;
  static const ext = 0xF7; // v2: request, reply and event share this opcode
  static const replyBit = 0x08;
  static const stockError = 0xFF; // stock firmware: [cmd, 0] = unknown opcode
  static int replyOf(int op) => op | replyBit;
}

/// Status codes (DWP_OK..DWP_E_STATE) plus v2 additions.
class St {
  static const ok = 0;
  static const args = 1;
  static const slot = 2;
  static const offset = 3;
  static const flash = 4;
  static const crc = 5;
  static const header = 6;
  static const state = 7; // also "busy" from the SDK mailbox
  static const unsupported = 8; // v2: EXT sub-command unknown
  static const locked = 9; // TEST-004.5: photo writes locked on the watch
  static const names = {
    0: 'OK',
    1: 'невірні аргументи',
    2: 'невірний слот',
    3: 'невірне зміщення',
    4: 'помилка Flash',
    5: 'помилка CRC',
    6: 'невірний заголовок',
    7: 'зайнято / невірний стан',
    8: 'не підтримується',
    9: 'запис фото заблоковано на годиннику (карта памʼяті не підтверджена)',
  };
  static String name(int s) => names[s] ?? 'код $s';
}

/// GATT identifiers. Both platforms use exactly the same UUIDs.
class OpenE87Gatt {
  static const service = 'c2e6fd00-e966-1000-8000-bef9c223df6a';
  static const notify = 'c2e6fd01-e966-1000-8000-bef9c223df6a'; // watch -> phone
  static const write = 'c2e6fd02-e966-1000-8000-bef9c223df6a'; // phone -> watch
  static const advShort = '0000fd00-0000-1000-8000-00805f9b34fb'; // 16-bit in adv
  /// Advertised local-name prefix of OpenE87 firmware. Devices without it are
  /// treated as stock firmware and receive NO writes (TEST-003 hard limit).
  static const namePrefix = 'OpenE87';
}

/// Tables from firmware/core/dw_power.c.
const brightnessPct = [10, 30, 50, 75, 100];
const timeoutSec = [10, 15, 30, 60];

enum WatchFace { digital, analog, photo }

enum DstRule { none, eu, us }

class HelloInfo {
  final int protocol, fwMajor, fwMinor, fwPatch;
  final int battery; // 255 = unknown
  final bool charging;
  final int slots, validMask, face, brightnessIdx, timeoutIdx;
  final int tzOffsetMin;
  final DstRule dst;
  final bool timeValid;
  final int utc;
  final int wallpaper; // 0xFF = none
  /// TEST-004.5 trailer (absent from older firmware: all false / 0).
  final bool photoLocked, safeMode, btDeferred;
  final int lastFault;

  HelloInfo({
    required this.protocol,
    required this.fwMajor,
    required this.fwMinor,
    required this.fwPatch,
    required this.battery,
    required this.charging,
    required this.slots,
    required this.validMask,
    required this.face,
    required this.brightnessIdx,
    required this.timeoutIdx,
    required this.tzOffsetMin,
    required this.dst,
    required this.timeValid,
    required this.utc,
    required this.wallpaper,
    this.photoLocked = false,
    this.safeMode = false,
    this.btDeferred = false,
    this.lastFault = 0,
  });

  static HelloInfo parse(List<int> p) {
    if (p.length < 20) throw FormatException('HELLO reply ${p.length} B < 20');
    final r = ByteReader(p);
    final proto = r.u8(), ma = r.u8(), mi = r.u8(), pa = r.u8();
    final bat = r.u8(), chg = r.u8(), slots = r.u8(), mask = r.u8();
    final face = r.u8(), br = r.u8(), to = r.u8();
    final tz = r.i16();
    final dst = r.u8();
    final valid = r.u8();
    final utc = r.u32();
    final wp = r.u8();
    final flags = p.length >= 22 ? p[20] : 0;
    final fault = p.length >= 22 ? p[21] : 0;
    return HelloInfo(
      protocol: proto,
      fwMajor: ma,
      fwMinor: mi,
      fwPatch: pa,
      battery: bat,
      charging: chg != 0,
      slots: slots,
      validMask: mask,
      face: face,
      brightnessIdx: br,
      timeoutIdx: to,
      tzOffsetMin: tz,
      dst: dst < DstRule.values.length ? DstRule.values[dst] : DstRule.none,
      timeValid: valid != 0,
      utc: utc,
      wallpaper: wp,
      photoLocked: flags & 1 != 0,
      safeMode: flags & 2 != 0,
      btDeferred: flags & 4 != 0,
      lastFault: fault,
    );
  }

  String get firmware => '$fwMajor.$fwMinor.$fwPatch';
  bool slotUsed(int s) => (validMask >> s) & 1 == 1;
}

class WatchSettings {
  int brightnessIdx; // 0..4
  int timeoutIdx; // 0..3
  WatchFace face;
  int wallpaper; // slot or 0xFF
  bool hour12;
  int slideshowSec; // 2..60

  WatchSettings({
    this.brightnessIdx = 2,
    this.timeoutIdx = 1,
    this.face = WatchFace.digital,
    this.wallpaper = 0xFF,
    this.hour12 = false,
    this.slideshowSec = 5,
  });

  factory WatchSettings.fromHello(HelloInfo h, {bool hour12 = false, int slideshowSec = 5}) =>
      WatchSettings(
        brightnessIdx: h.brightnessIdx.clamp(0, 4),
        timeoutIdx: h.timeoutIdx.clamp(0, 3),
        face: WatchFace.values[h.face.clamp(0, 2)],
        wallpaper: h.wallpaper,
        hour12: hour12,
        slideshowSec: slideshowSec,
      );

  String? validate() {
    if (brightnessIdx < 0 || brightnessIdx > 4) return 'яскравість 0..4';
    if (timeoutIdx < 0 || timeoutIdx > 3) return 'тайм-аут 0..3';
    if (slideshowSec < 2 || slideshowSec > 60) return 'слайд-шоу 2..60 с';
    return null;
  }
}

/// Request payload builders (v1).
class Req {
  static Uint8List hello() => Uint8List(0);

  static Uint8List setTime(int utc, int tzOffsetMin, DstRule dst) {
    if (tzOffsetMin < -720 || tzOffsetMin > 840) {
      throw ArgumentError('tz offset $tzOffsetMin');
    }
    return (ByteWriter()
          ..u32(utc)
          ..i16(tzOffsetMin)
          ..u8(dst.index))
        .take();
  }

  static Uint8List settings(WatchSettings s) {
    final err = s.validate();
    if (err != null) throw ArgumentError(err);
    return Uint8List.fromList([
      s.brightnessIdx,
      s.timeoutIdx,
      s.face.index,
      s.wallpaper,
      s.hour12 ? 1 : 0,
      s.slideshowSec,
    ]);
  }

  static Uint8List photoBegin(int slot, int blobLen, int blobCrc) =>
      (ByteWriter()
            ..u8(slot)
            ..u32(blobLen)
            ..u32(blobCrc))
          .take();

  static Uint8List photoData(int slot, int offset, List<int> chunk) =>
      (ByteWriter()
            ..u8(slot)
            ..u32(offset)
            ..bytes(chunk))
          .take();

  static Uint8List photoEnd(int slot) => Uint8List.fromList([slot]);
  static Uint8List photoDel(int slot) => Uint8List.fromList([slot]);
}

// ---------------------------------------------------------------------------
// v2: EXT envelope on opcode 0xF7.
//   phone -> watch request : [sub][seq][payload...]
//   watch -> phone reply   : [sub | 0x80][seq][status][payload...]
//   watch -> phone event   : [0x40..0x7F][0][payload...]
// Watch -> phone payloads stay <= 32 bytes (qix_send_frame buffer).

class Ext {
  static const caps = 0x01;
  static const notifyPost = 0x02;
  static const notifyRemove = 0x03;
  static const musicState = 0x04;
  static const findWatch = 0x05;
  static const assetInfo = 0x06;
  static const setActive = 0x07;
  static const sleepSchedule = 0x08;
  static const replyFlag = 0x80;

  // events
  static const evMusicCmd = 0x41;
  static const evBattery = 0x42;
  static const evFindPhone = 0x43;
  static const evNotifyAction = 0x44;
  static const evStateChanged = 0x45;

  static bool isReply(int sub) => sub & replyFlag != 0;
  static bool isEvent(int sub) => sub >= 0x40 && sub < 0x80;

  static Uint8List request(int sub, int seq, [List<int> payload = const []]) =>
      Uint8List.fromList([sub, seq & 0xFF, ...payload]);
}

class Caps {
  static const photo = 1 << 0;
  static const animation = 1 << 1;
  static const watchface = 1 << 2;
  static const notifications = 1 << 3;
  static const music = 1 << 4;
  static const findWatch = 1 << 5;
  static const sleepSchedule = 1 << 6;
  static const ancsClient = 1 << 7; // watch subscribes to iPhone ANCS itself
  static const amsClient = 1 << 8; // watch subscribes to iPhone AMS itself

  final int bits;
  final int maxChunk;
  final int slots;
  const Caps(this.bits, this.maxChunk, this.slots);

  /// Protocol v1 firmware: photos only.
  static const v1 = Caps(photo, 480, 3);

  static Caps parse(List<int> p) {
    final r = ByteReader(p);
    return Caps(r.u32(), r.u16(), r.u8());
  }

  bool has(int bit) => bits & bit != 0;
}

enum NotifyCategory { other, call, missedCall, message, email, social, calendar, navigation }

class ExtPayload {
  static const titleMax = 48, bodyMax = 160, musicTextMax = 48;

  static Uint8List notifyPost({
    required int id,
    required NotifyCategory category,
    required String app,
    required String title,
    required String body,
    bool silent = false,
  }) {
    final a = utf8Truncated(app, 24), t = utf8Truncated(title, titleMax);
    final b = utf8Truncated(body, bodyMax);
    return (ByteWriter()
          ..u32(id)
          ..u8(category.index)
          ..u8(silent ? 1 : 0)
          ..u8(a.length)
          ..bytes(a)
          ..u8(t.length)
          ..bytes(t)
          ..u8(b.length)
          ..bytes(b))
        .take();
  }

  static Uint8List notifyRemove(int id) => (ByteWriter()..u32(id)).take();

  static Uint8List musicState({
    required int state, // 0 none, 1 playing, 2 paused
    required int volumePct,
    required int positionSec,
    required int durationSec,
    required String title,
    required String artist,
  }) {
    final t = utf8Truncated(title, musicTextMax), a = utf8Truncated(artist, musicTextMax);
    return (ByteWriter()
          ..u8(state)
          ..u8(volumePct.clamp(0, 100))
          ..u16(positionSec.clamp(0, 0xFFFF))
          ..u16(durationSec.clamp(0, 0xFFFF))
          ..u8(t.length)
          ..bytes(t)
          ..u8(a.length)
          ..bytes(a))
        .take();
  }

  static Uint8List sleepSchedule({
    required bool enabled,
    required int startMin,
    required int endMin,
    required int nightBrightnessIdx,
    bool screenOff = false,
    bool muteNotifications = true,
  }) {
    if (startMin < 0 || startMin >= 1440 || endMin < 0 || endMin >= 1440) {
      throw ArgumentError('minutes 0..1439');
    }
    return (ByteWriter()
          ..u8(enabled ? 1 : 0)
          ..u16(startMin)
          ..u16(endMin)
          ..u8(nightBrightnessIdx.clamp(0, 4))
          ..u8((screenOff ? 1 : 0) | (muteNotifications ? 2 : 0)))
        .take();
  }
}

enum MusicCmd { none, playPause, next, previous, volumeUp, volumeDown }
