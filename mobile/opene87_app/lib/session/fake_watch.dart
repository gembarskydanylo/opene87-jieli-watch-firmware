import 'dart:async';
import 'dart:typed_data';

import '../ble/link.dart';
import '../protocol/assets.dart';
import '../protocol/bytes.dart';
import '../protocol/dw_protocol.dart';
import '../protocol/qix_frame.dart';

/// In-memory watch that speaks the OpenE87 protocol like dw_proto.c (v1) and the
/// v2 EXT extension. Used by the demo mode and by the tests. It never touches
/// a radio.
class FakeWatch implements WatchLink {
  final int protocol;
  final int capsBits;
  @override
  final int maxWrite;
  final _rx = StreamController<Uint8List>.broadcast();
  final QixStreamParser _parser = QixStreamParser();

  int battery = 81;
  bool charging = false;
  int brightness = 2, timeout = 1, face = 0, wallpaper = 0xFF, hour12 = 0, slideshow = 5;
  int tzOffset = 0, dst = 0, utc = 0;
  bool timeValid = false;
  final List<Uint8List?> slots = [null, null, null];

  // upload state
  int upSlot = -1, upLen = 0, upCrc = 0, upNext = 0;
  BytesBuilder _upBuf = BytesBuilder();

  // fault injection for tests
  int busyReplies = 0; // next N requests answer "busy"
  int skewNextOffset = 0; // makes the next DATA reply E_OFFSET once
  bool dropReplies = false;
  bool closed = false;
  final List<QixFrame> received = [];
  final List<List<int>> notificationsShown = [];
  List<int>? lastMusic, lastSleep;
  final Map<int, int> active = {};

  FakeWatch({this.protocol = 2, this.capsBits = 0x7F, this.maxWrite = 182});

  static const v1Caps = Caps.photo;

  @override
  Stream<Uint8List> get notifications => _rx.stream;

  @override
  Future<void> write(Uint8List fragment) async {
    if (closed) throw StateError('link closed');
    for (final f in _parser.feed(fragment)) {
      received.add(f);
      _handle(f);
    }
  }

  void _send(int cmd, List<int> payload) {
    if (dropReplies) return;
    if (payload.length > 32) throw StateError('watch->phone payload > 32 B');
    final enc = QixFrame(cmd, payload).encode();
    // Notifications arrive asynchronously, fragmented like a small MTU would.
    scheduleMicrotask(() {
      for (final frag in fragment(enc, 20)) {
        if (!_rx.isClosed) _rx.add(Uint8List.fromList(frag));
      }
    });
  }

  /// Watch-side event (button press etc.).
  void emitEvent(int sub, List<int> payload) => _send(Op.ext, [sub, 0, ...payload]);

