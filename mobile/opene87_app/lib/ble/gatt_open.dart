/// TEST-004.5: the connect -> discover -> find FD00 sequence, separated from the
/// plugin so its failure handling can be unit tested.
///
/// Findings it addresses:
///  * A failure after the connection was made (discovery error or timeout, FD00
///    missing, subscribe failing) used to leave the link open. The E87 serves one LE
///    link: a half-open connection keeps it from advertising for anyone else and holds
///    its phone page busy. Every failure after connect now disconnects first.
///  * Stale GATT cache. The OpenE87 build's attribute table differs from the stock
///    firmware's on the same address. Android caches the table per address, so the
///    phone can keep using stock handles: discovery always clears the cache there
///    (BluetoothGatt.refresh through universal_ble), falling back to a plain discovery
///    when the hidden API is missing. iOS gives apps no way to clear it; when FD00 is
///    missing there the user gets a specific instruction instead of endless retries.
library;

class GattChar {
  final String uuid;
  final bool writeWithoutResponse;
  const GattChar(this.uuid, {this.writeWithoutResponse = false});
}

class GattService {
  final String uuid;
  final List<GattChar> chars;
  const GattService(this.uuid, this.chars);
}

class GattEndpoints {
  final GattChar write, notify;
  const GattEndpoints(this.write, this.notify);
}

/// FD00 is not in the discovered table even after the cache was cleared (or could
/// not be cleared). Not retried automatically.
class StaleGattError implements Exception {
  final bool android;
  const StaleGattError(this.android);
  @override
  String toString() => android
      ? 'Сервіс OpenE87 (FD00) не знайдено навіть після очищення кешу GATT. '
          'Вимкніть і ввімкніть Bluetooth на телефоні.'
      : 'iPhone памʼятає стару таблицю GATT годинника. Вимкніть і ввімкніть Bluetooth '
          'або «Забути цей пристрій» у Налаштуваннях → Bluetooth, потім підключіться знову.';
}

typedef DiscoverFn = Future<List<GattService>> Function({required bool clearCache});

GattEndpoints? findOpenE87(List<GattService> services, String service, String write, String notify) {
  GattChar? wr, nt;
  for (final s in services) {
    if (s.uuid.toLowerCase() != service) continue;
    for (final c in s.chars) {
      final u = c.uuid.toLowerCase();
      if (u == write) wr = c;
      if (u == notify) nt = c;
    }
  }
  return wr == null || nt == null ? null : GattEndpoints(wr, nt);
}

/// Runs the sequence. [connect] has its own timeout; [discoverTimeout] bounds each
/// discovery. On any error after [connect] succeeded, [disconnect] runs before the
/// error is rethrown.
Future<GattEndpoints> openGatt({
  required Future<void> Function() connect,
  required DiscoverFn discover,
  required Future<void> Function() disconnect,
  required bool android,
  required String service,
  required String write,
  required String notify,
  Duration discoverTimeout = const Duration(seconds: 12),
}) async {
  await connect();
  try {
    List<GattService> s;
    var cleared = false;
    if (android) {
      try {
        s = await discover(clearCache: true).timeout(discoverTimeout);
        cleared = true;
      } on Exception {
        s = await discover(clearCache: false).timeout(discoverTimeout); // hidden API missing
      }
    } else {
      s = await discover(clearCache: false).timeout(discoverTimeout);
    }
    var ep = findOpenE87(s, service, write, notify);
    if (ep == null && android && !cleared) {
      try {
        s = await discover(clearCache: true).timeout(discoverTimeout);
        ep = findOpenE87(s, service, write, notify);
      } on Exception {
        ep = null; // cache cannot be cleared on this phone
      }
    }
    if (ep == null) throw StaleGattError(android);
    return ep;
  } catch (_) {
    try {
      await disconnect();
    } catch (_) {}
    rethrow;
  }
}
