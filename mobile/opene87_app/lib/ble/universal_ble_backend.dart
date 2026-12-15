import 'dart:async';
import 'dart:io' show Platform;
import 'dart:typed_data';

import 'package:universal_ble/universal_ble.dart';

import '../protocol/dw_protocol.dart';
import 'gatt_open.dart';
import 'link.dart';

/// Android + iOS BLE through universal_ble (BSD-3-Clause, CoreBluetooth on
/// iOS, android.bluetooth on Android). One code path for both platforms; the
/// only platform differences are the permission model and MTU negotiation.
class UniversalBleBackend implements BleBackend {
  @override
  Future<bool> ensureReady() async {
    try {
      if (!await UniversalBle.hasPermissions()) {
        await UniversalBle.requestPermissions();
      }
      var st = await UniversalBle.getBluetoothAvailabilityState();
      if (st == AvailabilityState.unknown || st == AvailabilityState.resetting) {
        st = await UniversalBle.availabilityStream
            .firstWhere((s) => s != AvailabilityState.unknown && s != AvailabilityState.resetting)
            .timeout(const Duration(seconds: 3), onTimeout: () => st);
      }
      return st == AvailabilityState.poweredOn;
    } catch (_) {
      return false;
    }
  }

  @override
  Stream<ScanHit> scan({Duration timeout = const Duration(seconds: 15)}) {
    final out = StreamController<ScanHit>();
    late StreamSubscription<BleDevice> sub;
    Timer? t;
    final seen = <String>{};
    Future<void> finish() async {
      t?.cancel();
      await sub.cancel();
      try {
        await UniversalBle.stopScan();
      } catch (_) {}
      if (!out.isClosed) await out.close();
    }

    sub = UniversalBle.scanStream.listen((d) {
      final name = d.name ?? d.rawName ?? '';
      final fd00 = d.services.contains(OpenE87Gatt.advShort) || d.services.contains(OpenE87Gatt.service);
      final hit = ScanHit(d.deviceId, name, d.rssi ?? -127, fd00);
      if ((hit.isOpenE87 || hit.looksLikeStockE87) && seen.add(d.deviceId)) out.add(hit);
    });
    out.onListen = () async {
      try {
        await UniversalBle.startScan();
        t = Timer(timeout, finish);
      } catch (e) {
        out.addError(e);
        await finish();
      }
    };
    out.onCancel = finish;
    return out.stream;
  }

  @override
  Future<void> stopScan() async {
    try {
      await UniversalBle.stopScan();
    } catch (_) {}
  }

  @override
  Stream<bool> connectionChanges(String deviceId) => UniversalBle.connectionStream(deviceId);

  @override
  Future<WatchLink> open(String deviceId, {bool autoConnect = false}) async {
    // autoConnect: Android lets the controller reconnect in the background;
    // on iOS a pending connect never expires, CoreBluetooth completes it when
    // the watch is back in range (also in background with bluetooth-central).
    // TEST-004.5: every failure after the connect disconnects (gatt_open.dart).
    final ep = await openGatt(
      connect: () => UniversalBle.connect(deviceId,
          autoConnect: autoConnect,
          timeout: autoConnect ? const Duration(minutes: 10) : const Duration(seconds: 20)),
      discover: ({required bool clearCache}) async {
        final services = await UniversalBle.discoverServices(deviceId,
            timeout: const Duration(seconds: 12),
            platformConfig: clearCache
                ? DiscoverServicesPlatformConfig(
                    android: AndroidDiscoverServicesOptions(clearGattCache: true))
                : null);
        return [
          for (final s in services)
            GattService(s.uuid, [
              for (final c in s.characteristics)
                GattChar(c.uuid,
                    writeWithoutResponse:
                        c.properties.contains(CharacteristicProperty.writeWithoutResponse)),
            ]),
        ];
      },
      disconnect: () => UniversalBle.disconnect(deviceId),
      android: Platform.isAndroid,
      service: OpenE87Gatt.service,
      write: OpenE87Gatt.write,
      notify: OpenE87Gatt.notify,
    );
    try {
      var mtu = 23;
      try {
        // Android needs an explicit request; iOS negotiates itself and reports it.
        mtu = await UniversalBle.requestMtu(deviceId, Platform.isAndroid ? 247 : 185)
            .timeout(const Duration(seconds: 5));
      } catch (_) {}
      final link = _UbLink(deviceId, (mtu - 3).clamp(20, 512), ep.write.writeWithoutResponse);
      await link._start().timeout(const Duration(seconds: 8));
      return link;
    } catch (_) {
      try {
        await UniversalBle.disconnect(deviceId);
      } catch (_) {}
      rethrow;
    }
  }
}

class _UbLink implements WatchLink {
  final String id;
  @override
  final int maxWrite;
  final bool noResponse;
  final _rx = StreamController<Uint8List>.broadcast();
  StreamSubscription<Uint8List>? _sub;
  _UbLink(this.id, this.maxWrite, this.noResponse);

  Future<void> _start() async {
    _sub = UniversalBle.characteristicValueStream(id, OpenE87Gatt.notify, serviceId: OpenE87Gatt.service)
        .listen(_rx.add);
    await UniversalBle.subscribeNotifications(id, OpenE87Gatt.service, OpenE87Gatt.notify);
  }

  @override
  Stream<Uint8List> get notifications => _rx.stream;

  @override
  Future<void> write(Uint8List fragment) => UniversalBle.write(
      id, OpenE87Gatt.service, OpenE87Gatt.write, fragment,
      withoutResponse: noResponse);

  @override
  Future<void> close() async {
    await _sub?.cancel();
    await _rx.close();
    try {
      await UniversalBle.disconnect(id);
    } catch (_) {}
  }
}
