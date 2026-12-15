import 'dart:async';

import 'package:flutter/foundation.dart';

import '../ble/gatt_open.dart';
import '../ble/link.dart';
import '../protocol/dw_protocol.dart';
import 'watch_client.dart';

/// Remembers the paired watch (no account, no server: one local key).
abstract class DeviceStore {
  Future<String?> load();
  Future<void> save(String? id);
}

class MemoryDeviceStore implements DeviceStore {
  String? id;
  MemoryDeviceStore([this.id]);
  @override
  Future<String?> load() async => id;
  @override
  Future<void> save(String? v) async => id = v;
}

typedef Sleeper = Future<void> Function(Duration);

/// Scan -> connect -> handshake -> time sync, plus automatic reconnection
/// with exponential back-off (1, 2, 4 ... 30 s) whenever the link drops while
/// the user still wants to be connected.
class ConnectionManager extends ChangeNotifier {
  final BleBackend backend;
  final DeviceStore store;
  final Sleeper sleep;
  final Duration maxBackoff;
  final bool syncTimeOnConnect;
  final Duration verifyScanTimeout;
  /// TEST-004.5: automatic attempts before giving up (the watch closes its phone
  /// page after 3 minutes; endless retries only drain both batteries).
  final int maxAttempts;

  LinkState state = LinkState.idle;
  String? deviceId;
  String? lastError;
  WatchClient? client;
  int reconnectAttempts = 0;
  bool _wanted = false;
  StreamSubscription<bool>? _connSub;
  bool _connecting = false;
  String? _freshHitId; // id just seen as "OpenE87…" in a user-driven scan
  final _clientReady = StreamController<WatchClient>.broadcast();

  ConnectionManager(this.backend, this.store,
      {Sleeper? sleep,
      this.maxBackoff = const Duration(seconds: 30),
      this.syncTimeOnConnect = true,
      this.verifyScanTimeout = const Duration(seconds: 10),
      this.maxAttempts = 8})
      : sleep = sleep ?? ((d) => Future.delayed(d));

  Stream<WatchClient> get onReady => _clientReady.stream;
  HelloInfo? get hello => client?.hello;

  void _set(LinkState s, [String? err]) {
    state = s;
    lastError = err;
    notifyListeners();
  }

  /// Call at app start: reconnects to the remembered watch, if any.
  Future<void> restore() async {
    final id = await store.load();
    if (id != null) {
      deviceId = id;
      _wanted = true;
      unawaited(_connectLoop());
    }
  }

  Stream<ScanHit> scan({Duration timeout = const Duration(seconds: 15)}) async* {
    if (!await backend.ensureReady()) {
      _set(LinkState.noPermission, 'Немає дозволу Bluetooth або адаптер вимкнено');
      return;
    }
    _set(LinkState.scanning);
    try {
      yield* backend.scan(timeout: timeout);
    } finally {
      if (state == LinkState.scanning) _set(LinkState.idle);
    }
  }

  /// Connects to a scan hit. Stock (non-OpenE87) firmware is refused before any
  /// GATT write happens.
  Future<void> connect(ScanHit hit) async {
    if (!hit.isOpenE87) {
      throw WatchError('Це не прошивка OpenE87 («${hit.name}»). Запис заборонено.');
    }
    await backend.stopScan();
    deviceId = hit.id;
    _freshHitId = hit.id;
    await store.save(hit.id);
    _wanted = true;
    reconnectAttempts = 0;
    await _connectLoop();
  }

  Future<void> _connectLoop() async {
    if (_connecting) return;
    _connecting = true;
    try {
      var backoff = const Duration(seconds: 1);
      while (_wanted && deviceId != null) {
        _set(reconnectAttempts == 0 ? LinkState.connecting : LinkState.reconnecting, lastError);
        try {
          await _openOnce(deviceId!);
          if (!_wanted) {
            // the user pressed "disconnect" while this attempt was in flight
            await _dropClient();
            break;
          }
          reconnectAttempts = 0;
          _set(LinkState.ready);
          return;
        } catch (e) {
          reconnectAttempts++;
          lastError = e.toString();
          await _dropClient();
          if (!_wanted) break;
          if (e is StaleGattError) {
            _wanted = false; // retrying cannot fix a stale iOS cache; the user must act
            break;
          }
          if (reconnectAttempts >= maxAttempts) {
            _wanted = false;
            lastError = 'Годинник не відповідає після $reconnectAttempts спроб. '
                'Відкрийте PHONE на годиннику і підключіться знову. ($lastError)';
            break;
          }
          _set(LinkState.reconnecting, lastError);
          await sleep(backoff);
          backoff = backoff * 2 > maxBackoff ? maxBackoff : backoff * 2;
        }
      }
      if (!_wanted) _set(LinkState.idle, lastError);
    } finally {
      _connecting = false;
    }
  }

  /// The remembered id may now belong to stock firmware (same phone-side id,
  /// different name after a reflash). Before every open that is not backed by
  /// a fresh user scan, the id must be seen advertising "OpenE87…"; otherwise no
  /// connection, no CCCD subscription and no write happen (audit finding 1).
  Future<void> _verifyStillOpenE87(String id) async {
    if (_freshHitId == id) {
      _freshHitId = null;
      return;
    }
    ScanHit? hit;
    await for (final h in backend.scan(timeout: verifyScanTimeout)) {
      if (h.id == id) {
        hit = h;
        break;
      }
    }
    await backend.stopScan();
    if (hit == null) throw StateError('Годинник не видно поруч');
    if (!hit.isOpenE87) {
      _wanted = false; // never retry silently against stock firmware
      throw WatchError('Збережений годинник тепер називається «${hit.name}», це не OpenE87. '
          'Запис заборонено, автопідключення вимкнено.');
    }
  }

  Future<void> _openOnce(String id) async {
    await _verifyStillOpenE87(id);
    final link = await backend.open(id, autoConnect: reconnectAttempts > 0);
    if (!_wanted) {
      await link.close();
      return;
    }
    final c = WatchClient(link);
    client = c;
    await _connSub?.cancel();
    _connSub = backend.connectionChanges(id).listen((up) {
      if (!up) _onLinkLost();
    });
    await c.handshake();
    if (syncTimeOnConnect) await c.syncTime();
    _clientReady.add(c);
  }

  void _onLinkLost() {
    if (state != LinkState.ready) return;
    unawaited(() async {
      await _dropClient();
      if (_wanted) {
        reconnectAttempts = 1;
        await _connectLoop();
      } else {
        _set(LinkState.idle);
      }
    }());
  }

  Future<void> _dropClient() async {
    final c = client;
    client = null;
    if (c != null) {
      await c.dispose();
      try {
        await c.link.close();
      } catch (_) {}
    }
  }

  /// User pressed "disconnect": keep the pairing, stop reconnecting.
  Future<void> disconnect() async {
    _wanted = false;
    await _connSub?.cancel();
    _connSub = null;
    await _dropClient();
    _set(LinkState.idle);
  }

  /// Forget the watch entirely (local data only).
  Future<void> forget() async {
    await disconnect();
    deviceId = null;
    await store.save(null);
    notifyListeners();
  }

  @override
  void dispose() {
    _wanted = false;
    _connSub?.cancel();
    _clientReady.close();
    super.dispose();
  }
}
