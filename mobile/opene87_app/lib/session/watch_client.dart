import 'dart:async';
import 'dart:typed_data';

import '../ble/link.dart';
import '../protocol/assets.dart';
import '../protocol/dw_protocol.dart';
import '../protocol/qix_frame.dart';
import '../protocol/tz.dart';

class WatchError implements Exception {
  final String message;
  final int? status;
  WatchError(this.message, [this.status]);
  @override
  String toString() => status == null ? message : '$message (${St.name(status!)})';
}

class WatchEvent {
  final int sub;
  final Uint8List payload;
  WatchEvent(this.sub, this.payload);
}

typedef Progress = void Function(int sent, int total);

/// Request/response session over a [WatchLink]. Strictly one request in
/// flight (the firmware handles one mailbox item at a time), replies matched
/// by opcode (v1) or by sub+seq (v2 EXT).
class WatchClient {
  final WatchLink link;
  final Duration timeout;
  final int busyRetries;
  final Duration busyDelay;
  final QixStreamParser _parser = QixStreamParser();
  final _events = StreamController<WatchEvent>.broadcast();
  late final StreamSubscription _sub;
  Completer<QixFrame>? _pending;
  bool Function(QixFrame)? _match;
  Future<void> _chain = Future.value();
  int _seq = 0;

  HelloInfo? hello;
  Caps caps = Caps.v1;

  WatchClient(this.link,
      {this.timeout = const Duration(seconds: 5),
      this.busyRetries = 20,
      this.busyDelay = const Duration(milliseconds: 60)}) {
    _sub = link.notifications.listen(_onData);
  }

  Stream<WatchEvent> get events => _events.stream;

  void _onData(Uint8List d) {
    for (final f in _parser.feed(d)) {
      if (f.cmd == Op.ext && f.payload.isNotEmpty && Ext.isEvent(f.payload[0])) {
        _events.add(WatchEvent(f.payload[0], Uint8List.sublistView(f.payload, 2)));
        continue;
      }
      final p = _pending;
      if (p != null && !p.isCompleted && (_match?.call(f) ?? false)) {
        p.complete(f);
      }
    }
  }

  Future<void> _send(QixFrame f) async {
    for (final frag in fragment(f.encode(), link.maxWrite)) {
      await link.write(frag);
    }
  }

  /// Serialises [body] after all earlier requests.
  Future<T> _serial<T>(Future<T> Function() body) {
    final r = _chain.then((_) => body());
    _chain = r.then((_) {}, onError: (_) {});
    return r;
  }

  Future<QixFrame> _roundTrip(QixFrame req, bool Function(QixFrame) match) async {
    final c = Completer<QixFrame>();
    _pending = c;
    _match = (f) => match(f) || (f.cmd == Op.stockError && f.payload.isNotEmpty && f.payload[0] == req.cmd);
    try {
      await _send(req);
      final f = await c.future.timeout(timeout,
          onTimeout: () => throw WatchError('Годинник не відповів (0x${req.cmd.toRadixString(16)})'));
      if (f.cmd == Op.stockError) {
        throw WatchError('Прошивка не знає команду 0x${req.cmd.toRadixString(16)}', St.unsupported);
      }
      return f;
    } finally {
      _pending = null;
      _match = null;
    }
  }

  /// v1 request; retries while the SDK mailbox reports busy (1-byte E_STATE).
  Future<Uint8List> request(int op, Uint8List payload, {bool retryBusy = true}) =>
      _serial(() async {
        for (var attempt = 0;; attempt++) {
          final f = await _roundTrip(QixFrame(op, payload), (f) => f.cmd == Op.replyOf(op));
          final busy = f.payload.length == 1 && f.payload[0] == St.state && op != Op.photoEnd;
          if (busy && retryBusy && attempt < busyRetries && _expectsLonger(op)) {
            await Future.delayed(busyDelay);
            continue;
          }
          return f.payload;
        }
      });

  bool _expectsLonger(int op) => op == Op.hello || op == Op.photoBegin || op == Op.photoData;

  Future<int> _status(int op, Uint8List payload) async {
    final p = await request(op, payload);
    if (p.isEmpty) throw WatchError('Порожня відповідь');
    return p[0];
  }

  void _check(int st, String what) {
    if (st != St.ok) throw WatchError(what, st);
  }

  /// v2 EXT request: returns the reply payload after the status byte.
  Future<Uint8List> ext(int sub, [List<int> payload = const []]) => _serial(() async {
        final seq = (_seq = (_seq + 1) & 0xFF);
        final f = await _roundTrip(QixFrame(Op.ext, Ext.request(sub, seq, payload)), (f) {
          final p = f.payload;
          return f.cmd == Op.ext && p.length >= 3 && p[0] == (sub | Ext.replyFlag) && p[1] == seq;
        });
        _check(f.payload[2], 'EXT 0x${sub.toRadixString(16)}');
        return Uint8List.sublistView(f.payload, 3);
      });

