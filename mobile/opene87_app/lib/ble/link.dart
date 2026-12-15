import 'dart:typed_data';

/// One open connection to the watch: raw FD02 writes out, FD01 notifications in.
/// Implemented by [UniversalBleLink] (Android + iOS) and by fakes in tests.
abstract class WatchLink {
  /// Raw FD01 notification payloads (fragments of Qix frames).
  Stream<Uint8List> get notifications;

  /// Largest single ATT write (MTU - 3).
  int get maxWrite;

  /// Writes one fragment to FD02.
  Future<void> write(Uint8List fragment);

  Future<void> close();
}

/// A device seen while scanning.
class ScanHit {
  final String id; // Android: MAC, iOS: CBPeripheral UUID (stable per phone)
  final String name;
  final int rssi;
  final bool advertisesFd00;
  const ScanHit(this.id, this.name, this.rssi, this.advertisesFd00);

  /// Only OpenE87 firmware may receive writes; see OpenE87Gatt.namePrefix.
  bool get isOpenE87 => name.startsWith('OpenE87');
  bool get looksLikeStockE87 => !isOpenE87 && (name == 'E87' || advertisesFd00);
}

enum LinkState { idle, scanning, connecting, ready, reconnecting, bluetoothOff, noPermission }

/// Platform layer used by the connection manager.
abstract class BleBackend {
  Stream<ScanHit> scan({Duration timeout});
  Future<void> stopScan();
  Future<WatchLink> open(String deviceId, {bool autoConnect});
  Stream<bool> connectionChanges(String deviceId);
  Future<bool> ensureReady(); // permissions + adapter on
}
