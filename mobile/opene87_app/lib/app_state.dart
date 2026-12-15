import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'ble/link.dart';
import 'ble/universal_ble_backend.dart';
import 'platform/phone_bridge.dart';
import 'session/connection_manager.dart';
import 'session/fake_watch.dart';
import 'session/forwarder.dart';

/// Local persistence only (SharedPreferences): remembered watch id + demo flag.
class PrefsDeviceStore implements DeviceStore {
  final String key;
  PrefsDeviceStore(this.key);
  @override
  Future<String?> load() async => (await SharedPreferences.getInstance()).getString(key);
  @override
  Future<void> save(String? id) async {
    final p = await SharedPreferences.getInstance();
    id == null ? await p.remove(key) : await p.setString(key, id);
  }
}

class AppState extends ChangeNotifier {
  final bool demo;
  final ConnectionManager conn;
  final PhoneBridge bridge;
  final Forwarder forwarder;

  AppState._(this.demo, this.conn, this.bridge, this.forwarder) {
    conn.onReady.listen(forwarder.attach);
    conn.addListener(() {
      if (conn.state != LinkState.ready) forwarder.detach();
      notifyListeners();
    });
  }

  factory AppState.create({required bool demo, PhoneBridge? bridge}) {
    final BleBackend backend = demo ? FakeBackend() : UniversalBleBackend();
    final store = demo ? MemoryDeviceStore() : PrefsDeviceStore('watch_id');
    final b = bridge ?? (demo ? _demoBridge() : PhoneBridge.platform());
    return AppState._(demo, ConnectionManager(backend, store), b, Forwarder(b));
  }

  static PhoneBridge _demoBridge() => PhoneBridge.platform();

  static Future<bool> loadDemoFlag() async =>
      (await SharedPreferences.getInstance()).getBool('demo') ?? false;
  static Future<void> saveDemoFlag(bool v) async =>
      (await SharedPreferences.getInstance()).setBool('demo', v);
}