  void _handle(QixFrame f) {
    final a = f.payload;
    final owns = (f.cmd >= Op.hello && f.cmd <= Op.photoDel) || (f.cmd == Op.ext && protocol >= 2);
    if (!owns) {
      _send(Op.stockError, [f.cmd, 0]);
      return;
    }
    if (busyReplies > 0) {
      busyReplies--;
      _send(f.cmd == Op.ext ? Op.ext : Op.replyOf(f.cmd),
          f.cmd == Op.ext ? [a[0] | 0x80, a[1], St.state] : [St.state]);
      return;
    }
    switch (f.cmd) {
      case Op.hello:
        final w = ByteWriter()
          ..u8(protocol)
          ..u8(0)
          ..u8(protocol >= 2 ? 4 : 3)
          ..u8(0)
          ..u8(battery)
          ..u8(charging ? 1 : 0)
          ..u8(3)
          ..u8(_mask())
          ..u8(face)
          ..u8(brightness)
          ..u8(timeout)
          ..i16(tzOffset)
          ..u8(dst)
          ..u8(timeValid ? 1 : 0)
          ..u32(utc)
          ..u8(wallpaper);
        _send(Op.replyOf(f.cmd), w.take());
      case Op.setTime:
        var st = St.ok;
        if (a.length != 7) {
          st = St.args;
        } else {
          final r = ByteReader(a);
          final t = r.u32(), off = r.i16(), rule = r.u8();
          if (t < 1704067200 || off < -720 || off > 840 || rule > 2) {
            st = St.args;
          } else {
            utc = t;
            tzOffset = off;
            dst = rule;
            timeValid = true;
          }
        }
        _send(Op.replyOf(f.cmd), [st]);
      case Op.settings:
        var st = St.ok;
        if (a.length != 6 || a[0] >= 5 || a[1] >= 4 || a[2] >= 3 || a[4] > 1 || a[5] < 2 || a[5] > 60) {
          st = St.args;
        } else if (a[3] != 0xFF && (a[3] >= 3 || slots[a[3]] == null)) {
          st = St.slot;
        } else {
          brightness = a[0];
          timeout = a[1];
          face = a[2];
          wallpaper = a[3];
          hour12 = a[4];
          slideshow = a[5];
        }
        _send(Op.replyOf(f.cmd), [st]);
      case Op.photoBegin:
        var st = St.ok;
        upSlot = -1;
        if (a.length != 9) {
          st = St.args;
        } else if (a[0] >= 3) {
          st = St.slot;
        } else {
          final r = ByteReader(a.sublist(1));
          final len = r.u32();
          if (len <= 16 || len > slotSize) {
            st = St.args;
          } else {
            upSlot = a[0];
            upLen = len;
            upCrc = r.u32();
            upNext = 0;
            _upBuf = BytesBuilder();
            slots[upSlot] = null;
          }
        }
        _send(Op.replyOf(f.cmd), [st, 480 & 0xFF, 480 >> 8]);
      case Op.photoData:
        var st = St.ok;
        if (a.length < 6 || a.length - 5 > 480) {
          st = St.args;
        } else if (upSlot < 0 || a[0] != upSlot) {
          st = St.state;
        } else {
          final off = ByteReader(a.sublist(1, 5)).u32();
          if (skewNextOffset != 0) {
            st = St.offset;
            skewNextOffset = 0;
          } else if (off != upNext) {
            st = St.offset;
          } else if (off + a.length - 5 > upLen) {
            st = St.args;
          } else {
            _upBuf.add(a.sublist(5));
            upNext += a.length - 5;
          }
        }
        if (st != St.ok && st != St.offset) upSlot = -1;
        _send(Op.replyOf(f.cmd), (ByteWriter()
              ..u8(st)
              ..u32(upNext))
            .take());
      case Op.photoEnd:
        var st = St.ok;
        if (a.length != 1 || upSlot < 0 || a[0] != upSlot) {
          st = St.state;
        } else {
          final slot = upSlot;
          upSlot = -1;
          final blob = _upBuf.takeBytes();
          if (upNext != upLen) {
            st = St.offset;
          } else if (crc32(blob) != upCrc) {
            st = St.crc;
          } else if (!_headerValid(blob)) {
            st = St.header;
          } else {
            slots[slot] = blob;
          }
        }
        _send(Op.replyOf(f.cmd), [st]);
      case Op.photoDel:
        var st = St.ok;
        if (a.length != 1 || a[0] >= 3) {
          st = St.args;
        } else {
          slots[a[0]] = null;
          if (wallpaper == a[0]) wallpaper = 0xFF;
        }
        _send(Op.replyOf(f.cmd), [st]);
      case Op.ext:
        _ext(a);
    }
  }

  bool _headerValid(Uint8List blob) {
    final r = ByteReader(blob);
    final magic = r.u32();
    if (magic == magicPhoto) {
      r.u8();
      final scale = r.u8(), d = r.u16(), len = r.u32();
      return d * scale == 360 && len == circlePixels(d) * 2 && len + 16 == blob.length;
    }
    if (magic == magicAnim) return capsBits & Caps.animation != 0;
    if (magic == magicFace) return capsBits & Caps.watchface != 0;
    return false;
  }

