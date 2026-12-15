import 'package:flutter/material.dart';

import '../app_state.dart';
import '../ble/link.dart';
import 'common.dart';

class DevicePage extends StatefulWidget {
  final AppState state;
  final Future<void> Function(bool) onDemo;
  const DevicePage({super.key, required this.state, required this.onDemo});
  @override
  State<DevicePage> createState() => _DevicePageState();
}

class _DevicePageState extends State<DevicePage> {
  final hits = <ScanHit>[];
  bool scanning = false;

  Future<void> _scan() async {
    setState(() {
      hits.clear();
      scanning = true;
    });
    try {
      await for (final h in widget.state.conn.scan()) {
        setState(() => hits.add(h));
      }
    } catch (e) {
      if (mounted) toast(context, 'Пошук: $e');
    } finally {
      if (mounted) setState(() => scanning = false);
    }
  }

  @override
  Widget build(BuildContext context) {
    final c = widget.state.conn;
    final h = c.hello;
    return ListView(padding: const EdgeInsets.all(16), children: [
      Card(
        child: ListTile(
          leading: Icon(c.state == LinkState.ready ? Icons.bluetooth_connected : Icons.bluetooth),
          title: Text(stateText(c.state)),
          subtitle: Text([
            if (c.deviceId != null) 'Пристрій: ${c.deviceId}',
            if (c.reconnectAttempts > 0) 'Спроба ${c.reconnectAttempts}',
            if (c.lastError != null && c.state != LinkState.ready) c.lastError!,
          ].join('\n')),
        ),
      ),
      if (h != null)
        Card(
          child: Column(children: [
            ListTile(
              leading: Icon(h.charging ? Icons.battery_charging_full : Icons.battery_std),
              title: Text(h.battery == 255 ? 'Заряд невідомий' : 'Заряд ${h.battery}%${h.charging ? ' · заряджається' : ''}'),
              subtitle: Text('Прошивка ${h.firmware} · протокол v${h.protocol}'),
              trailing: IconButton(
                  icon: const Icon(Icons.refresh),
                  onPressed: () => guarded(context, () async {
                        await c.client!.refresh();
                        setState(() {});
                      })),
            ),
            ListTile(
              leading: const Icon(Icons.schedule),
              title: Text(h.timeValid
                  ? 'Час годинника: ${DateTime.fromMillisecondsSinceEpoch(h.utc * 1000).toLocal()}'
                  : 'Час не встановлено'),
              subtitle: Text('Пояс ${h.tzOffsetMin >= 0 ? '+' : ''}${h.tzOffsetMin ~/ 60}:${(h.tzOffsetMin.abs() % 60).toString().padLeft(2, '0')} · DST ${h.dst.name}'),
              trailing: FilledButton.tonal(
                  onPressed: () => guarded(context, () async {
                        final tz = await c.client!.syncTime();
                        await c.client!.refresh();
                        setState(() {});
                        if (!tz.exact && context.mounted) {
                          toast(context, 'Правило переходу на літній час не підтримане прошивкою: застосунок пересинхронізує годинник після переходу.');
                        }
                      }, ok: 'Час, дата й пояс синхронізовані'),
                  child: const Text('Синхронізувати')),
            ),
          ]),
        ),
      const SizedBox(height: 8),
      Wrap(spacing: 8, runSpacing: 8, children: [
        FilledButton.icon(
            onPressed: scanning ? null : _scan,
            icon: const Icon(Icons.search),
            label: Text(scanning ? 'Шукаю…' : 'Знайти годинник')),
        if (c.state == LinkState.ready || c.state == LinkState.reconnecting)
          OutlinedButton(onPressed: c.disconnect, child: const Text('Відключити')),
        if (c.deviceId != null) TextButton(onPressed: c.forget, child: const Text('Забути годинник')),
      ]),
      for (final hit in hits)
        ListTile(
          leading: Icon(hit.isOpenE87 ? Icons.watch : Icons.block),
          title: Text(hit.name.isEmpty ? '(без назви)' : hit.name),
          subtitle: Text(hit.isOpenE87
              ? 'OpenE87 · ${hit.rssi} dBm'
              : 'Стокова прошивка E87 · лише перегляд, запис заборонено'),
          enabled: hit.isOpenE87,
          onTap: hit.isOpenE87 ? () => guarded(context, () => c.connect(hit), ok: 'Підключено') : null,
        ),
      const Divider(height: 32),
      SwitchListTile(
        title: const Text('Демо-режим'),
        subtitle: const Text('Віртуальний годинник у пам’яті телефона, без Bluetooth'),
        value: widget.state.demo,
        onChanged: widget.onDemo,
      ),
      const ListTile(
        leading: Icon(Icons.cloud_off),
        title: Text('Працює без інтернету'),
        subtitle: Text('Без реєстрації, реклами, аналітики й серверів. Усе зберігається лише на телефоні та годиннику.'),
      ),
    ]);
  }
}
