import 'dart:async';

import 'package:opene87_watch/ble/gatt_open.dart';
import 'package:opene87_watch/ble/link.dart';
import 'package:opene87_watch/session/connection_manager.dart';
import 'package:opene87_watch/session/fake_watch.dart';
import 'package:opene87_watch/session/watch_client.dart';
import 'package:flutter_test/flutter_test.dart';

void main() {
  late FakeBackend be;
  late MemoryDeviceStore store;
  late List<Duration> sleeps;
  late ConnectionManager cm;

  setUp(() {
    be = FakeBackend();
    store = MemoryDeviceStore();
    sleeps = [];
    cm = ConnectionManager(be, store, sleep: (d) async => sleeps.add(d));
  });

  Future<void> settle() => Future.delayed(const Duration(milliseconds: 20));

  test('scan lists OpenE87 and stock E87; stock is refused without opening', () async {
    final hits = await cm.scan().toList();
    expect(hits.map((h) => h.isOpenE87), [true, false]);
    await expectLater(cm.connect(hits[1]), throwsA(isA<WatchError>()));
    expect(be.opens, 0);
  });

  test('connect: handshake + time sync, id remembered', () async {
    final hit = (await cm.scan().toList()).first;
    await cm.connect(hit);
    expect(cm.state, LinkState.ready);
    expect(store.id, 'fake-opene87');
    expect(be.current!.timeValid, isTrue);
    expect(cm.hello!.protocol, 2);
  });

  test('link loss -> automatic reconnection with autoConnect', () async {
    await cm.connect((await cm.scan().toList()).first);
    final first = be.current;
    be.dropLink();
    await settle();
    expect(cm.state, LinkState.ready);
    expect(be.opens, 2);
    expect(be.autoConnectFlags.last, isTrue);
    expect(identical(first, be.current), isFalse);
  });

  test('failed attempts back off 1, 2, 4, 8 s', () async {
    be.failNextOpens = 4;
    await cm.connect((await cm.scan().toList()).first);
    expect(cm.state, LinkState.ready);
    expect(sleeps, [1, 2, 4, 8].map((s) => Duration(seconds: s)).toList());
  });

  test('back-off is capped at 30 s', () async {
    be.failNextOpens = 7;
    await cm.connect((await cm.scan().toList()).first);
    expect(sleeps.last, const Duration(seconds: 30));
  });

  test('restore() reconnects to the remembered watch at app start', () async {
    store.id = 'fake-opene87';
    await cm.restore();
    await settle();
    expect(cm.state, LinkState.ready);
  });

  test('disconnect stops reconnection, forget clears the id', () async {
    await cm.connect((await cm.scan().toList()).first);
    await cm.disconnect();
    be.dropLink();
    await settle();
    expect(cm.state, LinkState.idle);
    expect(be.opens, 1);
    await cm.forget();
    expect(store.id, isNull);
  });

  test('restore(): same id now advertises stock name -> no open, no retry', () async {
    store.id = 'fake-opene87';
    be.names['fake-opene87'] = 'E87';
    await cm.restore();
    await settle();
    expect(be.opens, 0); // no connection => no CCCD subscription, no write
    expect(cm.state, LinkState.idle);
    expect(cm.lastError, contains('не OpenE87'));
    expect(sleeps, isEmpty);
  });

  test('reconnect after link loss re-checks the name before opening', () async {
    await cm.connect((await cm.scan().toList()).first);
    be.names['fake-opene87'] = 'E87';
    be.dropLink();
    await settle();
    expect(be.opens, 1);
    expect(cm.state, LinkState.idle);
  });

  test('remembered watch out of range -> backs off, opens once it is back', () async {
    store.id = 'fake-opene87';
    be.absent.add('fake-opene87');
    cm = ConnectionManager(be, store, sleep: (d) async {
      sleeps.add(d);
      if (sleeps.length == 2) be.absent.clear();
    });
    await cm.restore();
    await settle();
    expect(be.opens, 1);
    expect(cm.state, LinkState.ready);
    expect(sleeps.length, 2);
  });

  test('no Bluetooth permission is reported', () async {
    be.ready = false;
    expect(await cm.scan().toList(), isEmpty);
    expect(cm.state, LinkState.noPermission);
  });

  test('TEST-004.5: gives up after maxAttempts instead of retrying forever', () async {
    be.failNextOpens = 1000;
    await cm.connect((await cm.scan().toList()).first);
    expect(be.opens, 8);
    expect(cm.state, LinkState.idle);
    expect(cm.lastError, contains('8 спроб'));
    expect(sleeps.length, 7);
  });

  test('TEST-004.5: disconnect pressed while a connect is in flight -> link closed, not ready', () async {
    be.openGate = Completer<void>();
    final f = cm.connect((await cm.scan().toList()).first);
    await settle();
    await cm.disconnect();
    be.openGate!.complete();
    await f;
    expect(cm.state, LinkState.idle);
    expect(be.current!.closed, isTrue);
    expect(cm.client, isNull);
  });

  test('TEST-004.5: stale GATT cache is not retried', () async {
    be.openError = const StaleGattError(false);
    await cm.connect((await cm.scan().toList()).first);
    expect(be.opens, 1);
    expect(sleeps, isEmpty);
    expect(cm.state, LinkState.idle);
    expect(cm.lastError, contains('GATT'));
  });

  test('TEST-004.5: link drops during the handshake -> retried, ends ready', () async {
    be.failNextOpens = 2;
    await cm.connect((await cm.scan().toList()).first);
    be.dropLink();
    await settle();
    expect(cm.state, LinkState.ready);
    expect(be.current!.closed, isFalse);
  });
}