  // ---- high level -------------------------------------------------------

  Future<HelloInfo> handshake() async {
    final p = await request(Op.hello, Req.hello());
    final h = HelloInfo.parse(p);
    hello = h;
    caps = Caps.v1;
    if (h.protocol >= 2) {
      try {
        caps = Caps.parse(await ext(Ext.caps));
      } on WatchError {
        caps = Caps.v1;
      }
    }
    return h;
  }

  Future<HelloInfo> refresh() async => hello = HelloInfo.parse(await request(Op.hello, Req.hello()));

  /// Sends phone time + zone. Returns the zone choice used.
  Future<TzChoice> syncTime({DateTime? now, OffsetAt offsetAt = localOffsetAt}) async {
    final utc = (now ?? DateTime.now()).toUtc().millisecondsSinceEpoch ~/ 1000;
    final tz = chooseTz(utc, offsetAt);
    _check(await _status(Op.setTime, Req.setTime(utc, tz.offsetMin, tz.rule)), 'Синхронізація часу');
    return tz;
  }

  Future<void> applySettings(WatchSettings s) async =>
      _check(await _status(Op.settings, Req.settings(s)), 'Налаштування');

  Future<void> deleteSlot(int slot) async =>
      _check(await _status(Op.photoDel, Req.photoDel(slot)), 'Видалення');

  /// Uploads a blob into [slot]: BEGIN, in-order DATA with offset resync, END.
  Future<void> upload(int slot, Blob blob, {Progress? onProgress, bool Function()? cancelled}) async {
    if (blob.kind == 'animation' && !caps.has(Caps.animation)) {
      throw WatchError('Прошивка не підтримує анімації (потрібен протокол v2)', St.unsupported);
    }
    if (blob.kind == 'watchface' && !caps.has(Caps.watchface)) {
      throw WatchError('Прошивка не підтримує циферблати (потрібен протокол v2)', St.unsupported);
    }
    if (blob.length > slotSize) throw WatchError('Файл більший за слот');
    var b = await request(Op.photoBegin, Req.photoBegin(slot, blob.length, blob.crc));
    _check(b[0], 'Початок передачі');
    final maxChunk = b.length >= 3 ? (b[1] | b[2] << 8) : 480;
    final chunk = maxChunk.clamp(16, caps.maxChunk);
    var off = 0, resyncs = 0;
    while (off < blob.length) {
      if (cancelled?.call() ?? false) throw WatchError('Скасовано');
      final end = (off + chunk).clamp(0, blob.length);
      final r = await request(Op.photoData, Req.photoData(slot, off, blob.bytes.sublist(off, end)));
      if (r.length < 5) {
        _check(r[0], 'Передача даних');
        throw WatchError('Коротка відповідь на DATA');
      }
      final next = r[1] | r[2] << 8 | r[3] << 16 | r[4] << 24;
      if (r[0] == St.offset) {
        if (++resyncs > 8 || next > blob.length) throw WatchError('Зміщення не збігається', St.offset);
        off = next;
        continue;
      }
      _check(r[0], 'Передача даних');
      off = next;
      onProgress?.call(off, blob.length);
    }
    _check(await _status(Op.photoEnd, Req.photoEnd(slot)), 'Завершення передачі');
  }

  // v2 helpers (no-ops with a clear error on v1 firmware)
  void _need(int bit, String what) {
    if (!caps.has(bit)) throw WatchError('$what: прошивка не підтримує', St.unsupported);
  }

  Future<void> setActive(int kind, int slot) async {
    _need(kind == 1 ? Caps.animation : Caps.watchface, 'Активація');
    await ext(Ext.setActive, [kind, slot]);
  }

  Future<void> postNotification(Uint8List payload) async {
    _need(Caps.notifications, 'Сповіщення');
    await ext(Ext.notifyPost, payload);
  }

  Future<void> removeNotification(int id) async {
    _need(Caps.notifications, 'Сповіщення');
    await ext(Ext.notifyRemove, ExtPayload.notifyRemove(id));
  }

  Future<void> musicState(Uint8List payload) async {
    _need(Caps.music, 'Музика');
    await ext(Ext.musicState, payload);
  }

  Future<void> sleepSchedule(Uint8List payload) async {
    _need(Caps.sleepSchedule, 'Режим сну');
    await ext(Ext.sleepSchedule, payload);
  }

  Future<void> findWatch(bool on) async {
    _need(Caps.findWatch, 'Пошук годинника');
    await ext(Ext.findWatch, [on ? 1 : 0]);
  }

  Future<void> dispose() async {
    await _sub.cancel();
    await _events.close();
  }
}