  void _ext(Uint8List a) {
    if (a.length < 2) return;
    final sub = a[0], seq = a[1];
    final p = a.sublist(2);
    void reply(int st, [List<int> body = const []]) => _send(Op.ext, [sub | 0x80, seq, st, ...body]);
    switch (sub) {
      case Ext.caps:
        reply(St.ok, (ByteWriter()
              ..u32(capsBits)
              ..u16(480)
              ..u8(3))
            .take());
      case Ext.notifyPost:
        if (capsBits & Caps.notifications == 0) return reply(St.unsupported);
        notificationsShown.add(p);
        reply(St.ok);
      case Ext.notifyRemove:
        reply(St.ok);
      case Ext.musicState:
        if (capsBits & Caps.music == 0) return reply(St.unsupported);
        lastMusic = p;
        reply(St.ok);
      case Ext.sleepSchedule:
        if (capsBits & Caps.sleepSchedule == 0) return reply(St.unsupported);
        lastSleep = p;
        reply(p.length == 7 ? St.ok : St.args);
      case Ext.findWatch:
        reply(St.ok);
      case Ext.setActive:
        if (p.length != 2 || p[1] >= 3 || slots[p[1]] == null) return reply(St.slot);
        active[p[0]] = p[1];
        reply(St.ok);
      default:
        reply(St.unsupported);
    }
  }

  int _mask() {
    var m = 0;
    for (var i = 0; i < 3; i++) {
      final s = slots[i];
      if (s != null && ByteReader(s).u32() == magicPhoto) m |= 1 << i;
    }
    return m;
  }

  @override
  Future<void> close() async {
    closed = true;
    await _rx.close();
  }
}

/// Backend that "finds" one fake OpenE87 watch and one stock E87 (demo + tests).
class FakeBackend implements BleBackend {
  FakeWatch Function() factory;
  final _conn = StreamController<bool>.broadcast();
  int opens = 0;
  int failNextOpens = 0;
  bool ready = true;
  FakeWatch? current;
  final List<bool> autoConnectFlags = [];
  /// Overrides the advertised name per id (e.g. the same id reflashed to stock).
  final Map<String, String> names = {};
  /// Ids that are out of range (not advertising).
  final Set<String> absent = {};
  int scans = 0;
  /// When set, open() waits for it (to disconnect while a connect is in flight).
  Completer<void>? openGate;
  /// Error thrown by the next opens instead of the generic one.
  Object? openError;

  FakeBackend([FakeWatch Function()? f]) : factory = f ?? (() => FakeWatch());

  @override
  Future<bool> ensureReady() async => ready;

  @override
  Stream<ScanHit> scan({Duration timeout = const Duration(seconds: 15)}) async* {
    scans++;
    for (final h in const [
      ScanHit('fake-opene87', 'OpenE87-337E', -48, true),
      ScanHit('fake-e87', 'E87', -60, true),
    ]) {
      if (absent.contains(h.id)) continue;
      yield ScanHit(h.id, names[h.id] ?? h.name, h.rssi, h.advertisesFd00);
    }
  }

  @override
  Future<void> stopScan() async {}

  @override
  Future<WatchLink> open(String deviceId, {bool autoConnect = false}) async {
    opens++;
    autoConnectFlags.add(autoConnect);
    if (openGate != null) await openGate!.future;
    if (openError != null) throw openError!;
    if (failNextOpens > 0) {
      failNextOpens--;
      throw StateError('connect failed');
    }
    final w = factory();
    current = w;
    return w;
  }

  /// Simulates the watch going out of range.
  void dropLink() => _conn.add(false);

  @override
  Stream<bool> connectionChanges(String deviceId) => _conn.stream;
}
