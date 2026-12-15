import 'package:flutter/material.dart';

import '../ble/link.dart';
import '../session/watch_client.dart';

void toast(BuildContext context, String text) =>
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(text)));

Future<void> guarded(BuildContext context, Future<void> Function() body, {String? ok}) async {
  try {
    await body();
    if (ok != null && context.mounted) toast(context, ok);
  } on WatchError catch (e) {
    if (context.mounted) toast(context, e.toString());
  } catch (e) {
    if (context.mounted) toast(context, 'Помилка: $e');
  }
}

String stateText(LinkState s) => switch (s) {
      LinkState.idle => 'Не підключено',
      LinkState.scanning => 'Пошук…',
      LinkState.connecting => 'Підключення…',
      LinkState.ready => 'Підключено',
      LinkState.reconnecting => 'Повторне підключення…',
      LinkState.bluetoothOff => 'Bluetooth вимкнено',
      LinkState.noPermission => 'Немає дозволу Bluetooth',
    };

class NeedsWatch extends StatelessWidget {
  const NeedsWatch({super.key});
  @override
  Widget build(BuildContext context) => const Center(
      child: Padding(
          padding: EdgeInsets.all(24),
          child: Text('Спершу підключіть годинник на вкладці «Годинник».', textAlign: TextAlign.center)));
}
