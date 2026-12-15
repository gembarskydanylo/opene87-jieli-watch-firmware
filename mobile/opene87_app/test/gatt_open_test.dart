// TEST-004.5: connect/discover failure handling and GATT-cache recovery.
import 'dart:async';

import 'package:opene87_watch/ble/gatt_open.dart';
import 'package:opene87_watch/protocol/dw_protocol.dart';
import 'package:flutter_test/flutter_test.dart';

const opene87 = [
  GattService('0000fee7-0000-1000-8000-00805f9b34fb', []),
  GattService(OpenE87Gatt.service, [
    GattChar(OpenE87Gatt.notify),
    GattChar(OpenE87Gatt.write, writeWithoutResponse: true),
  ]),
];
const stockCache = [
  GattService('0000ae00-0000-1000-8000-00805f9b34fb', [GattChar('0000ae01-0000-1000-8000-00805f9b34fb')]),
];

class Calls {
  int connects = 0, disconnects = 0;
  final List<bool> discovers = [];
}

Future<GattEndpoints> run(Calls c,
    {required bool android,
    required List<GattService> Function(bool clear, int n) table,
    bool connectFails = false,
    bool clearThrows = false,
    bool hang = false}) {
  return openGatt(
    connect: () async {
      c.connects++;
      if (connectFails) throw StateError('connect timeout');
    },
    discover: ({required bool clearCache}) async {
      c.discovers.add(clearCache);
      if (hang) return Completer<List<GattService>>().future;
      if (clearCache && clearThrows) throw Exception('refresh() unavailable');
      return table(clearCache, c.discovers.length);
    },
    disconnect: () async => c.disconnects++,
    android: android,
    service: OpenE87Gatt.service,
    write: OpenE87Gatt.write,
    notify: OpenE87Gatt.notify,
    discoverTimeout: const Duration(milliseconds: 50),
  );
}

void main() {
  test('Android: cache cleared on every discovery, endpoints found', () async {
    final c = Calls();
    final ep = await run(c, android: true, table: (_, _) => opene87);
    expect(c.discovers, [true]);
    expect(ep.write.writeWithoutResponse, isTrue);
    expect(c.disconnects, 0);
  });

  test('Android: hidden refresh() missing -> plain discovery, then clear retry if FD00 absent', () async {
    final c = Calls();
    await expectLater(
        run(c, android: true, clearThrows: true, table: (clear, n) => stockCache),
        throwsA(isA<StaleGattError>()));
    expect(c.discovers, [true, false, true]);
    expect(c.disconnects, 1); // never leaves the single E87 link half-open
  });

  test('Android: stale stock table served first, fresh table after clearing', () async {
    final c = Calls();
    final ep = await run(c, android: true, clearThrows: false, table: (clear, n) => clear ? opene87 : stockCache);
    expect(ep.notify.uuid, OpenE87Gatt.notify);
  });

  test('iOS: stale CoreBluetooth cache -> specific error, disconnect, no retry loop', () async {
    final c = Calls();
    Object? err;
    try {
      await run(c, android: false, table: (_, _) => stockCache);
    } catch (e) {
      err = e;
    }
    expect(err, isA<StaleGattError>());
    expect(err.toString(), contains('Забути цей пристрій'));
    expect(c.discovers, [false]);
    expect(c.disconnects, 1);
  });

  test('discovery hangs (watch stalls mid-discovery) -> timeout and disconnect', () async {
    final c = Calls();
    await expectLater(run(c, android: false, hang: true, table: (_, _) => opene87), throwsA(isA<TimeoutException>()));
    expect(c.disconnects, 1);
  });

  test('connect itself fails -> nothing to disconnect, error passes through', () async {
    final c = Calls();
    await expectLater(run(c, android: true, connectFails: true, table: (_, _) => opene87), throwsStateError);
    expect(c.discovers, isEmpty);
    expect(c.disconnects, 0);
  });

  test('HELLO trailer: TEST-004.5 flags parsed, 20-byte firmware still accepted', () {
    final base = List<int>.filled(20, 0)..[0] = 1;
    expect(HelloInfo.parse(base).photoLocked, isFalse);
    final ext = [...base, 1 | 2 | 4, 4];
    final h = HelloInfo.parse(ext);
    expect([h.photoLocked, h.safeMode, h.btDeferred, h.lastFault], [true, true, true, 4]);
    expect(St.name(St.locked), contains('заблоковано'));
  });
}
